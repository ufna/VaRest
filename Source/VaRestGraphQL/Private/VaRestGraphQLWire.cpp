// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestGraphQLInternal.h"

namespace VaRest::GraphQL
{
FVaRestGraphQLResponse Failure(EVaRestErrorKind Kind, FString Reason)
{
	FVaRestGraphQLResponse Result;
	Result.Error.Kind = Kind;
	Result.Error.Message = MoveTemp(Reason);
	return Result;
}

static bool First(TCHAR C)
{
	return C == '_' || (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z');
}

static bool NameChar(TCHAR C) { return First(C) || (C >= '0' && C <= '9'); }
static bool ValidName(const FString& Name)
{
	if (Name.IsEmpty() || !First(Name[0])) return false;
	for (TCHAR C : Name) if (!NameChar(C)) return false;
	return true;
}

// Select the top-level operation before assigning repeat/cache semantics. The service validates
// the schema and field grammar. Strings, block strings, comments and variable defaults may contain braces.
static bool Select(FCall& Call, FString& Display)
{
	const FString& S = Call.Document;
	const int32 N = S.Len();
	if (N == 0 || N > 1024 * 1024) return false;
	auto At = [&](int32 I) -> TCHAR { return I < N ? S[I] : 0; };
	auto Triple = [&](int32 I) { return At(I) == '"' && At(I+1) == '"' && At(I+2) == '"'; };
	FString Type, Name, Chosen;
	int32 Depth = 0, Args = 0, Total = 0, Matches = 0;
	bool ExpectName = false, Anonymous = false;
	const TCHAR* Expected = Call.Kind == EVaRestGraphQLOperation::Query ? TEXT("query")
		: Call.Kind == EVaRestGraphQLOperation::Mutation ? TEXT("mutation") : TEXT("subscription");
	for (int32 I = 0; I < N;)
	{
		const TCHAR C = S[I++];
		if (C == '#')
		{
			while (I < N && S[I] != '\n' && S[I] != '\r') ++I;
			continue;
		}
		if (C == 0) return false;
		if (C == '"')
		{
			const bool Block = Triple(I - 1);
			if (Block) I += 2;
			bool Closed = false;
			while (I < N)
			{
				if (Block ? Triple(I) : S[I] == '"') { I += Block ? 3 : 1; Closed = true; break; }
				if (S[I] == '\\' && (!Block || Triple(I + 1))) I += Block ? 4 : 2;
				else ++I;
			}
			if (!Closed) return false;
			if (Display.Len() < 4096) Display += TEXT("\"***\"");
			continue;
		}
		if (First(C))
		{
			const int32 Start = I - 1;
			while (I < N && NameChar(S[I])) ++I;
			if (Display.Len() < 4096) Display.AppendChars(*S + Start, FMath::Min(4096 - Display.Len(), I - Start));
			if (!Depth && !Args && (Type.IsEmpty() || ExpectName))
			{
				if (Type.IsEmpty())
				{
					Type = S.Mid(Start, I - Start);
					if (Type != TEXT("query") && Type != TEXT("subscription") && Type != TEXT("mutation") && Type != TEXT("fragment")) return false;
					ExpectName = true;
				}
				else { Name = S.Mid(Start, I - Start); ExpectName = false; }
			}
			continue;
		}
		if (Display.Len() < 4096) Display.AppendChar(C >= '0' && C <= '9' ? '*' : C);
		if (C == ',' || FChar::IsWhitespace(C) || C == 0xfeff) continue;
		ExpectName = false;
		if (C == '(') ++Args;
		else if (C == ')') { if (--Args < 0) return false; }
		else if (!Args && C == '{')
		{
			if (Depth++ == 0)
			{
				if (Type.IsEmpty()) Type = TEXT("query");
				if (Type != TEXT("fragment"))
				{
					++Total;
					Anonymous |= Name.IsEmpty();
					if (Call.Name.IsEmpty() || Call.Name.Equals(Name, ESearchCase::CaseSensitive))
					{
						if (!Type.Equals(Expected, ESearchCase::CaseSensitive)) return false;
						Chosen = Name;
						++Matches;
					}
				}
			}
		}
		else if (!Args && C == '}')
		{
			if (--Depth < 0) return false;
			if (!Depth) { Type.Reset(); Name.Reset(); }
		}
	}
	if (Depth || Args || !Type.IsEmpty() || Matches != 1 || (Anonymous && Total != 1)) return false;
	Call.Name = MoveTemp(Chosen);
	return true;
}

FString Prepare(FCall& Call, FVaRestJson& Body, FString& Display)
{
	Display.Reset();
	if (!Select(Call, Display)) return TEXT("Select a single GraphQL operation of the requested kind");
	if (!Call.Variables.IsObject() || (Call.Extensions.IsValid() && !Call.Extensions.IsObject()))
		return TEXT("GraphQL variables and extensions must be objects");
	for (const FString& Key : Call.Variables.GetKeys()) if (!ValidName(Key)) return TEXT("Invalid GraphQL variable name");
	if (Call.CacheSeconds < 0 || !FMath::IsFinite(Call.CacheSeconds) ||
		(Call.CacheSeconds && Call.Kind != EVaRestGraphQLOperation::Query)) return TEXT("Only queries can be cached");
	if (Call.Kind != EVaRestGraphQLOperation::Mutation && (Call.bQueue || !Call.Key.IsEmpty()))
		return TEXT("Only mutations can be queued or use an idempotency key");
	if (Call.Kind == EVaRestGraphQLOperation::Mutation && (Call.Retry || Call.bQueue) && Call.Key.TrimStartAndEnd().IsEmpty())
		return TEXT("Retry and offline mutation replay require a server-enforced idempotency key");
	if (!Call.Key.IsEmpty() && (Call.Key.TrimStartAndEnd().IsEmpty() || Call.Key.Len() > 256 || !VaRest::Http::IsValidHeaderValue(Call.Key)))
		return TEXT("Invalid idempotency key");
	if (Call.bQueue && !Call.Queued) return TEXT("Supply OnQueued to track offline admission");
	if (Call.Reconnects < 0 || Call.Reconnects > 32 || (Call.DeadlineSeconds &&
		(!FMath::IsFinite(*Call.DeadlineSeconds) || *Call.DeadlineSeconds < 0))) return TEXT("Invalid reconnect or deadline limit");
	if (Call.Kind == EVaRestGraphQLOperation::Subscription && Call.Retry) return TEXT("Use Reconnect for subscriptions");
	if (Call.Kind != EVaRestGraphQLOperation::Subscription &&
		(Call.Transport == EVaRestGraphQLTransport::ServerSentEvents || Call.Data))
		return TEXT("ViaSse and OnData require a subscription");
	Body = FVaRestJson::Object().Set(TEXT("query"), Call.Document).Set(TEXT("variables"), Call.Variables);
	if (!Call.Name.IsEmpty()) Body.Set(TEXT("operationName"), Call.Name);
	if (Call.Extensions.IsValid()) Body.Set(TEXT("extensions"), Call.Extensions);
	return {};
}
}

FVaRestGraphQLResponse FVaRestGraphQLResponse::Decode(const FVaRestJson& Envelope)
{
	auto Invalid = [] { return VaRest::GraphQL::Failure(EVaRestErrorKind::Decode, TEXT("Invalid GraphQL response envelope")); };
	FVaRestGraphQLResponse Out;
	Out.Data = Envelope[TEXT("data")];
	Out.Errors = Envelope[TEXT("errors")];
	Out.Extensions = Envelope[TEXT("extensions")];
	if (Out.Extensions.IsValid() && !Out.Extensions.IsObject()) return Invalid();
	if (Out.Data.IsValid() && !Out.Data.IsNull() && !Out.Data.IsObject()) return Invalid();
	if (Out.Errors.IsValid())
	{
		if (!Out.Errors.IsArray() || !Out.Errors.Num()) return Invalid();
		for (const auto& Item : Out.Errors.Elements())
		{
			if (!Item[TEXT("message")].IsString()) return Invalid();
			const auto Path = Item[TEXT("path")];
			if (Path.IsValid())
			{
				if (!Path.IsArray() || !Path.Num()) return Invalid();
				for (const auto& Part : Path.Elements())
					if (!Part.IsString() && Part.AsInt(-1) < 0) return Invalid();
			}
			const auto Locations = Item[TEXT("locations")];
			if (Locations.IsValid())
			{
				if (!Locations.IsArray()) return Invalid();
				for (const auto& Position : Locations.Elements())
					if (Position[TEXT("line")].AsInt() <= 0 || Position[TEXT("column")].AsInt() <= 0) return Invalid();
			}
			const auto Extensions = Item[TEXT("extensions")];
			if (Extensions.IsValid() && !Extensions.IsObject()) return Invalid();
		}
	}
	else if (!Out.Data.IsObject()) return Invalid();
	return Out;
}
