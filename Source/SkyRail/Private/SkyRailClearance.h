#pragma once

#include "CoreMinimal.h"
#include "SkyRailPlan.h"

class AActor;
class UWorld;

struct FSkyRailClearance
{
    // Call on the game thread when a route changes or is about to launch.
    static bool Build(UWorld* World, const SkyRailPlan::Route& Route, const TArray<AActor*>& Ignore,
                      SkyRailPlan::Flight& Flight, FString& Reason);

    // Local visualization only. Duration <= 0 clears the last preview in this world.
    static void Preview(UWorld* World, const SkyRailPlan::Flight& Flight, bool bClear, float Duration);
};

