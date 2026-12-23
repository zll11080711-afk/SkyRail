#pragma once

#include "CoreMinimal.h"

class AActor;
class ASkyRailTerminal;
namespace SkyRailPlan { struct Job; struct Flight; struct Grip; }
struct FSkyRailEffectsState;

// One local effects instance per flight. No state is replicated by this class.
// Pass the same clock and rail-centre transforms as the vehicle presentation.
// An empty Poses list is valid and uses the planned vehicle positions instead.
struct FSkyRailEffects
{
    FSkyRailEffects();
    ~FSkyRailEffects();
    FSkyRailEffects(FSkyRailEffects&&) noexcept;
    FSkyRailEffects& operator=(FSkyRailEffects&&) noexcept;
    FSkyRailEffects(const FSkyRailEffects&) = delete;
    FSkyRailEffects& operator=(const FSkyRailEffects&) = delete;

    void Update(AActor* Anchor, const SkyRailPlan::Job& Job, const SkyRailPlan::Flight& Flight,
                double Now, const TArray<FTransform>& Poses);
    void End();

private:
    TUniquePtr<FSkyRailEffectsState> State;
};

// One soft field per receiver, even when multiple trains arrive.
struct FSkyRailFieldState;
struct FSkyRailField
{
    FSkyRailField();
    ~FSkyRailField();
    FSkyRailField(FSkyRailField&&) noexcept;
    FSkyRailField& operator=(FSkyRailField&&) noexcept;
    FSkyRailField(const FSkyRailField&) = delete;
    FSkyRailField& operator=(const FSkyRailField&) = delete;

    // World nose location each frame. Arrival is the initial shell crossing.
    void Follow(const FVector& Where, double Arrival, int32 Seed);
    void Update(ASkyRailTerminal* Anchor, const SkyRailPlan::Grip& Grip, double Now);
    void End();

private:
    TUniquePtr<FSkyRailFieldState> State;
    FVector Nose = FVector::ZeroVector;
    FVector PreviousNose = FVector::ZeroVector;
    FVector Incoming = FVector::ZeroVector;
    double EntryAt = -1.e20;
    int32 EntrySeed = 0;
    FLinearColor Variation = FLinearColor::Black;
};
