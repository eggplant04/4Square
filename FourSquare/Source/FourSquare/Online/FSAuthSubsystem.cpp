#include "FSAuthSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/OnlineReplStructs.h"

#include "OnlineSubsystem.h"
#include "OnlineSubsystemUtils.h"

#include "EOSShared.h"
#include "eos_common.h"

#include "OVRPlatformSubsystem.h"
#include "OVRPlatformCppRequests.h"
#include "OVRPlatformTypes.h"

DEFINE_LOG_CATEGORY_STATIC(LogFourSquareAuth, Log, All);

// ========================================================
// INITIALISATION / CLEANUP
// ========================================================

void UFSAuthSubsystem::Deinitialize()
{
    ClearIdentityDelegates();

    EOSIdentity.Reset();

    AuthState = EFourSquareAuthState::NotStarted;
    AuthProvider = EFourSquareAuthProvider::None;

    Username.Empty();
    MetaUserId.Empty();
    LastError.Empty();

    Super::Deinitialize();
}

// ========================================================
// START META LOGIN
// ========================================================

void UFSAuthSubsystem::StartMetaLogin(
    bool bMetaPlatformReady)
{
    if (IsLoginInProgress() || IsAuthenticated())
    {
        return;
    }

    if (AuthState ==
        EFourSquareAuthState::ReauthenticationRequired)
    {
        UE_LOG(LogFourSquareAuth, Warning,
            TEXT("Restart required to authenticate again."));
        return;
    }

    LastError.Empty();
    Username.Empty();
    MetaUserId.Empty();

    AuthProvider = EFourSquareAuthProvider::Meta;

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("Starting Meta authentication..."));

    if (!bMetaPlatformReady)
    {
        FailAuthentication(
            TEXT("Meta Platform failed to initialise."));
        return;
    }

    UGameInstance* GameInstance = GetGameInstance();

    if (!IsValid(GameInstance))
    {
        FailAuthentication(TEXT("Invalid Game Instance."));
        return;
    }

    UOvrPlatformSubsystem* MetaSubsystem =
        GameInstance->GetSubsystem<UOvrPlatformSubsystem>();

    if (!IsValid(MetaSubsystem))
    {
        FailAuthentication(
            TEXT("Meta Platform subsystem not found."));
        return;
    }

    MetaSubsystem->StartMessagePump();

    RequestMetaEntitlement();
}

// ========================================================
// META ENTITLEMENT
// ========================================================

void UFSAuthSubsystem::RequestMetaEntitlement()
{
    SetAuthState(
        EFourSquareAuthState::CheckingEntitlement);

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("Checking Meta entitlement..."));

    OvrPlatform_Entitlement_GetIsViewerEntitled(
        GetGameInstance(),

        OvrPlatform_Entitlement_GetIsViewerEntitled_Delegate
        ::CreateWeakLambda(this,
            [this](bool bSuccess, FString Error)
            {
                if (AuthState !=
                    EFourSquareAuthState::CheckingEntitlement)
                {
                    return;
                }

                if (!bSuccess)
                {
                    FailAuthentication(
                        TEXT("Meta entitlement failed: ") + Error);
                    return;
                }

                UE_LOG(LogFourSquareAuth, Log,
                    TEXT("Meta entitlement passed."));

                RequestMetaUser();
            })
    );
}

// ========================================================
// META USER INFORMATION
// ========================================================

void UFSAuthSubsystem::RequestMetaUser()
{
    SetAuthState(
        EFourSquareAuthState::RetrievingUser);

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("Requesting Meta user information..."));

    OvrPlatform_User_GetLoggedInUser(
        GetGameInstance(),

        OvrPlatform_User_GetLoggedInUser_Delegate
        ::CreateWeakLambda(this,
            [this](
                bool bSuccess,
                FOvrUserPtr User,
                FString Error)
            {
                if (AuthState !=
                    EFourSquareAuthState::RetrievingUser)
                {
                    return;
                }

                if (!bSuccess || !User.IsValid())
                {
                    FailAuthentication(
                        TEXT("Failed to retrieve Meta user: ")
                        + Error);
                    return;
                }

                MetaUserId = LexToString(static_cast<uint64>(User->ID));

                Username = User->OculusID;

                if (MetaUserId.IsEmpty() ||
                    MetaUserId == TEXT("0") ||
                    !MetaUserId.IsNumeric())
                {
                    FailAuthentication(
                        TEXT("Meta returned an invalid user ID."));
                    return;
                }

                if (Username.IsEmpty())
                {
                    Username = TEXT("Player");
                }

                UE_LOG(LogFourSquareAuth, Log,
                    TEXT("Meta user retrieved successfully."));

                RequestMetaProof();
            })
    );
}

