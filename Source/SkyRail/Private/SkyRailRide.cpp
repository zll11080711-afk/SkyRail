#include "SkyRailRide.h"
#include "SkyRailPlan.h"

#include "Blueprint/UserWidget.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/LightComponentBase.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "FGFreightWagon.h"
#include "FGHUD.h"
#include "FGLocomotive.h"
#include "FGLocomotiveMovementComponent.h"
#include "FGRailroadVehicle.h"
#include "FGTrain.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ConfigCacheIni.h"
#include "WorldPartition/WorldPartitionStreamingSource.h"
#include "WorldPartition/WorldPartitionSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogSkyRailRide, Log, All);

namespace SkyRailRide
{
    // Paths are resolved in the player's installed game. No blueprint vehicle,
    // inventory, train registration, physics body or second driver is created.
    constexpr const TCHAR* EngineMesh = TEXT("/Game/FactoryGame/Buildable/Vehicle/Train/Locomotive/Mesh/SK_Locomotive.SK_Locomotive");
    constexpr const TCHAR* WagonMesh = TEXT("/Game/FactoryGame/Buildable/Vehicle/Train/Wagon/Mesh/SK_Freight_Wagon.SK_Freight_Wagon");
    constexpr const TCHAR* TankMesh = TEXT("/Game/FactoryGame/Buildable/Vehicle/Train/Wagon/Mesh/SM_Freight_Fuel.SM_Freight_Fuel");
    constexpr const TCHAR* BoxMesh = TEXT("/Game/FactoryGame/Buildable/Vehicle/Train/Wagon/Mesh/SM_Freight_Cargo.SM_Freight_Cargo");

    void SetCosmetic(UPrimitiveComponent* Part)
    {
        Part->SetMobility(EComponentMobility::Movable);
        Part->SetGenerateOverlapEvents(false);
        Part->SetCanEverAffectNavigation(false);
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetCollisionResponseToAllChannels(ECR_Ignore);
    }

    void MatchPaint(UMeshComponent* Visual, const UMeshComponent* Original)
    {
        if (!IsValid(Visual) || !IsValid(Original)) return;
        const auto& Data = Original->GetCustomPrimitiveData().Data;
        if (Data.Num()) Visual->SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Data));
        for (int32 I = 0, N = FMath::Min(Visual->GetNumMaterials(), Original->GetNumMaterials()); I < N; ++I)
        {
            if (UMaterialInterface* M = Original->GetMaterial(I); M && Visual->GetMaterial(I) != M)
                Visual->SetMaterial(I, M);
        }
    }

    // Hide only the local rendering components. Actor::bHidden would replicate
    // to peers and could arrive in a different order than a finished flight.
    struct FCar
    {
        TWeakObjectPtr<AFGRailroadVehicle> Vehicle;
        TWeakObjectPtr<USkeletalMeshComponent> Body;
        TWeakObjectPtr<UStaticMeshComponent> Cargo;
        TArray<TWeakObjectPtr<USceneComponent>> Hidden;
        bool bReverse = false;

        bool Create(AActor* Proxy, ESkyRailCarView Type)
        {
            USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr,
                Type == ESkyRailCarView::Locomotive ? EngineMesh : WagonMesh);
            if (!Mesh) return false;
            USkeletalMeshComponent* Shell = NewObject<USkeletalMeshComponent>(Proxy, NAME_None, RF_Transient);
            SetCosmetic(Shell);
            Shell->SetSkeletalMeshAsset(Mesh);
            Shell->bPauseAnims = true;
            if (!Proxy->GetRootComponent()) Proxy->SetRootComponent(Shell);
            Shell->RegisterComponent();
            Shell->SetComponentTickEnabled(false);
            Body = Shell;

            if (Type == ESkyRailCarView::Liquid || Type == ESkyRailCarView::Solid)
            {
                UStaticMesh* Load = LoadObject<UStaticMesh>(nullptr,
                    Type == ESkyRailCarView::Liquid ? TankMesh : BoxMesh);
                if (!Load) return false;
                UStaticMeshComponent* Bin = NewObject<UStaticMeshComponent>(Proxy, NAME_None, RF_Transient);
                SetCosmetic(Bin);
                Bin->SetStaticMesh(Load);
                Bin->SetupAttachment(Shell);
                Bin->RegisterComponent();
                Cargo = Bin;
            }
            return true;
        }

        void Unbind()
        {
            for (auto Part : Hidden)
            {
                if (USceneComponent* C = Part.Get()) C->SetHiddenInGame(false);
            }
            Hidden.Reset();
            Vehicle.Reset();
        }

        void Bind(AFGRailroadVehicle* Real, bool bRender)
        {
            if (Vehicle.Get() == Real) return;
            Unbind();
            if (!IsValid(Real)) return;
            Vehicle = Real;
            if (!bRender || !Body.IsValid()) return;
            MatchPaint(Body.Get(), Real->GetMesh());
            TInlineComponentArray<USceneComponent*> Components(Real);
            for (USceneComponent* C : Components)
            {
                if (!IsValid(C)) continue;
                if (UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(C);
                    Static && Cargo.IsValid() && Static->GetStaticMesh() == Cargo->GetStaticMesh())
                    MatchPaint(Cargo.Get(), Static);
                if (!C->bHiddenInGame && (C->IsA<UPrimitiveComponent>() || C->IsA<ULightComponentBase>()))
                {
                    Hidden.Add(C);
                    C->SetHiddenInGame(true);
                }
            }
        }

        void Place(const FTransform& At)
        {
            if (!Body.IsValid()) return;
            FTransform Actual = At;
            if (bReverse)
                Actual.SetRotation(At.GetRotation() * FQuat(FVector::UpVector, UE_DOUBLE_PI));
            Body->SetWorldTransform(Actual, false, nullptr, ETeleportType::TeleportPhysics);
        }
    };
}

