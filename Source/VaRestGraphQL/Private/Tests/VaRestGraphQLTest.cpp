// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestGraphQLInternal.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "VaRestConnectivity.h"
#include "VaRestHub.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestGraphQLWireTest, "VaRest.GraphQL.OperationAndEnvelope",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestGraphQLWireTest::RunTest(const FString&)
{
	using namespace VaRest::GraphQL;
	FCall Call;
	FVaRestJson Payload;
	FString Display;
	Call.Kind = EVaRestGraphQLOperation::Query;
	Call.Document = TEXT("# secret\nfragment F on Pilot { name } query A($v: Input = {field:\"}\"}) { pilot(value:$v){...F} } mutation B { award }");
	TestFalse(TEXT("Ambiguous document"), Prepare(Call, Payload, Display).IsEmpty());
	Call.Name = TEXT("B");
	TestFalse(TEXT("Never replay a mutation by mislabelling a query"), Prepare(Call, Payload, Display).IsEmpty());
	Call.Name = TEXT("A");
	Display.Reset();
	TestTrue(TEXT("Select named operation with fragment"), Prepare(Call, Payload, Display).IsEmpty());
	TestFalse(TEXT("Comments are hidden"), Display.Contains(TEXT("secret")));
	TestEqual(TEXT("Operation on wire"), Payload[TEXT("operationName")].AsString(), FString(TEXT("A")));
	Call.Kind = EVaRestGraphQLOperation::Mutation;
	Call.Name = TEXT("B");
	Call.Retry = FVaRestRetryPolicy::Exponential(1);
	TestFalse(TEXT("Reject unkeyed retry"), Prepare(Call, Payload, Display).IsEmpty());
	Call.Key = TEXT("order-5");
	Call.bQueue = true;
	TestFalse(TEXT("Require a queue receipt handler"), Prepare(Call, Payload, Display).IsEmpty());
	Call.Queued = [](const FString&) {};
	TestTrue(TEXT("Accept keyed queue"), Prepare(Call, Payload, Display).IsEmpty());
	const auto Error = FVaRestJson::Object().Set(TEXT("message"), TEXT("Missing")).Set(TEXT("path"), FVaRestJson::Array(TEXT("items"), 1));
	auto Json = FVaRestJson::Object().Set(TEXT("errors"), FVaRestJson::Array(Error));
	TestFalse(TEXT("Request errors without data"), FVaRestGraphQLResponse::Decode(Json).IsSuccess());
	Json.Set(TEXT("data"), FVaRestJson::Null());
	TestFalse(TEXT("Null data is not partial"), FVaRestGraphQLResponse::Decode(Json).IsPartial());
	Json.Set(TEXT("data"), FVaRestJson::Object());
	TestTrue(TEXT("Partial"), FVaRestGraphQLResponse::Decode(Json).IsPartial());
	for (const auto& Bad : {FVaRestJson::Object(), FVaRestJson::Array(), FVaRestJson::Object().Set(TEXT("errors"), FVaRestJson::Array()),
		FVaRestJson::Object().Set(TEXT("errors"), FVaRestJson::Array(42)), FVaRestJson::Object().Set(TEXT("data"), 10)})
		TestTrue(TEXT("Invalid envelope"), FVaRestGraphQLResponse::Decode(Bad).Error.Kind == EVaRestErrorKind::Decode);
	for (const auto& Bad : {Error.Clone().Set(TEXT("path"), FVaRestJson::Array(-1)),
		Error.Clone().Set(TEXT("path"), FVaRestJson::Array(TEXT("items"), 1.5)),
		Error.Clone().Set(TEXT("locations"), FVaRestJson::Array(FVaRestJson::Object().Set(TEXT("line"), 0))),
		Error.Clone().Set(TEXT("extensions"), false)})
	{
		Json.Set(TEXT("errors"), FVaRestJson::Array(Bad));
		TestTrue(TEXT("Invalid error detail"), FVaRestGraphQLResponse::Decode(Json).Error.Kind == EVaRestErrorKind::Decode);
	}
	FVaRestJsonConvertOptions Rules;
	Rules.bStrict = true;
	FString Problem;
	const auto Scores = Project<TArray<int32>>(FVaRestJson::Array(5, 10), Rules, Problem);
	TestTrue(TEXT("Typed list"), Scores && *Scores == TArray<int32>{5, 10});
	TestFalse(TEXT("Reject a string in a numeric list"), Project<TArray<int32>>(FVaRestJson::Array(5, TEXT("10")), Rules, Problem).IsSet());
	TestTrue(TEXT("List conversion includes the index"), Problem.Contains(TEXT("[1]")));
	Rules.MaxValues = 1;
	TestFalse(TEXT("Respect list limit"), Project<TArray<int32>>(FVaRestJson::Array(5, 10), Rules, Problem).IsSet());
	return true;
}