// ========================================================
// META AUTHENTICATION PROOF
// ========================================================

void UFSAuthSubsystem::RequestMetaProof()
{
    SetAuthState(
        EFourSquareAuthState::RetrievingProof);

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("Requesting Meta user proof..."));

    OvrPlatform_User_GetUserProof(
        GetGameInstance(),

        OvrPlatform_User_GetUserProof_Delegate
        ::CreateWeakLambda(this,
            [this](
                bool bSuccess,
                FOvrUserProofPtr Proof,
                FString Error)
            {
                if (AuthState !=
                    EFourSquareAuthState::RetrievingProof)
                {
                    return;
                }

                if (!bSuccess || !Proof.IsValid())
                {
                    FailAuthentication(
                        TEXT("Failed to retrieve Meta user proof."));
                    return;
                }

                if (Proof->Nonce.IsEmpty())
                {
                    FailAuthentication(
                        TEXT("Meta returned an empty nonce."));
                    return;
                }

                UE_LOG(LogFourSquareAuth, Log,
                    TEXT("Meta user proof retrieved successfully."));

                // EOS requires the format:
                // UserID|Nonce

                const FString Token =
                    MetaUserId + TEXT("|") + Proof->Nonce;

                const FString CredentialType =
                    FString(TEXT("externalauth:")) +
                    LexToString(
                        EOS_EExternalCredentialType::
                        EOS_ECT_OCULUS_USERID_NONCE
                    );

                // Never log or save this token.

                LoginToEOS(CredentialType, Token);
            })
    );
}

// ========================================================
// SHARED EOS LOGIN
// ========================================================

void UFSAuthSubsystem::LoginToEOS(
    const FString& CredentialType,
    const FString& Token)
{
    SetAuthState(
        EFourSquareAuthState::AuthenticatingEOS);

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("Authenticating with EOS Connect..."));

    if (Token.IsEmpty())
    {
        FailAuthentication(
            TEXT("Authentication token is empty."));
        return;
    }

    UGameInstance* GameInstance = GetGameInstance();

    UWorld* World = GameInstance
        ? GameInstance->GetWorld()
        : nullptr;

    if (!World)
    {
        FailAuthentication(
            TEXT("No valid world for EOS authentication."));
        return;
    }

    // Use the world-specific subsystem.
    // Important when testing inside PIE.

    IOnlineSubsystem* EOSSubsystem =
        Online::GetSubsystem(World, FName(TEXT("EOS")));

    if (!EOSSubsystem)
    {
        FailAuthentication(
            TEXT("EOS Online Subsystem not found."));
        return;
    }

    ClearIdentityDelegates();

    EOSIdentity = EOSSubsystem->GetIdentityInterface();

    if (!EOSIdentity.IsValid())
    {
        FailAuthentication(
            TEXT("EOS Identity Interface is invalid."));
        return;
    }

    // Avoid starting a duplicate login.

    if (EOSIdentity->GetLoginStatus(LocalUserNum) ==
        ELoginStatus::LoggedIn)
    {
        FailAuthentication(
            TEXT("An EOS user is already logged in."));
        return;
    }

    LoginCompleteHandle =
        EOSIdentity->AddOnLoginCompleteDelegate_Handle(
            LocalUserNum,

            FOnLoginCompleteDelegate::CreateUObject(
                this,
                &UFSAuthSubsystem::
                HandleEOSLoginComplete
            )
        );

    FOnlineAccountCredentials Credentials;

    Credentials.Type = CredentialType;
    Credentials.Id = Username;
    Credentials.Token = Token;

    const bool bLoginStarted =
        EOSIdentity->Login(
            LocalUserNum,
            Credentials
        );

    if (!bLoginStarted &&
        AuthState == EFourSquareAuthState::AuthenticatingEOS)
    {
        FailAuthentication(
            TEXT("EOS rejected the login request."));
    }
}

// ========================================================
// EOS LOGIN CALLBACK
// ========================================================