void USkyRailRideCamera::Start(AFGRailroadVehicle* Seat)
{
    Cab = Seat;
    Pose = Seat->GetActorTransform();
    const FMinimalViewInfo& POV = CameraOwner->GetCameraCacheView();
    ViewInCab = FTransform(POV.Rotation, POV.Location).GetRelativeTransform(Pose);
    // On join-in-progress the first cached camera can still be at the spawn
    // point. Fall back to the native locomotive's spring-arm starting position.
    if (ViewInCab.ContainsNaN() || ViewInCab.GetLocation().SizeSquared() > FMath::Square(4000.0))
        ViewInCab = FTransform(FRotator(-19.58, 0., 0.), FVector(-1453.77, 0., 1266.97));

    // The stock 12.67 m high chase camera would be above the closed pairs.
    // Leave room for the roof of the following wagon as well as the upper
    // pole shoes. The view is in position before the banks start moving.
    TunnelView = ViewInCab;
    const FVector Old = ViewInCab.GetLocation();
    const FVector Radial(0., Old.Y, Old.Z-SkyRailPlan::RingZ);
    const double Radius = Radial.Size();
    constexpr double SafeRadius=562.;
    if (Radius > SafeRadius || Old.X < -1200. || FMath::Abs(Old.Y)>420.)
    {
        FVector Shifted = Radius > SafeRadius ? Old + Radial*(SafeRadius/Radius-1.) : Old;
        // The cab starts curving 10 m beyond the last ring. A very long arm
        // would sweep back through that ring even with a safe radial offset.
        Shifted.X = FMath::Max(Shifted.X,-1200.);
        if (FMath::Abs(Shifted.Y)<395. && Shifted.Z<815.)
        {
            Shifted.Y=FMath::Clamp(Shifted.Y,-110.,110.);
            Shifted.Z=SkyRailPlan::RingZ+FMath::Sqrt(SafeRadius*SafeRadius-Shifted.Y*Shifted.Y);
        }
        else Shifted.Z=FMath::Max(Shifted.Z,210.);
        const FVector Forward = ViewInCab.GetRotation().GetForwardVector();
        const double RangeToCab = FMath::Clamp(
            FVector::DotProduct(FVector(0.,0.,710.)-Old,Forward), 750., 4000.);
        const FVector Look = (Old + Forward*RangeToCab - Shifted).GetSafeNormal();
        TunnelView.SetLocation(Shifted);
        if (!Look.IsNearlyZero())
            TunnelView.SetRotation(FQuat::FindBetweenNormals(Forward,Look)*ViewInCab.GetRotation());
    }
    bLaunched = bCleared = false;
    TunnelBlend = ReturnAge = 0.f;
    bool bReduceShake = false, bReduceFOV = false;
    if (GConfig)
    {
        GConfig->GetBool(TEXT("SkyRail"), TEXT("ReduceShake"), bReduceShake, GGameUserSettingsIni);
        GConfig->GetBool(TEXT("SkyRail"), TEXT("ReduceFOV"), bReduceFOV, GGameUserSettingsIni);
    }
    bShake = !bReduceShake;
    bDynamicFOV = !bReduceFOV;
    Elapsed = Pulse = 0.f;
    bReady = true;
}

