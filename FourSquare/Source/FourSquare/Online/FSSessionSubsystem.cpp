#include "FSSessionSubsystem.h"
#include "FSAuthSubsystem.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"
#include "OnlineSubsystem.h"
#include "OnlineSubsystemUtils.h"
#include "Online/OnlineSessionNames.h"

DEFINE_LOG_CATEGORY_STATIC(LogFourSquareSession, Log, All);

namespace
{
    const FName ProtocolKey(TEXT("FS_PROTOCOL"));
    const FName ServerNameKey(TEXT("FS_SERVER_NAME"));
    const FName HostNameKey(TEXT("FS_HOST_NAME"));
    // Increment when incompatible multiplayer/gameplay changes are made.
    const FString ProtocolVersion(TEXT("FourSquare_1"));

    FString MapPackage(const TSoftObjectPtr<UWorld>& Map)
    {
        return Map.IsNull() ? FString() : Map.ToSoftObjectPath().GetLongPackageName();
    }
}

void UFSSessionSubsystem::Deinitialize()
{
    ClearDelegates();
    Search.Reset();
    NativeResults.Reset();
    Results.Reset();
    Sessions.Reset();
    ActiveOperation = EFSSessionOperation::None;
    Phase = EPhase::Idle;
    Super::Deinitialize();
}

UWorld* UFSSessionSubsystem::GetSessionWorld() const
{
    const UGameInstance* GI = GetGameInstance();
    return GI ? GI->GetWorld() : nullptr;
}

IOnlineSessionPtr UFSSessionSubsystem::ResolveSessions() const
{
    UWorld* World = GetSessionWorld();
    IOnlineSubsystem* OSS = World ? Online::GetSubsystem(World, FName(TEXT("EOS"))) : nullptr;
    return OSS ? OSS->GetSessionInterface() : nullptr;
}

FUniqueNetIdPtr UFSSessionSubsystem::GetAuthenticatedId() const
{
    UGameInstance* GI = GetGameInstance();
    UFSAuthSubsystem* Auth = GI ? GI->GetSubsystem<UFSAuthSubsystem>() : nullptr;
    return Auth && Auth->IsAuthenticated() ? Auth->GetOnlineUserId() : nullptr;
}

bool UFSSessionSubsystem::HasSession() const
{
    const IOnlineSessionPtr Interface = Sessions.IsValid() ? Sessions : ResolveSessions();
    return Interface.IsValid() && Interface->GetNamedSession(NAME_GameSession) != nullptr;
}

bool UFSSessionSubsystem::Begin(EFSSessionOperation Operation,
    bool bNeedsAuthentication, bool bNeedsEmptySession)
{
    if (IsBusy())
    {
        // Do not finish or overwrite the active request.
        UE_LOG(LogFourSquareSession, Warning, TEXT("A session operation is already running."));
        return false;
    }

    ActiveOperation = Operation;
    LastError.Reset();

    if (!GetSessionWorld())
    {
        Finish(false, TEXT("No game world available."));
        return false;
    }

    if (bNeedsAuthentication)
    {
        const FUniqueNetIdPtr Id = GetAuthenticatedId();
        if (!Id.IsValid() || !Id->IsValid())
        {
            Finish(false, TEXT("Authenticate with EOS first."));
            return false;
        }
    }

    // Use the same world-specific EOS instance as FSAuthSubsystem.
    // For cleanup, retain the interface that owns the session if available.
    if (bNeedsAuthentication || !Sessions.IsValid())
    {
        Sessions = ResolveSessions();
    }
    if (!Sessions.IsValid())
    {
        Finish(false, TEXT("EOS session interface is unavailable."));
        return false;
    }
    if (bNeedsEmptySession && Sessions->GetNamedSession(NAME_GameSession))
    {
        Finish(false, TEXT("Already in a session. Leave it first."));
        return false;
    }
    return true;
}

