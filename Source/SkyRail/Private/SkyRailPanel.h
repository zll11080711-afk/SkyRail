#pragma once

#include "CoreMinimal.h"
class AActor;
class APlayerController;

enum class ESkyRailCommand : uint8
{
    Rename, Pause, Resume, SetDefault, SetOverride, ClearOverride, Launch, Preview
};

// Actor is the train lead or a station. For train rows Destination is the
// individual override, null means the station default. For a berth, leave
// Name and Actor empty to display 'Free'. Detail is optional localized text.
struct FSkyRailOption
{
    AActor* Actor = nullptr;
    FString Name;
    FString Detail;
    AActor* Destination = nullptr;
    int32 TrackGraph = INDEX_NONE; // optional, filters round-trip ground stations
};

struct FSkyRailPanelData
{
    bool bLauncher = true;
    bool bPowered = false;
    bool bPaused = false;
    bool bClear = false;
    bool bExitClear = false;
    bool bCanLaunch = false;
    FString Name, Status, Clearance, Power, Exit, ETA;
    int32 Waiting = 0, Inbound = 0;
    AActor* DefaultReceiver = nullptr;
    AActor* CurrentTrain = nullptr;
    TArray<FSkyRailOption> Trains, Receivers, Launchers, RemoteStations, HomeReceivers, LocalStations, Slots;
    FString Feedback;             // transient server validation message, optional
    bool bPreviewing = false;
    int32 TrackGraph = INDEX_NONE; // origin, optional
};

struct FSkyRailPanel
{
    using FRead = TFunction<FSkyRailPanelData()>;
    // Subject is the train lead for individual actions, otherwise the station.
    // Choice is a receiver for SetDefault, SetOverride and Launch. Rename uses Text.
    using FSend = TFunction<void(ESkyRailCommand, AActor* Subject, AActor* Choice, const FString& Text)>;
    using FApply = TFunction<void(AActor* Train, AActor* OutReceiver, AActor* RemoteStation,
                                  AActor* ReturnLauncher, AActor* HomeReceiver, AActor* LocalStation)>;

    static void Open(APlayerController* Player, AActor* Target, FRead Read, FSend Send, FApply ApplyRoute = {});
    static void Close();
    static bool IsOpen();
    static bool ReduceShake();
    static bool ReduceFOV();
};