void USkyRailRideCamera::Follow(const FTransform& NewPose, float DeltaSeconds, float Strength,
                               float LaunchAlpha)
{
    Pose = NewPose;
    Elapsed += DeltaSeconds;
    Pulse = FMath::FInterpTo(Pulse, FMath::Clamp(Strength, 0.f, 1.f), DeltaSeconds, 9.f);
    if (!bLaunched && LaunchAlpha >= .999f)
    {
        LaunchLocation = Pose.GetLocation();
        bLaunched = true;
    }
    if (!bLaunched)
        TunnelBlend = FMath::SmoothStep(.06f,float(SkyRailPlan::UnfoldAt)-.04f,LaunchAlpha);
    else
    {
        // Wait for the whole spring arm to pass the last ring. Distance from
        // launch is conservative for any pitch and for a short solo engine.
        const double Clearance = SkyRailPlan::RingLastX + ViewInCab.GetLocation().Size() + 350.;
        if (LaunchAlpha <= 0.f ||
            FVector::DistSquared(Pose.GetLocation(),LaunchLocation) > Clearance*Clearance)
            bCleared = true;
        if (bCleared) ReturnAge += DeltaSeconds;
        TunnelBlend = 1.f-FMath::SmoothStep(0.f,.78f,ReturnAge);
    }
}

void USkyRailRideCamera::Finish()
{
    bReady = false;
    // Two receivers can face different compass directions. Hand control back
    // with the same view relative to the actual cab instead of snapping north.
    if (!Cab.IsValid() || !CameraOwner || CameraOwner->GetViewTarget() != Cab.Get()) return;
    APlayerController* PC = CameraOwner->GetOwningPlayerController();
    if (!IsValid(PC) || PC->GetPawn() != Cab.Get()) return;
    PC->SetControlRotation((ViewInCab * Cab->GetActorTransform()).Rotator());
}

bool USkyRailRideCamera::ModifyCamera(float DeltaTime, FMinimalViewInfo& InOutPOV)
{
    if (!bReady || !Cab.IsValid() || !CameraOwner || CameraOwner->GetViewTarget() != Cab.Get()) return false;
    FTransform Offset;
    Offset.Blend(ViewInCab,TunnelView,TunnelBlend);
    FTransform View = Offset * Pose;
    if (bShake && Pulse > .001f)
    {
        const FVector Tremor(0., 2.0 * FMath::Sin(Elapsed * 57.f), 3.5 * FMath::Sin(Elapsed * 79.f));
        View.AddToTranslation(View.TransformVectorNoScale(Tremor * Pulse));
    }
    InOutPOV.Location = View.GetLocation();
    InOutPOV.Rotation = View.Rotator();
    if (bDynamicFOV) InOutPOV.FOV += 5.f * Pulse;
    return false;
}

// State is heap allocated so a moving TArray of flights never changes the
// address registered with World Partition.
struct FSkyRailRideState final : IWorldPartitionStreamingSourceProvider
{
    TWeakObjectPtr<AActor> Anchor;
    TWeakObjectPtr<AActor> Proxy;
    TWeakObjectPtr<AFGTrain> Train;
    TArray<SkyRailRide::FCar> Cars;
    TWeakObjectPtr<AFGLocomotive> Cab;
    TWeakObjectPtr<APlayerController> Driver;
    TWeakObjectPtr<APlayerCameraManager> Manager;
    TWeakObjectPtr<USkyRailRideCamera> Camera;
    TWeakObjectPtr<UUserWidget> Gauges;
    float OldOpacity = 1.f;
    TWeakObjectPtr<UWorldPartitionSubsystem> Partition;
    FWorldPartitionStreamingSource Source;
    bool bInputLocked = false;
    bool bBrake = false;
    float OldBrake = 0.f;
    bool bRender = false;

    ~FSkyRailRideState()
    {
        ReleaseSeat();
        for (SkyRailRide::FCar& Car : Cars) Car.Unbind();
        if (AActor* Visual = Proxy.Get()) Visual->Destroy();
    }

    virtual bool GetStreamingSource(FWorldPartitionStreamingSource& Out) const override
    {
        if (!Cab.IsValid() || !Driver.IsValid() || !Camera.IsValid()) return false;
        Out = Source;
        return true;
    }

