// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "PsDataAPI.h"
#include "RelayModel.generated.h"

UENUM()
enum class ERelayRank : uint8 { Rookie, Captain };
DESCRIBE_ENUM(ERelayRank);

UCLASS()
class URelayItem : public UPsData
{
	GENERATED_BODY()
public:
	DMETA(Event, Alias = "count")
	DPROP(int32, Count);
	DMETA(Alias = "name")
	DPROP(FString, Name);
};

UCLASS()
class URelayProfile : public UPsData
{
	GENERATED_BODY()
public:
	DMETA(Event, Alias = "level")
	DPROP(int32, Level);

	DMETA(Alias = "displayName")
	DPROP(FString, DisplayName);

	DMETA(Alias = "online")
	DPROP(bool, Online);

	DMETA(Alias = "items")
	DMAP(URelayItem*, Items);

	DMETA(Alias = "scores")
	DARRAY(int32, Scores);

	DMETA(Alias = "active")
	DPROP(URelayItem*, Active);

	DMETA(Strict, Alias = "base")
	DPROP(URelayItem*, Base);

	DMETA(Alias = "credits")
	DPROP(int64, Credits);

	DMETA(Alias = "price")
	DPROP(FPsDataFixedPoint, Price);

	DMETA(Alias = "meta")
	DPROP(FPsDataJson, Meta);

	DMETA(Hidden)
	DPROP(int32, LocalOnly);

	DPROP(int32, Token);
	DPROP(FPsDataBigInteger, Points);
	DPROP(ERelayRank, Rank);
	DPROP(FName, Callsign);
	DPROP(uint8, Lives);
	DPROP(float, Scale);
};
