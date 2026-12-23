#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraModifier.h"
#include "SkyRailRide.generated.h"

class AActor;
class AFGTrain;
class AFGRailroadVehicle;
struct FSkyRailRideState;

// Ordered with the locomotive first. Replicate these four display values along
// with the flight even when its parked train is outside a client's relevancy.
enum class ESkyRailCarView : uint8 { Locomotive, Empty, Solid, Liquid };

// Render-only local modifier. The actual driver stays in the actual locomotive.
UCLASS(Transient)
class USkyRailRideCamera final : public UCameraModifier
{
    GENERATED_BODY()

public:
    void Start(AFGRailroadVehicle* Seat);
    void Follow(const FTransform& NewPose, float DeltaSeconds, float Strength, float LaunchAlpha);
    void Finish();
    virtual bool ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV) override;

private:
    TWeakObjectPtr<AFGRailroadVehicle> Cab;
    FTransform ViewInCab = FTransform::Identity;
    FTransform TunnelView = FTransform::Identity;
    FTransform Pose = FTransform::Identity;
    FVector LaunchLocation = FVector::ZeroVector;
    float Elapsed = 0.f;
    float Pulse = 0.f;
    float TunnelBlend = 0.f;
    float ReturnAge = 0.f;
    bool bLaunched = false;
    bool bCleared = false;
    bool bReady = false;
    bool bShake = true;
    bool bDynamicFOV = true;
};

// One per active flight, local to each peer. Safe to move in a TArray.
// No vehicle is spawned, possessed or destroyed by this presentation layer.
struct FSkyRailRide
{
    FSkyRailRide();
    ~FSkyRailRide();
    FSkyRailRide(FSkyRailRide&&) noexcept;
    FSkyRailRide& operator=(FSkyRailRide&&) noexcept;
    FSkyRailRide(const FSkyRailRide&) = delete;
    FSkyRailRide& operator=(const FSkyRailRide&) = delete;

    static ESkyRailCarView Describe(AFGRailroadVehicle* Vehicle);

    // Begin and first Update should occur in the same frame. Prefer Begin just
    // before placing the actual train in its berth, so view offsets are known.
    void Begin(AActor* Anchor, AFGTrain* Train,
               const TArray<AFGRailroadVehicle*>& Vehicles,
               const TArray<ESkyRailCarView>& Types);
    // Can be called repeatedly as remote actors become relevant. Null vehicles
    // are allowed; their positions in the array must still match the car order.
    void Bind(AFGTrain* Train, const TArray<AFGRailroadVehicle*>& Vehicles);
    // Poses are rail-centre frames in cm, X forward towards locomotive nose, Z up.
    // Intensity is an optional 0..1 transient launch/arrival camera effect.
    // LaunchAlpha follows the preparation alpha and stays at one in flight.
    void Update(const TArray<FTransform>& Poses, float DeltaSeconds, float Intensity = 0.f,
                float LaunchAlpha = 0.f);
    void End();
    bool IsActive() const { return State.IsValid(); }

private:
    TUniquePtr<FSkyRailRideState> State;
};