    virtual const UObject* GetStreamingSourceOwner() const override
    {
        return Cab.Get();
    }

    // The real locomotive stays parked. Its native instruments would show a
    // brake warning and zero speed all the way through the arc. Only mask the
    // local pawn's instruments; leave other HUD widgets and HUD modes alone.
    void MaskGauges(UUserWidget* Next)
    {
        if (Next == Gauges.Get()) return;
        if (Gauges.IsValid() && Gauges->GetRenderOpacity() == 0.f)
            Gauges->SetRenderOpacity(OldOpacity);
        Gauges = Next;
        if (IsValid(Next))
        {
            OldOpacity = Next->GetRenderOpacity();
            Next->SetRenderOpacity(0.f);
        }
    }

    void ReleaseSeat()
    {
        MaskGauges(nullptr);
        if (Partition.IsValid()) Partition->UnregisterStreamingSourceProvider(this);
        Partition.Reset();
        if (Manager.IsValid() && Camera.IsValid())
        {
            Camera->Finish();
            Manager->RemoveCameraModifier(Camera.Get());
        }
        Camera.Reset();
        Manager.Reset();
        if (Cab.IsValid())
        {
            // APawn accepts null for a local input reset even if the previous
            // controller has disconnected or changed pawn while in flight.
            if (bInputLocked) Cab->EnableInput(nullptr);
            if (bBrake)
            {
                if (auto* Movement = Cab->GetLocomotiveMovementComponent())
                    Movement->SetAirBrakeInput(Train.IsValid() && Train->IsSelfDrivingEnabled() ? 0.f : OldBrake);
            }
        }
        bBrake = bInputLocked = false;
        Driver.Reset();
        Cab.Reset();
    }

    void SyncSeat()
    {
        AFGLocomotive* Engine = Cast<AFGLocomotive>(Cars[0].Vehicle.Get());
        APlayerController* Player = Engine ? Cast<APlayerController>(Engine->GetController()) : nullptr;
        if (!bRender || !IsValid(Player) || !Player->IsLocalController() || Player->GetPawn() != Engine)
            Player = nullptr;
        if (Cab.Get() != Engine || Driver.Get() != Player || (!Engine && bBrake) ||
            (!Player && (bInputLocked || Manager.IsValid() || Partition.IsValid())))
        {
            ReleaseSeat();
            Cab = Engine;
            Driver = Player;
        }
        if (!Engine) return;
        // The actual train is stationary on a private level track. Neutralise
        // residual human throttle on both ends without touching auto dispatch.
        if ((Player || Engine->HasAuthority()) && Engine->HasActiveDriver() &&
            Train.IsValid() && !Train->IsSelfDrivingEnabled())
        {
            if (auto* Movement = Engine->GetLocomotiveMovementComponent())
            {
                if (!bBrake) OldBrake = Movement->GetAirBrake();
                bBrake = true;
                Movement->SetThrottleInput(0.f);
                Movement->SetAirBrakeInput(1.f);
            }
        }
        if (!Player || !IsValid(Player->PlayerCameraManager)) return;
        if (Camera.IsValid())
        {
            AFGHUD* HUD = Cast<AFGHUD>(Player->GetHUD());
            MaskGauges(IsValid(HUD) && Player->GetViewTarget() == Engine ? HUD->GetPawnHUD() : nullptr);
            return;
        }
        APlayerCameraManager* Cam = Player->PlayerCameraManager;
        auto* Added = Cast<USkyRailRideCamera>(Cam->AddNewCameraModifier(USkyRailRideCamera::StaticClass()));
        if (!Added) return;
        Manager = Cam;
        Camera = Added;
        Added->Start(Engine);
        if (Engine->InputEnabled())
        {
            bInputLocked = true;
            Engine->DisableInput(Player);
        }
        // The ordinary player source can still be tied to the parked pawn.
        // Add a local, asynchronous source that actually follows the view.
        Source = FWorldPartitionStreamingSource(
            FName(*FString::Printf(TEXT("SkyRailCab_%u"), Engine->GetUniqueID())),
            Engine->GetActorLocation(), Engine->GetActorRotation(),
            EStreamingSourceTargetState::Activated, false, EStreamingSourcePriority::Default, false);
        Source.bUseVelocityContributionToCellsSorting = true;
        if (auto* WP = Engine->GetWorld()->GetSubsystem<UWorldPartitionSubsystem>())
        {
            Partition = WP;
            if (!WP->IsStreamingSourceProviderRegistered(this)) WP->RegisterStreamingSourceProvider(this);
        }
    }
};

