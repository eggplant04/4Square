#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "OnlineSessionSettings.h"
#include "FSSessionSubsystem.generated.h"

class UWorld;

UENUM(BlueprintType)
enum class EFSSessionOperation : uint8
{
    None,
    Host,
    Find,
    Join,
    Leave,
    Destroy,
    QuickMatch
};

USTRUCT(BlueprintType)
struct FFSSessionResult
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    FString SessionId;

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    FString ServerName;

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    FString HostName;

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    FString MapName;

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    int32 CurrentPlayers = 0;

    UPROPERTY(BlueprintReadOnly, Category = "FourSquare|Online")
    int32 MaxPlayers = 0;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_ThreeParams(
    FFSOnSessionOperationComplete,
    EFSSessionOperation, Operation,
    bool, bSuccess,
    const FString&, ErrorMessage);

UCLASS()
class FOURSQUARE_API UFSSessionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()

public:
    virtual void Deinitialize() override;

    // MaxPlayers includes the host. Map is a World asset reference.
    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool HostSession(const FString& ServerName, int32 MaxPlayers,
        TSoftObjectPtr<UWorld> MatchMap);

    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool FindSessions(int32 MaxResults = 50);

    // Pass SessionId from a result returned by GetSessionResults.
    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool JoinSession(const FString& SessionId);

    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool LeaveSession(TSoftObjectPtr<UWorld> MenuMap);

    // Same cleanup as LeaveSession; intended for the host's Close Game button.
    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool DestroySession(TSoftObjectPtr<UWorld> MenuMap);

    // Search for a compatible match on MatchMap; host only if search succeeds
    // and finds no available match. Does not implement ranked matchmaking.
    UFUNCTION(BlueprintCallable, Category = "FourSquare|Online")
    bool QuickMatch(const FString& ServerName, int32 MaxPlayers,
        TSoftObjectPtr<UWorld> MatchMap, int32 MaxResults = 50);

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    TArray<FFSSessionResult> GetSessionResults() const { return Results; }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    bool IsBusy() const { return ActiveOperation != EFSSessionOperation::None; }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    bool HasSession() const;

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    EFSSessionOperation GetActiveOperation() const { return ActiveOperation; }

    UFUNCTION(BlueprintPure, Category = "FourSquare|Online")
    FString GetLastError() const { return LastError; }

    // Success for Host/Join means EOS completed the operation and travel was
    // requested, NOT that map loading or the network handshake has completed.
    UPROPERTY(BlueprintAssignable, Category = "FourSquare|Online")
    FFSOnSessionOperationComplete OnSessionOperationComplete;

private:
    enum class EPhase : uint8 { Idle, Creating, Finding, Joining, Destroying };

    EFSSessionOperation ActiveOperation = EFSSessionOperation::None;
    EPhase Phase = EPhase::Idle;
    FString LastError;

    IOnlineSessionPtr Sessions;
    TSharedPtr<FOnlineSessionSearch> Search;
    TArray<FOnlineSessionSearchResult> NativeResults;
    TArray<FFSSessionResult> Results;

    FString PendingServerName;
    FString PendingHostName;
    FString PendingMap;
    int32 PendingMaxPlayers = 4;

    FDelegateHandle CreateHandle;
    FDelegateHandle FindHandle;
    FDelegateHandle JoinHandle;
    FDelegateHandle DestroyHandle;

    bool Begin(EFSSessionOperation Operation, bool bNeedsAuthentication,
        bool bNeedsEmptySession);
    void Finish(bool bSuccess, const FString& Error = FString());
    void ClearDelegates();
    UWorld* GetSessionWorld() const;
    IOnlineSessionPtr ResolveSessions() const;
    FUniqueNetIdPtr GetAuthenticatedId() const;
    bool SetHostParameters(const FString& ServerName, int32 MaxPlayers,
        const TSoftObjectPtr<UWorld>& MatchMap);
    bool BeginHost();
    bool BeginFind(int32 MaxResults);
    bool BeginJoin(const FOnlineSessionSearchResult& Result);
    bool BeginLeave(EFSSessionOperation Operation,
        const TSoftObjectPtr<UWorld>& MenuMap);
    void ReturnToMenu();

    void HandleCreate(FName SessionName, bool bSuccess);
    void HandleFind(bool bSuccess);
    void HandleJoin(FName SessionName, EOnJoinSessionCompleteResult::Type Result);
    void HandleDestroy(FName SessionName, bool bSuccess);
};
