// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspectorMcp.h"
#include "VaRestInspectorGraphQL.h"
#include "VaRestInspectorModels.h"
#if WITH_EDITOR
#include "VaRestInspector.h"
#include "VaRestInspectorBrief.h"
#include "VaRestInspectorSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace VaRestMcp
{
	static FString Folder()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("VaRest/MCP"));
	}

	static FVaRestJson Answer(const FVaRestJson& Request)
	{
		auto Result = FVaRestJson::Object();
		auto* Inspector = IVaRestInspector::TryGet();
		if (!Inspector || !Inspector->IsCapturing()) return Result.Set(TEXT("error"), TEXT("Enable Inspector capture."));
		const FString Tool = Request[TEXT("modelTool")].AsString();
		if (!Tool.IsEmpty()) return FVaRestInspectorModels::Get().Query(Tool, Request[TEXT("binding")].AsString());
		const FString Wanted = Request[TEXT("id")].AsString();
		const FString Filter = Request[TEXT("protocol")].AsString();
		const bool Replay = Request[TEXT("replay")].AsBool();
		const int32 Limit = FMath::Clamp(Request[TEXT("limit")].AsInt(64), 1, 64);
		const int32 Status = Request[TEXT("lastStatus")].AsInt();
		const int32 Latency = Request[TEXT("latencyMs")].AsInt(-1);
		if (Replay && (Wanted.IsEmpty() || (Status && (Status < 100 || Status > 599)) || Latency < -1 || Latency > 60000))
			return Result.Set(TEXT("error"), TEXT("Invalid replay parameters."));
		if (Filter == TEXT("GraphQL") || Wanted.StartsWith(TEXT("0-")))
		{
			if (Replay) return Result.Set(TEXT("error"), TEXT("GraphQL operations cannot be replayed by MCP."));
			const auto& Records = FVaRestInspectorGraphQL::Get().Rows();
			auto List = FVaRestJson::Array();
			for (int I = Records.Num() - 1; I >= 0 && List.Num() < Limit; --I)
			{
				auto Row = Records[I].Brief();
				if (Wanted.IsEmpty() || Wanted == Row[TEXT("id")].AsString()) List.Add(Row);
			}
			return Result.Set(TEXT("records"), List);
		}
		// Pass one selects IDs only. Avoid copying all attempts for large captures.
		TArray<uint64> Selected;
		int32 Count = 0;
		const bool Ok = Inspector->ForEachRecord([&](const FVaRestInspectorRecordView& Row)
		{
			if (Row.Kind == EVaRestInspectorRecordKind::Marker) return;
			if (!Wanted.IsEmpty() && Wanted != LexToString(Row.ArrivalOrdinal) + TEXT("-") + LexToString(Row.RequestId)) return;
			if (!Filter.IsEmpty() && Filter != FVaRestInspectorBrief::Protocol(Row)) return;
			if (Selected.Num() < Limit) Selected.Add(Row.ArrivalOrdinal);
			else Selected[Count % Limit] = Row.ArrivalOrdinal;
			++Count;
		});
		if (!Ok) return Result.Set(TEXT("error"), TEXT("Inspector busy."));
		TSet<uint64> IDs;
		for (uint64 Id : Selected) IDs.Add(Id);
		TArray<FVaRestJson> Rows;
		TSharedPtr<const FVaRestInspectorBrief> Target;
		if (!Inspector->ForEachRecord([&](const FVaRestInspectorRecordView& Row)
		{
			if (!IDs.Contains(Row.ArrivalOrdinal)) return;
			Target = FVaRestInspectorBrief::Capture(Row);
			if (!Target) return;
			auto Record = Target->Operation();
			Record.Set(TEXT("id"), LexToString(Row.ArrivalOrdinal) + TEXT("-") + LexToString(Row.RequestId));
			Rows.Add(MoveTemp(Record));
		})) return Result.Set(TEXT("error"), TEXT("Inspector busy."));
		if (Replay)
		{
			if (!Target || !Target->CanReplay()) return Result.Set(TEXT("error"), TEXT("Select a complete HTTP history."));
			return Result.Set(TEXT("localOnly"), true).Set(TEXT("result"), Target->Replay(Status, Latency));
		}
		auto List = FVaRestJson::Array();
		for (int32 I = Rows.Num() - 1; I >= 0; --I) List.Add(Rows[I]);
		return Result.Set(TEXT("records"), List);
	}
}

void FVaRestInspectorMcp::CopyConfig()
{
	const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("VaRest"));
	if (!Plugin) return;
	const auto Script = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Content/Python/varest_mcp.py"));
	auto Args = FVaRestJson::Array();
	for (const FString& Arg : TArray<FString>{TEXT("-IBu"), Script, TEXT("--dir"), VaRestMcp::Folder()}) Args.Add(Arg);
	auto Server = FVaRestJson::Object().Set(TEXT("command"), PLATFORM_WINDOWS ? TEXT("python") : TEXT("python3")).Set(TEXT("args"), Args);
	const auto Config = FVaRestJson::Object().Set(TEXT("mcpServers"), FVaRestJson::Object().Set(TEXT("varest"), Server));
	FPlatformApplicationMisc::ClipboardCopy(*Config.ToString(EVaRestJsonFormat::Pretty));
}

void FVaRestInspectorMcp::Start()
{
	Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FVaRestInspectorMcp::Tick), 0.1f);
}

void FVaRestInspectorMcp::Stop()
{
	FTSTicker::RemoveTicker(Handle);
	if (!LastReply.IsEmpty()) IFileManager::Get().Delete(*LastReply);
}

bool FVaRestInspectorMcp::Tick(float)
{
	const bool Enabled = GetDefault<UVaRestInspectorSettings>()->bEnableLocalMcp;
	if (!Enabled && !bEnabled) return true;
	const FString Dir = VaRestMcp::Folder();
	const FString Path = Dir / TEXT("request.json");
	auto& Files = IFileManager::Get();
	if (!LastReply.IsEmpty() && (!Enabled || Files.GetFileAgeSeconds(*LastReply) > 10 || !Files.FileExists(*LastReply)))
	{
		Files.Delete(*LastReply);
		LastReply.Reset();
	}
	if (Enabled != bEnabled)
	{
		bEnabled = Enabled;
		if (Enabled) Files.MakeDirectory(*Dir, true);
		Files.Delete(*Path);
		return true;
	}
	const int64 Size = Files.FileSize(*Path);
	if (Size < 0 || !LastReply.IsEmpty()) return true;
	FString Text;
	const bool Read = Size <= 1024 && FFileHelper::LoadFileToString(Text, *Path);
	Files.Delete(*Path);
	if (!Read) return true;
	auto Parsed = FVaRestJson::Parse(FStringView(Text));
	if (!Parsed.HasValue()) return true;
	const FString Token = Parsed.GetValue()[TEXT("token")].AsString();
	FGuid Guid;
	if (Token.Len() != 32 || !FGuid::ParseExact(Token, EGuidFormats::Digits, Guid)) return true;
	const FString Destination = Dir / (Guid.ToString(EGuidFormats::DigitsLower) + TEXT(".json"));
	const FString Temp = Dir / (FGuid::NewGuid().ToString() + TEXT(".tmp"));
	const FString Body = VaRestMcp::Answer(Parsed.GetValue()).ToString();
	if (FFileHelper::SaveStringToFile(Body, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
		Files.Move(*Destination, *Temp, false)) LastReply = Destination;
	else Files.Delete(*Temp);
	return true;
}
#endif