// Explicit integration filter, separate from the offline VaRest.* suite.
namespace VaRest::GraphQL::Interop
{
using FResult = TVaRestGraphQLResult<FVaRestJson>;
class FProbe final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	FVaRestClient Api = FVaRestClient::Make(TEXT("http://127.0.0.1:18779"));
	FVaRestGraphQL Graph{Api};
	FVaRestClient Outbox;
	const FString RunId = FGuid::NewGuid().ToString();
	int32 Balance = 0;
	FString Receipt;
	FDelegateHandle Listener;
	FVaRestGraphQLHandle Handle, Other;
	double Until = FPlatformTime::Seconds() + 35.;
	int Step = 0, FirstCount = 0, Frames = 0, Second = 0, Closed = 0, Inits = 0;
	bool bBusy = false;
	void Done(bool Passed, const TCHAR* Check, const FResult& Result)
	{
		if (!Passed) Test.AddError(FString::Printf(TEXT("GraphQL step %d %s / HTTP %d / %s / %s"), Step, Check,
			Result.Response.Status, *Result.Error.Message, *Result.Errors.ToString()));
		bBusy = false;
		++Step;
	}
public:
	explicit FProbe(FAutomationTestBase& InTest) : Test(InTest)
	{
		Graph.WithWebSocket(UVaRestSocketHub::GetForEditor(), TEXT("ws://127.0.0.1:18779/graphql"), [this]
		{
			++Inits;
			return FVaRestJson::Object().Set(TEXT("fixture"), TEXT("relay")).Set(TEXT("run"), RunId);
		});
	}
	~FProbe() override
	{
		if (Listener.IsValid())
		{
			Outbox.OnQueuedResult().Remove(Listener);
			Outbox.GetConnectivity()->ReportOnline();
			FString Ignored;
			Outbox.PauseOfflineQueue(Ignored);
		}
	}
	bool Update() override
	{
		if (FPlatformTime::Seconds() > Until)
		{
			Test.AddError(FString::Printf(TEXT("GraphQL timeout at step %d"), Step));
			Graph.CancelAll();
			Handle.Cancel();
			return true;
		}
		if (bBusy) return false;
		bBusy = true;
		switch (Step)
		{
		case 0:
			Handle = Graph.Query(TEXT("query Profile($id: ID!) { balance pilot(id: $id) { displayName inventory } }"))
				.Variable(TEXT("id"), TEXT("Pilot A")).Field(TEXT("pilot.displayName"))
				.OnComplete([this](const FResult& R)
				{
					Balance = R.Data[TEXT("balance")].AsInt(-1);
					Done(Balance >= 0 && R.IsPartial() && R.Value && R.Value->AsString() == TEXT("Pilot A") &&
						R.Errors.At(0).Path(TEXT("path[1]")).AsString() == TEXT("inventory") && R.Extensions[TEXT("fixture")].AsBool(), TEXT("partial"), R);
				}).Send();
			break;
		case 1: case 2: case 3: case 4: case 5:
			if (Step == 3) Api.SetBearerToken(TEXT("different-account"));
			Handle = Graph.Query(Step < 4 ? TEXT("query Read { count }") : TEXT("query NoStore { count }"))
				.CacheFor(60).Field(TEXT("count")).OnComplete([this](const FResult& R)
				{
					const int32 N = R.Value ? R.Value->AsInt() : -1;
					if (Step == 1) FirstCount = N;
					Done(R.IsSuccess() && N > 0 && (Step == 2 ? R.Response.bFromCache && N == FirstCount :
						!R.Response.bFromCache && (Step == 1 || N > FirstCount)), TEXT("partitioned cache and no-store"), R);
				}).Send();
			break;
		case 6:
			Handle = Graph.Mutation(TEXT("mutation LostAck { award(points: 10) }")).Retry(FVaRestRetryPolicy::Exponential(1))
				.IdempotencyKey(FGuid::NewGuid().ToString()).Field(TEXT("award")).OnComplete([this](const FResult& R)
				{ Done(R.IsSuccess() && R.Value && R.Value->AsInt() == Balance + 10 && R.Response.Attempts == 2, TEXT("lost acknowledgement"), R); }).Send();
			break;
		case 7:
			Handle = Graph.Query(TEXT("query Wrong { noSuchField }")).OnComplete([this](const FResult& R)
			{ Done(!R.IsSuccess() && R.Response.Status == 400 && R.Errors.Num() == 1, TEXT("validation errors"), R); }).Send();
			break;
		case 8:
			Handle = Graph.Subscribe(TEXT("subscription Stream { score(from: 4) }")).ViaSse().Field(TEXT("score"))
				.OnData([this](const FResult& R) { Test.TestTrue(TEXT("SSE ordered"), R.Value && R.Value->AsInt() == 4 + Frames); ++Frames; })
				.OnComplete([this](const FResult& R) { Done(R.IsSuccess() && Frames == 3, TEXT("SSE complete"), R); Frames = 0; }).Send();
			break;
		case 9:
			for (int Offset : {1, 7})
			{
				auto Stream = Graph.Subscribe(TEXT("subscription Score($from: Int!) { score(from: $from) }")).Variable(TEXT("from"), Offset)
					.Field(TEXT("score")).OnData([this, Offset](const FResult& R)
					{
						int& Count = Offset == 1 ? Frames : Second;
						Test.TestTrue(TEXT("Multiplexed stream ordered"), R.Value && R.Value->AsInt() == Offset + Count);
						++Count;
						if (Offset == 1) Handle.Cancel();
					}).OnComplete([this, Offset](const FResult& R)
					{
						Test.TestTrue(TEXT("Cancellation isolated"), Offset == 1 ? R.Error.Kind == EVaRestErrorKind::Canceled : R.IsSuccess());
						if (++Closed == 2) Done(Frames == 1 && Second == 3 && Inits == 1, TEXT("one connection"), R);
					}).Send();
				(Offset == 1 ? Handle : Other) = Stream;
			}
			break;
		case 10:
			Frames = 0;
			Handle = Graph.Subscribe(TEXT("subscription Reconnect { score(from: 2) }")).Reconnect(1)
				.OnData([this](const FResult&) { ++Frames; }).OnComplete([this](const FResult& R)
				{ Done(R.IsSuccess() && Frames == 3 && Inits == 3, TEXT("fresh init after 1012"), R); }).Send();
			break;
		case 11:
			Handle = Graph.Subscribe(TEXT("subscription Invalid { unknown }")).OnComplete([this](const FResult& R)
			{ Done(!R.IsSuccess() && R.Errors.Num() == 1, TEXT("WS operation error"), R); }).Send();
			break;
		case 12:
		{
			auto* Hub = UVaRestHub::GetForEditor();
			FString Name, Error;
			if (!Hub || !Hub->MakeQueueName(TEXT("graphql"), TEXT("interop"), FGuid::NewGuid().ToString(), Name, Error))
			{ Test.AddError(TEXT("Missing offline Hub")); return true; }
			Outbox = Hub->MakeClient(TEXT("http://127.0.0.1:18779"));
			Outbox.WithOfflineQueue(Name);
			if (!Outbox.ActivateOfflineQueue(Error) || !Error.IsEmpty()) { Test.AddError(Error); return true; }
			Listener = Outbox.OnQueuedResult().AddLambda([this](const FVaRestQueuedResult& Queued)
			{
				const auto Answer = FVaRestGraphQLResponse::FromReplay(Queued);
				Test.TestTrue(TEXT("Offline mutation replayed once"), !Receipt.IsEmpty() && Queued.QueueId == Receipt &&
					Answer.IsSuccess() && Answer.Data[TEXT("award")].AsInt() == Balance + 15);
				++Step;
				bBusy = false;
			});
			Outbox.GetConnectivity()->ReportOffline();
			Handle = FVaRestGraphQL(Outbox).Mutation(TEXT("mutation Offline { award(points: 5) }"))
				.IdempotencyKey(FGuid::NewGuid().ToString()).QueueWhenOffline()
				.OnQueued([this](const FString& Id) { Receipt = Id; Outbox.GetConnectivity()->ReportOnline(); })
				.OnComplete([this](const FResult& R) { Done(false, TEXT("offline admission"), R); }).Send();
			break;
		}
		case 13:
			Handle = Graph.Query(TEXT("query Slow { count }")).OnComplete([this](const FResult& R)
			{ Done(R.Error.Kind == EVaRestErrorKind::Canceled && !R.Value, TEXT("login replaced"), R); }).Send();
			Api.SetBearerToken(TEXT("another-account"));
			break;
		case 14:
			Handle = Graph.Mutation(TEXT("mutation NoKey { award(points: 1) }")).OnComplete([this](const FResult& R)
			{ Done(!R.IsSuccess() && R.Response.Status == 503 && R.Response.Attempts == 1, TEXT("unkeyed write sent once"), R); }).Send();
			break;
		case 15:
			Handle = Graph.Query(TEXT("query Empty { count }")).OnComplete([this](const FResult& R)
			{ Done(!R.IsSuccess() && R.Response.Status == 204 && !R.Value, TEXT("empty response rejected"), R); }).Send();
			break;
		default:
			return true;
		}
		return false;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestGraphQLPeerTest, "Interop.VaRest.GraphQL.ReferencePeer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FVaRestGraphQLPeerTest::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(VaRest::GraphQL::Interop::FProbe(*this));
	return true;
}
#endif