bool UFSSessionSubsystem::SetHostParameters(const FString& ServerName,
    int32 MaxPlayers, const TSoftObjectPtr<UWorld>& MatchMap)
{
    PendingMap = MapPackage(MatchMap);
    if (!FPackageName::IsValidLongPackageName(PendingMap) ||
        MaxPlayers < 2 || MaxPlayers > 64)
    {
        Finish(false, TEXT("Select a valid match map and 2-64 total players."));
        return false;
    }
    UFSAuthSubsystem* Auth = GetGameInstance()->GetSubsystem<UFSAuthSubsystem>();
    PendingHostName = Auth ? Auth->GetUsername() : FString();
    if (PendingHostName.IsEmpty())
    {
        PendingHostName = TEXT("Player");
    }
    PendingServerName = ServerName.TrimStartAndEnd().Left(48);
    if (PendingServerName.IsEmpty())
    {
        PendingServerName = TEXT("FourSquare Game");
    }
    PendingMaxPlayers = MaxPlayers;
    return true;
}

bool UFSSessionSubsystem::HostSession(const FString& ServerName,
    int32 MaxPlayers, TSoftObjectPtr<UWorld> MatchMap)
{
    return Begin(EFSSessionOperation::Host, true, true) &&
        SetHostParameters(ServerName, MaxPlayers, MatchMap) && BeginHost();
}

bool UFSSessionSubsystem::BeginHost()
{
    const FUniqueNetIdPtr Id = GetAuthenticatedId();
    if (!Id.IsValid() || !Id->IsValid())
    {
        Finish(false, TEXT("EOS authentication is no longer valid."));
        return false;
    }

    FOnlineSessionSettings Settings;
    Settings.NumPublicConnections = PendingMaxPlayers;
    Settings.NumPrivateConnections = 0;
    Settings.bIsLANMatch = false;
    Settings.bIsDedicated = false;
    Settings.bShouldAdvertise = true;
    Settings.bAllowJoinInProgress = true;
    Settings.bUseLobbiesIfAvailable = true;
    Settings.bUsesPresence = true; // OSS lobby path; no Epic social UI is used.
    Settings.bAllowJoinViaPresence = false;
    Settings.bAllowJoinViaPresenceFriendsOnly = false;
    Settings.bAllowInvites = false;
    Settings.bUseLobbiesVoiceChatIfAvailable = false;
    Settings.BuildUniqueId = GetBuildUniqueId();
    Settings.Set(ProtocolKey, ProtocolVersion, EOnlineDataAdvertisementType::ViaOnlineService);
    Settings.Set(ServerNameKey, PendingServerName, EOnlineDataAdvertisementType::ViaOnlineService);
    Settings.Set(HostNameKey, PendingHostName, EOnlineDataAdvertisementType::ViaOnlineService);
    Settings.Set(SETTING_MAPNAME, PendingMap, EOnlineDataAdvertisementType::ViaOnlineService);

    Phase = EPhase::Creating;
    CreateHandle = Sessions->AddOnCreateSessionCompleteDelegate_Handle(
        FOnCreateSessionCompleteDelegate::CreateUObject(this, &ThisClass::HandleCreate));
    UE_LOG(LogFourSquareSession, Log, TEXT("Creating EOS lobby (%d players)."), PendingMaxPlayers);
    if (!Sessions->CreateSession(*Id, NAME_GameSession, Settings))
    {
        if (Phase == EPhase::Creating) Finish(false, TEXT("CreateSession could not start."));
        return false;
    }
    return true;
}

void UFSSessionSubsystem::HandleCreate(FName SessionName, bool bSuccess)
{
    if (SessionName != NAME_GameSession || Phase != EPhase::Creating) return;
    if (!bSuccess || !GetSessionWorld())
    {
        Finish(false, TEXT("EOS lobby creation failed or world is unavailable."));
        return;
    }
    UE_LOG(LogFourSquareSession, Log, TEXT("Lobby created. Opening %s?listen"), *PendingMap);
    UGameplayStatics::OpenLevel(GetSessionWorld(), FName(*PendingMap), true, TEXT("listen"));
    Finish(true);
}

