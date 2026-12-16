// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#include "VaRestClientCredentials.generated.h"

/** RFC 6749 2.3.1 client authentication, independent of the refresh-token grant. */
UENUM()
enum class EVaRestOAuthClientAuthMethod : uint8
{
	Basic,
	Form
};

/** A confidential client's client_credentials grant. No refresh token is required. */
USTRUCT()
struct VARESTHTTP_API FVaRestClientCredentialsConfig
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	FString TokenPath = TEXT("/oauth/token");
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	FString ClientId;
	/** Supply production credentials at runtime. Never shipped as a protected secret. */
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth", meta = (PasswordField = "true"))
	FString ClientSecret;
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	FString Scope;
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	EVaRestOAuthClientAuthMethod ClientAuthMethod = EVaRestOAuthClientAuthMethod::Basic;
	/** Must include a protectable object key; numeric-only pointers cannot protect a token under a root array. */
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	FString AccessTokenPath = TEXT("access_token");
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	FString ExpiresInPath = TEXT("expires_in");
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth")
	TArray<int32> RefreshStatuses = {401};
	UPROPERTY(EditAnywhere, Category = "VaRest|Auth", meta = (ClampMin = "0"))
	float RefreshLeadSeconds = 30.f;

	/** Metadata only. It never applies an endpoint's normal headers, auth, body or retry policy to a grant. */
	FName TraceEndpoint;

	/** No provider/log/request. Runtime providers require credentials. */
	bool Validate(FString& OutError, bool bRequireCredentials = true) const;
};