void UFSAuthSubsystem::HandleEOSLoginComplete(
    int32 InLocalUserNum,
    bool bWasSuccessful,
    const FUniqueNetId& UserId,
    const FString& Error)
{
    if (InLocalUserNum != LocalUserNum ||
        AuthState != EFourSquareAuthState::AuthenticatingEOS)
    {
        return;
    }

    ClearLoginDelegate();

    if (!bWasSuccessful)
    {
        FailAuthentication(
            TEXT("EOS login failed: ") + Error);
        return;
    }

    if (!UserId.IsValid() || !EOSIdentity.IsValid())
    {
        FailAuthentication(
            TEXT("EOS returned an invalid player identity."));
        return;
    }

    const FUniqueNetIdPtr NetId =
        EOSIdentity->GetUniquePlayerId(LocalUserNum);

    if (!NetId.IsValid() ||
        !NetId->IsValid() ||
        EOSIdentity->GetLoginStatus(LocalUserNum) !=
        ELoginStatus::LoggedIn)
    {
        FailAuthentication(
            TEXT("EOS identity was not registered correctly."));
        return;
    }

    // Cache the authenticated identity on the local player.

    if (UGameInstance* GameInstance = GetGameInstance())
    {
        if (ULocalPlayer* LocalPlayer =
            GameInstance->GetFirstGamePlayer())
        {
            FUniqueNetIdRepl ReplicatedId;
            ReplicatedId.SetUniqueNetId(NetId);

            LocalPlayer->SetCachedUniqueNetId(ReplicatedId);
        }
    }

    AuthExpirationHandle =
        EOSIdentity->AddOnAuthAboutToExpireDelegate_Handle(
            FOnAuthAboutToExpireDelegate::CreateUObject(
                this,
                &UFSAuthSubsystem::
                HandleAuthAboutToExpire
            )
        );

    LastError.Empty();

    SetAuthState(
        EFourSquareAuthState::Authenticated);

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("EOS authentication successful."));

    UE_LOG(LogFourSquareAuth, Log,
        TEXT("FourSquare is ready for online multiplayer."));

    OnAuthenticationComplete.Broadcast(true, FString());
}

// ========================================================
// AUTHENTICATION EXPIRATION
// ========================================================

void UFSAuthSubsystem::HandleAuthAboutToExpire(
    int32 InLocalUserNum)
{
    if (InLocalUserNum != LocalUserNum)
    {
        return;
    }

    LastError =
        TEXT("EOS authentication needs to be renewed.");

    UE_LOG(LogFourSquareAuth, Warning,
        TEXT("%s"), *LastError);

    // The initial implementation requires a restart.
    // Fresh-token renewal will be implemented separately.

    SetAuthState(
        EFourSquareAuthState::ReauthenticationRequired);
}

// ========================================================
// PLAYER INFORMATION
// ========================================================

bool UFSAuthSubsystem::IsAuthenticated() const
{
    return AuthState ==
        EFourSquareAuthState::Authenticated
        && EOSIdentity.IsValid()
        && EOSIdentity->GetLoginStatus(LocalUserNum) ==
        ELoginStatus::LoggedIn;
}

FUniqueNetIdPtr
UFSAuthSubsystem::GetOnlineUserId() const
{
    if (!IsAuthenticated())
    {
        return nullptr;
    }

    return EOSIdentity->GetUniquePlayerId(LocalUserNum);
}

FString
UFSAuthSubsystem::GetEOSUniqueNetId() const
{
    const FUniqueNetIdPtr NetId = GetOnlineUserId();

    return NetId.IsValid()
        ? NetId->ToString()
        : FString();
}

// ========================================================
// INTERNAL HELPERS
// ========================================================

void UFSAuthSubsystem::SetAuthState(
    EFourSquareAuthState NewState)
{
    if (AuthState == NewState)
    {
        return;
    }

    AuthState = NewState;

    OnAuthStateChanged.Broadcast(AuthState);
}

void UFSAuthSubsystem::FailAuthentication(
    const FString& Error)
{
    ClearIdentityDelegates();

    LastError = Error;

    UE_LOG(LogFourSquareAuth, Error,
        TEXT("%s"), *LastError);

    SetAuthState(
        EFourSquareAuthState::Failed);

    OnAuthenticationComplete.Broadcast(false, LastError);
}

void UFSAuthSubsystem::ClearLoginDelegate()
{
    if (EOSIdentity.IsValid() &&
        LoginCompleteHandle.IsValid())
    {
        EOSIdentity->ClearOnLoginCompleteDelegate_Handle(
            LocalUserNum,
            LoginCompleteHandle
        );
    }

    LoginCompleteHandle.Reset();
}

void UFSAuthSubsystem::ClearIdentityDelegates()
{
    ClearLoginDelegate();

    if (EOSIdentity.IsValid() &&
        AuthExpirationHandle.IsValid())
    {
        EOSIdentity->ClearOnAuthAboutToExpireDelegate_Handle(
            AuthExpirationHandle
        );
    }

    AuthExpirationHandle.Reset();
}

bool UFSAuthSubsystem::IsLoginInProgress() const
{
    switch (AuthState)
    {
    case EFourSquareAuthState::CheckingEntitlement:
    case EFourSquareAuthState::RetrievingUser:
    case EFourSquareAuthState::RetrievingProof:
    case EFourSquareAuthState::AuthenticatingEOS:
        return true;

    default:
        return false;
    }
}