bool UFSSessionSubsystem::FindSessions(int32 MaxResults)
{
    return Begin(EFSSessionOperation::Find, true, true) && BeginFind(MaxResults);
}

bool UFSSessionSubsystem::QuickMatch(const FString& ServerName,
    int32 MaxPlayers, TSoftObjectPtr<UWorld> MatchMap, int32 MaxResults)
{
    return Begin(EFSSessionOperation::QuickMatch, true, true) &&
        SetHostParameters(ServerName, MaxPlayers, MatchMap) && BeginFind(MaxResults);
}

bool UFSSessionSubsystem::BeginFind(int32 MaxResults)
{
    NativeResults.Reset();
    Results.Reset();
    const FUniqueNetIdPtr Id = GetAuthenticatedId();
    if (!Id.IsValid() || !Id->IsValid())
    {
        Finish(false, TEXT("EOS authentication is no longer valid."));
        return false;
    }

    Search = MakeShared<FOnlineSessionSearch>();
    Search->bIsLanQuery = false;
    Search->MaxSearchResults = FMath::Clamp(MaxResults, 1, 200);
    Search->QuerySettings.Set(SEARCH_LOBBIES, true, EOnlineComparisonOp::Equals);
    Search->QuerySettings.Set(ProtocolKey, ProtocolVersion, EOnlineComparisonOp::Equals);
    if (ActiveOperation == EFSSessionOperation::QuickMatch)
    {
        Search->QuerySettings.Set(SETTING_MAPNAME, PendingMap, EOnlineComparisonOp::Equals);
    }

    Phase = EPhase::Finding;
    FindHandle = Sessions->AddOnFindSessionsCompleteDelegate_Handle(
        FOnFindSessionsCompleteDelegate::CreateUObject(this, &ThisClass::HandleFind));
    UE_LOG(LogFourSquareSession, Log, TEXT("Searching for EOS lobbies."));
    if (!Sessions->FindSessions(*Id, Search.ToSharedRef()))
    {
        if (Phase == EPhase::Finding) Finish(false, TEXT("FindSessions could not start."));
        return false;
    }
    return true;
}

void UFSSessionSubsystem::HandleFind(bool bSuccess)
{
    if (Phase != EPhase::Finding) return;
    if (!bSuccess || !Search.IsValid())
    {
        Finish(false, TEXT("EOS lobby search failed."));
        return;
    }

    const FUniqueNetIdPtr LocalId = GetAuthenticatedId();
    for (const FOnlineSessionSearchResult& Result : Search->SearchResults)
    {
        if (!Result.IsValid()) continue;
        const FOnlineSession& Session = Result.Session;
        FString Protocol;
        if (!Session.SessionSettings.Get(ProtocolKey, Protocol) || Protocol != ProtocolVersion) continue;
        if (Session.NumOpenPublicConnections <= 0) continue;
        if (LocalId.IsValid() && Session.OwningUserId.IsValid() &&
            *Session.OwningUserId == *LocalId) continue;

        FFSSessionResult Entry;
        Entry.SessionId = Result.GetSessionIdStr();
        if (Entry.SessionId.IsEmpty()) continue;
        Session.SessionSettings.Get(ServerNameKey, Entry.ServerName);
        Session.SessionSettings.Get(HostNameKey, Entry.HostName);
        Session.SessionSettings.Get(SETTING_MAPNAME, Entry.MapName);
        if (ActiveOperation == EFSSessionOperation::QuickMatch && Entry.MapName != PendingMap) continue;
        if (Entry.ServerName.IsEmpty()) Entry.ServerName = TEXT("FourSquare Game");
        if (Entry.HostName.IsEmpty()) Entry.HostName = Session.OwningUserName;
        Entry.MaxPlayers = Session.SessionSettings.NumPublicConnections;
        if (Entry.MaxPlayers <= 0) continue;
        Entry.CurrentPlayers = FMath::Clamp(Entry.MaxPlayers - Session.NumOpenPublicConnections, 0, Entry.MaxPlayers);
        NativeResults.Add(Result);
        Results.Add(MoveTemp(Entry));
    }

    UE_LOG(LogFourSquareSession, Log, TEXT("Found %d available FourSquare lobbies."), Results.Num());
    if (ActiveOperation != EFSSessionOperation::QuickMatch)
    {
        Finish(true);
        return;
    }

    // Remove the search callback before starting another async operation.
    ClearDelegates();
    Phase = EPhase::Idle;
    if (NativeResults.IsEmpty())
    {
        UE_LOG(LogFourSquareSession, Log, TEXT("No match found; hosting a new game."));
        BeginHost();
        return;
    }

    // Prefer the fullest available match to help populate four-player games.
    int32 Best = 0;
    for (int32 I = 1; I < Results.Num(); ++I)
    {
        if (Results[I].CurrentPlayers > Results[Best].CurrentPlayers) Best = I;
    }
    BeginJoin(NativeResults[Best]);
}