FSkyRailRide::FSkyRailRide() = default;
FSkyRailRide::~FSkyRailRide() = default;
FSkyRailRide::FSkyRailRide(FSkyRailRide&&) noexcept = default;
FSkyRailRide& FSkyRailRide::operator=(FSkyRailRide&&) noexcept = default;

ESkyRailCarView FSkyRailRide::Describe(AFGRailroadVehicle* Vehicle)
{
    if (!IsValid(Vehicle)) return ESkyRailCarView::Empty;
    if (Vehicle->IsA<AFGLocomotive>()) return ESkyRailCarView::Locomotive;
    if (AFGFreightWagon* Wagon = Cast<AFGFreightWagon>(Vehicle))
    {
        switch (Wagon->GetFreightCargoType())
        {
            case EFreightCargoType::FCT_Liquid: return ESkyRailCarView::Liquid;
            case EFreightCargoType::FCT_Standard: return ESkyRailCarView::Solid;
            default: break;
        }
    }
    return ESkyRailCarView::Empty;
}

void FSkyRailRide::Begin(AActor* Anchor, AFGTrain* Train,
    const TArray<AFGRailroadVehicle*>& Vehicles, const TArray<ESkyRailCarView>& Types)
{
    End();
    if (!IsValid(Anchor) || !Anchor->GetWorld() || Types.IsEmpty() || Types.Num() > 5 ||
        Types[0] != ESkyRailCarView::Locomotive) return;
    UWorld* World = Anchor->GetWorld();
    State = MakeUnique<FSkyRailRideState>();
    State->Anchor = Anchor;
    State->Cars.SetNum(Types.Num());
    State->bRender = World->GetNetMode() != NM_DedicatedServer;
    if (State->bRender)
    {
        FActorSpawnParameters Params;
        Params.Owner = Anchor;
        Params.ObjectFlags |= RF_Transient;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        AActor* Visual = World->SpawnActor<AActor>(AActor::StaticClass(), Anchor->GetActorTransform(), Params);
        if (!IsValid(Visual)) { End(); return; }
        State->Proxy = Visual;
        Visual->SetActorEnableCollision(false);
        Visual->SetActorHiddenInGame(true);
        for (int32 I = 0; I < Types.Num(); ++I)
        {
            if (!State->Cars[I].Create(Visual, Types[I]))
            {
                UE_LOG(LogSkyRailRide, Warning, TEXT("Could not resolve visual for car %d"), I);
                End();
                return;
            }
        }
    }
    Bind(Train, Vehicles);
}

void FSkyRailRide::Bind(AFGTrain* Train, const TArray<AFGRailroadVehicle*>& Vehicles)
{
    if (!State) return;
    State->Train = Train;
    const bool bKnowAxis = Vehicles.Num() && IsValid(Vehicles[0]);
    for (int32 I = 0; I < State->Cars.Num(); ++I)
    {
        auto* V = Vehicles.IsValidIndex(I) ? Vehicles[I] : nullptr;
        if (!IsValid(V) || (IsValid(Train) && V->GetTrain() != Train)) V = nullptr;
        auto& Car = State->Cars[I];
        Car.Bind(V, State->bRender);
        if (V && bKnowAxis) Car.bReverse = V->IsOrientationReversed() != Vehicles[0]->IsOrientationReversed();
    }
    State->SyncSeat();
}

void FSkyRailRide::Update(const TArray<FTransform>& Poses, float DeltaSeconds, float Intensity,
                         float LaunchAlpha)
{
    if (!State) return;
    if (!State->Anchor.IsValid() || (State->bRender && !State->Proxy.IsValid())) { End(); return; }
    if (Poses.Num() != State->Cars.Num()) return;
    for (const FTransform& At : Poses) if (At.ContainsNaN()) return;
    State->SyncSeat();
    if (!State->bRender) return;
    for (int32 I = 0; I < Poses.Num(); ++I) State->Cars[I].Place(Poses[I]);
    if (State->Proxy->IsHidden()) State->Proxy->SetActorHiddenInGame(false);
    if (State->Camera.IsValid())
    {
        State->Camera->Follow(Poses[0], FMath::Max(0.f, DeltaSeconds), Intensity, LaunchAlpha);
        State->Source.Location = Poses[0].GetLocation();
        State->Source.Rotation = Poses[0].Rotator();
    }
}

void FSkyRailRide::End()
{
    State.Reset();
}
