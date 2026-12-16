// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "VaRestSioArguments.h"
#include "VaRestSocketMessage.h"
#include "VaRestSioEvent.generated.h"

/** Every copy shares the original native reply token, its once flag and connection/namespace pin. */
USTRUCT()
struct VARESTSOCKETIO_API FVaRestSioAck
{
	GENERATED_BODY()
	bool IsValid() const { return Message.bHasId && Message.Kind == EVaRestSocketMessageKind::Request; }
	bool CanReplyOnGT() const { return IsValid() && Message.CanReplyOnGT(); }
	EVaRestSendResult SendArguments(FVaRestSocketArgumentsWriter Arguments) const { return Message.ReplyArguments(Arguments); }
	template <typename... A> EVaRestSendResult Send(A&&... Args) const
	{
		auto Write = [&](auto& Writer, const FVaRestJsonConvertOptions& Options, FVaRestJsonError& Error, TFunctionRef<bool()> WithinBudget)
		{ VaRest::Sio::FArgumentWriter Into{Writer, Options, Error, WithinBudget}; return (Into.Value(Args) && ...); };
		return Message.ReplyArguments(Write);
	}
	/** An already parsed argument array, including the empty array for ack(). */
	EVaRestSendResult SendArray(const FVaRestJson& Args) const;
	static FVaRestSioAck FromMessage(FVaRestSocketMessage Value) { FVaRestSioAck Out; Out.Message = MoveTemp(Value); return Out; }
private:
	FVaRestSocketMessage Message;
};

/** Immutable native event view; placeholders and the optional recovery offset remain visible in Args. */
USTRUCT()
struct VARESTSOCKETIO_API FVaRestSioEvent
{
	GENERATED_BODY()
	UPROPERTY() FString Namespace;
	UPROPERTY() FString Name;
	UPROPERTY() FVaRestJson Args;
	UPROPERTY() int32 NumAttachments = 0;
	UPROPERTY() FVaRestSioAck Ack;
	UPROPERTY() FString Offset;
	TConstArrayView<uint8> Attachment(int32 Index) const;
	template <typename T> TOptional<T> TryArg(int32 Index) const
	{
		const auto Value = Args.At(Index);
		if constexpr (std::is_same_v<T, FVaRestJson>) { if (Value.IsValid()) return Value; return {}; }
		else if constexpr (std::is_same_v<T, TArray<uint8>>)
		{
			const auto Placeholder = Value.Get(TEXT("_placeholder")), Number = Value.Get(TEXT("num"));
			const auto Id = Number.TryGet<int32>();
			if (Placeholder.IsBool() && Placeholder.AsBool() && Id.IsSet() && Native.Attachments.IsValidIndex(Id.GetValue()) && Native.Attachments[Id.GetValue()]) return *Native.Attachments[Id.GetValue()];
			return Value.TryGet<T>();
		}
		else if constexpr (VaRest::Json::bHasScriptStruct<T> && !std::is_same_v<T, FVaRestJson>)
		{
			T Out{}; FVaRestJsonConvertOptions Options; Options.BytesResolver = VaRest::WebSocket::MakePlaceholderBytesReader(Native.Attachments);
			if (FVaRestJsonConvert::JsonToStruct(Value, VaRest::Json::GetScriptStruct<T>(), &Out, Options)) return MoveTemp(Out);
			return {};
		}
		else return Value.TryGet<T>();
	}
	template <typename T> T Arg(int32 Index) const { return TryArg<T>(Index).Get(T{}); }
	static FVaRestSioEvent FromMessage(FVaRestSocketMessage Message, FString RecoveryOffset = {});
	const FVaRestSocketMessage& GetNativeMessage() const { return Native; }
private:
	FVaRestSocketMessage Native;
};