bool UFSSessionSubsystem::JoinSession(const FString& SessionId)
{
    if (!Begin(EFSSessionOperation::Join, true, true)) return false;
    const int32 Index = Results.IndexOfByPredicate([&SessionId](const FFSSessionResult& Entry)
        {
            return Entry.SessionId == SessionId;
        });
    if (!NativeResults.IsValidIndex(Index))
    {
        Finish(false, TEXT("Search result no longer available. Refresh the list."));
        return false;
    }
    return BeginJoin(NativeResults[Index]);
}

bool UFSSessionSubsystem::BeginJoin(const FOnlineSessionSearchResult& Result)
{
    const FUniqueNetIdPtr Id = GetAuthenticatedId();
    if (!Id.IsValid() || !Id->IsValid() || !Result.IsValid())
    {
        Finish(false, TEXT("Invalid authentication or session search result."));
        return false;
    }
    Phase = EPhase::Joining;
    JoinHandle = Sessions->AddOnJoinSessionCompleteDelegate_Handle(
        FOnJoinSessionCompleteDelegate::CreateUObject(this, &ThisClass::HandleJoin));
    UE_LOG(LogFourSquareSession, Log, TEXT("Joining EOS lobby."));
    if (!Sessions->JoinSession(*Id, NAME_GameSession, Result))
    {
        if (Phase == EPhase::Joining) Finish(false, TEXT("JoinSession could not start."));
        return false;
    }
    return true;
}

void UFSSessionSubsystem::HandleJoin(FName SessionName, EOnJoinSessionCompleteResult::Type Result)
{
    if (SessionName != NAME_GameSession || Phase != EPhase::Joining) return;
    if (Result != EOnJoinSessionCompleteResult::Success)
    {
        FString Error;
        switch (Result)
        {
        case EOnJoinSessionCompleteResult::SessionIsFull: Error = TEXT("Session is full."); break;
        case EOnJoinSessionCompleteResult::SessionDoesNotExist: Error = TEXT("Session no longer exists."); break;
        case EOnJoinSessionCompleteResult::CouldNotRetrieveAddress: Error = TEXT("Could not retrieve host address."); break;
        case EOnJoinSessionCompleteResult::AlreadyInSession: Error = TEXT("Already in a session."); break;
        default: Error = TEXT("EOS join failed; check LogOnlineSession."); break;
        }
        Finish(false, Error);
        return;
    }

    FString Address;
    APlayerController* PC = GetSessionWorld() ? GetSessionWorld()->GetFirstPlayerController() : nullptr;
    if (!PC || !Sessions->GetResolvedConnectString(NAME_GameSession, Address) || Address.IsEmpty())
    {
        // The lobby may already exist locally. LeaveSession can clean it up.
        Finish(false, TEXT("Joined lobby but cannot travel to host. Leave session and retry."));
        return;
    }
    UE_LOG(LogFourSquareSession, Log, TEXT("Lobby joined. Requesting ClientTravel (EOS address: %s)."),
        Address.StartsWith(TEXT("EOS:"), ESearchCase::IgnoreCase) ? TEXT("yes") : TEXT("no"));
    PC->ClientTravel(Address, TRAVEL_Absolute);
    Finish(true);
}

