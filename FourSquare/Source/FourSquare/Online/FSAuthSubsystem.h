#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Interfaces/OnlineIdentityInterface.h"
#include "FSAuthSubsystem.generated.h"

UENUM(BlueprintType)
enum class EFourSquareAuthState : uint8
{
    NotStarted,
    CheckingEntitlement,
    RetrievingUser,
    RetrievingProof,
    AuthenticatingEOS,
    Authenticated,
    Failed,
    ReauthenticationRequired
};

UENUM(BlueprintType)
enum class EFourSquareAuthProvider : uint8
{
    None,
    Meta,
    Steam
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
    FFourSquareAuthStateChanged,
    EFourSquareAuthState,
    NewState
);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
    FFourSquareAuthenticationComplete,
    bool,
    bSuccess,
    const FString&,
    ErrorMessage
);

UCLASS()
class FOURSQUARE_API UFSAuthSubsystem
    : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:

    virtual void Deinitialize() override;

    // -------------------------
    // Authentication
    // -------------------------

    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    void StartMetaLogin(bool bMetaPlatformReady);

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    bool IsAuthenticated() const;

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    EFourSquareAuthState GetAuthState() const
    {
        return AuthState;
    }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    EFourSquareAuthProvider GetAuthProvider() const
    {
        return AuthProvider;
    }

    // -------------------------
    // Player information
    // -------------------------

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    FString GetUsername() const
    {
        return Username;
    }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    FString GetMetaUserId() const
    {
        return MetaUserId;
    }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    FString GetEOSUniqueNetId() const;

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    FString GetLastError() const
    {
        return LastError;
    }

    // Used by our future C++ session subsystem.
    FUniqueNetIdPtr GetOnlineUserId() const;

    // -------------------------
    // Blueprint events
    // -------------------------

    UPROPERTY(BlueprintAssignable, Category = "FourSquare|Online")
    FFourSquareAuthStateChanged OnAuthStateChanged;

    UPROPERTY(BlueprintAssignable, Category = "FourSquare|Online")
    FFourSquareAuthenticationComplete OnAuthenticationComplete;

private:

    static constexpr int32 LocalUserNum = 0;

    EFourSquareAuthState AuthState =
        EFourSquareAuthState::NotStarted;

    EFourSquareAuthProvider AuthProvider =
        EFourSquareAuthProvider::None;

    FString Username;
    FString MetaUserId;
    FString LastError;

    IOnlineIdentityPtr EOSIdentity;

    FDelegateHandle LoginCompleteHandle;
    FDelegateHandle AuthExpirationHandle;

    // -------------------------
    // Meta authentication
    // -------------------------

    void RequestMetaEntitlement();
    void RequestMetaUser();
    void RequestMetaProof();

    // -------------------------
    // Shared EOS authentication
    // -------------------------

    void LoginToEOS(
        const FString& CredentialType,
        const FString& Token
    );

    void HandleEOSLoginComplete(
        int32 InLocalUserNum,
        bool bWasSuccessful,
        const FUniqueNetId& UserId,
        const FString& Error
    );

    void HandleAuthAboutToExpire(int32 InLocalUserNum);

    // -------------------------
    // Internal helpers
    // -------------------------

    void SetAuthState(EFourSquareAuthState NewState);

    void FailAuthentication(const FString& Error);

    void ClearLoginDelegate();
    void ClearIdentityDelegates();

    bool IsLoginInProgress() const;
};