// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "VaRestHttpTypes.h"
#include "VaRestJsonConvert.h"

#include "VaRestHttpSettings.generated.h"

/** New HTTP clients use these defaults. Hub clients also use the JSON field naming and storage paths below. */
UCLASS(config = Engine, defaultconfig, meta = (DisplayName = "VaRest HTTP"))
class VARESTHTTP_API UVaRestHttpSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UVaRestHttpSettings(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	/** Default log level of every client (spec 4.5); the cvar VaRest.LogLevel overrides it at runtime */
	UPROPERTY(config, EditAnywhere, Category = "Logging")
	EVaRestLogLevel LogLevel = EVaRestLogLevel::Basic;

	/**
	 * Extra keys whose values are redacted in logs and traces, on top of the built-in rules (Inspector IN-13). Matched
	 * exactly after normalisation: lower case, '_', '-' and '.' removed (so player_pin also covers playerPin). Read when a
	 * client is made (FVaRestClient::Make): an edit in the editor reaches clients made afterwards (review M20).
	 */
	UPROPERTY(config, EditAnywhere, Category = "Logging")
	TArray<FString> RedactedKeys;

	/** Requests one client runs at once; the rest wait in a priority queue (spec 4.6) */
	UPROPERTY(config, EditAnywhere, Category = "Requests", meta = (ClampMin = "1"))
	int32 MaxConcurrent = 16;

	/**
	 * Seconds for a whole attempt; 0 = the engine's default ([HTTP] HttpTotalTimeout, 0 = none), or under a retry policy's
	 * Deadline the time left to it (plan decision 10)
	 */
	UPROPERTY(config, EditAnywhere, Category = "Requests", meta = (ClampMin = "0"))
	float Timeout = 0.f;

	/**
	 * Seconds without any transfer before an attempt fails. 0 = the total timeout when there is one (decision 30: the
	 * engine's own 30 s idle default would otherwise fire first, as a connection error), else the engine's default
	 * ([HTTP] HttpActivityTimeout, 30).
	 */
	UPROPERTY(config, EditAnywhere, Category = "Requests", meta = (ClampMin = "0"))
	float ActivityTimeout = 0.f;

	/**
	 * Largest response body parsed as JSON, in bytes; 0 = no limit. The arena DOM is about 4.2x its input (M2 final
	 * review), so this bounds a decode's memory: 32 MiB of JSON is about 135 MB of DOM. The HTTP transport stops a larger
	 * body as it arrives (Kind=Decode, nothing kept; an error response stays Kind=Http without its body); a transport that
	 * does not, fails it before anything is parsed (FVaRestJsonParseOptions::MaxInputBytes). Per client:
	 * FVaRestClient::WithMaxJsonBytes; per request: MaxJsonBytes().
	 */
	UPROPERTY(config, EditAnywhere, Category = "Requests", meta = (ClampMin = "0"))
	int64 MaxJsonBytes = 32 * 1024 * 1024;

	/** Default for new Hub clients. Controls how USTRUCT fields are written to JSON. */
	UPROPERTY(config, EditAnywhere, Category = "JSON", meta = (DisplayName = "Default JSON Field Naming",
		ToolTip = "Sets how new Hub clients write USTRUCT fields to JSON.\nUserId becomes userId (Camel Case) or user_id (Snake Case).\nReads accept mixed naming. Explicit JSON keys stay unchanged.\nOverride per client with WithNaming or per request with Naming before Body."))
	EVaRestJsonNaming Naming = EVaRestJsonNaming::CamelCase;

	/** Relative to ProjectSavedDir exactly once. Absolute roots retain the native storage-root normalization. */
	UPROPERTY(config, EditAnywhere, Category = "Storage")
	FString CacheRoot = TEXT("VaRest/Cache");
	UPROPERTY(config, EditAnywhere, Category = "Storage")
	FString QueueRoot = TEXT("VaRest/Queue");
	/** Explicit stable application profile; default PIE adds its own transient play-session partition. */
	UPROPERTY(config, EditAnywhere, Category = "Storage")
	FString StorageProfile = TEXT("Default");
};