bool UFSSessionSubsystem::LeaveSession(TSoftObjectPtr<UWorld> MenuMap)
{
    return BeginLeave(EFSSessionOperation::Leave, MenuMap);
}

bool UFSSessionSubsystem::DestroySession(TSoftObjectPtr<UWorld> MenuMap)
{
    return BeginLeave(EFSSessionOperation::Destroy, MenuMap);
}

bool UFSSessionSubsystem::BeginLeave(EFSSessionOperation Operation, const TSoftObjectPtr<UWorld>& MenuMap)
{
    // Allow cleanup even if auth has expired.
    if (!Begin(Operation, false, false)) return false;
    PendingMap = MapPackage(MenuMap);
    if (!FPackageName::IsValidLongPackageName(PendingMap))
    {
        Finish(false, TEXT("Select a valid menu map."));
        return false;
    }
    if (!Sessions->GetNamedSession(NAME_GameSession))
    {
        ReturnToMenu();
        return true;
    }
    Phase = EPhase::Destroying;
    DestroyHandle = Sessions->AddOnDestroySessionCompleteDelegate_Handle(
        FOnDestroySessionCompleteDelegate::CreateUObject(this, &ThisClass::HandleDestroy));
    UE_LOG(LogFourSquareSession, Log, TEXT("Leaving/destroying local EOS session."));
    if (!Sessions->DestroySession(NAME_GameSession))
    {
        if (Phase == EPhase::Destroying) Finish(false, TEXT("DestroySession could not start."));
        return false;
    }
    return true;
}

void UFSSessionSubsystem::HandleDestroy(FName SessionName, bool bSuccess)
{
    if (SessionName != NAME_GameSession || Phase != EPhase::Destroying) return;
    if (!bSuccess)
    {
        Finish(false, TEXT("EOS session cleanup failed. Retry or restart the game."));
        return;
    }
    ReturnToMenu();
}

void UFSSessionSubsystem::ReturnToMenu()
{
    if (!GetSessionWorld())
    {
        Finish(false, TEXT("No world available for menu travel."));
        return;
    }
    Results.Reset();
    NativeResults.Reset();
    Search.Reset();
    UE_LOG(LogFourSquareSession, Log, TEXT("Session left. Returning to menu."));
    // Absolute travel clears inherited ?listen and disconnects a remote client.
    UGameplayStatics::OpenLevel(GetSessionWorld(), FName(*PendingMap), true);
    Finish(true);
}

void UFSSessionSubsystem::ClearDelegates()
{
    if (Sessions.IsValid())
    {
        if (CreateHandle.IsValid()) Sessions->ClearOnCreateSessionCompleteDelegate_Handle(CreateHandle);
        if (FindHandle.IsValid()) Sessions->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
        if (JoinHandle.IsValid()) Sessions->ClearOnJoinSessionCompleteDelegate_Handle(JoinHandle);
        if (DestroyHandle.IsValid()) Sessions->ClearOnDestroySessionCompleteDelegate_Handle(DestroyHandle);
    }
    CreateHandle.Reset();
    FindHandle.Reset();
    JoinHandle.Reset();
    DestroyHandle.Reset();
}

void UFSSessionSubsystem::Finish(bool bSuccess, const FString& Error)
{
    ClearDelegates();
    Phase = EPhase::Idle;
    const EFSSessionOperation Completed = ActiveOperation;
    ActiveOperation = EFSSessionOperation::None;
    LastError = bSuccess ? FString() : Error;
    if (bSuccess)
    {
        UE_LOG(LogFourSquareSession, Log, TEXT("Operation %s succeeded."), *UEnum::GetValueAsString(Completed));
    }
    else
    {
        UE_LOG(LogFourSquareSession, Error, TEXT("Operation %s failed: %s"), *UEnum::GetValueAsString(Completed), *LastError);
    }
    // Copy the error so listeners can safely start a new request from this event.
    const FString CompletedError = LastError;
    OnSessionOperationComplete.Broadcast(Completed, bSuccess, CompletedError);
}
