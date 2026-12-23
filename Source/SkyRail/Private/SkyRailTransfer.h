#pragma once

#include "CoreMinimal.h"

class AFGTrain;
class AFGLocomotive;
class AFGRailroadVehicle;
struct FRailroadTrackPosition;

// A game-thread snapshot. Raw pointers must not be retained across ticks.
// Physical order starts at the single locomotive, irrespective of construction order.
struct FSkyRailConsist
{
    AFGLocomotive* Lead = nullptr;
    TArray<AFGRailroadVehicle*> Vehicles;
    TArray<float> CenterOffsetsCm; // positive distance BACK from Lead; element zero = 0
    float LengthCm = 0.f;          // coupler to coupler
    float SpeedCmS = 0.f;          // positive if traveling nose first
    bool bSelfDriving = false;
    int32 CurrentStop = INDEX_NONE;
};

// Call only on the authority game thread, between railroad simulation ticks.
// Neither a copy of the inventory nor a replacement rolling stock actor is created.
struct FSkyRailTransfer
{
    static bool Inspect(AFGTrain* Train, FSkyRailConsist& Out, FString& Error);

    // Geometric and occupancy test; does not cancel docking, brake or alter the train.
    static bool CanPlace(AFGTrain* Train, const FRailroadTrackPosition& Lead, FString& Error);

    // End a docking sequence through vanilla's asynchronous interface.
    // Recheck until true. Caller is responsible for recording the desired absolute
    // next stop before calling, because vanilla may advance it during undocking.
    static bool Prepare(AFGTrain* Train, FString& Error);

    // Lead is the locomotive CENTRE with Forward pointing out of the receiver.
    // NextStop is an absolute index, never a delta. INDEX_NONE leaves it unchanged.
    // Supply false + INDEX_NONE to transfer into a reserved isolated berth.
    // If false is returned no vehicle has been relocated; retry after fixing Error.
    static bool Move(AFGTrain* Train, const FRailroadTrackPosition& Lead,
                     bool bResumeAuto, int32 NextStop, FString& Error);
};
