// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"
#include "WebProfile.generated.h"

USTRUCT()
struct FWebProfile
{
	GENERATED_BODY()
	UPROPERTY() bool bOnline = false;
	UPROPERTY() FString CertificateHash;
};
