#pragma once

#include "CoreMinimal.h"
#include "Buildables/FGBuildableFactory.h"
#include "Buildables/FGBuildableRailroadStation.h"
#include "Hologram/FGFactoryHologram.h"
#include "SkyRailTerminal.generated.h"

class AFGBuildableRailroadTrack;
class AFGRailroadVehicle;
class AFGTrainStationIdentifier;
class ASkyRailTerminal;
class UFGPowerConnectionComponent;
class UStaticMeshComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
namespace SkyRailPlan { struct Grip; }

UCLASS(NotBlueprintable)
class SKYRAIL_API ASkyRailHologram final : public AFGFactoryHologram
{
    GENERATED_BODY()
protected:
    virtual USceneComponent* SetupComponent(USceneComponent* Parent,UActorComponent* Original,
        const FName& Name,const FName& Socket) override;
};

// A genuine station end point so a standard timetable can find the launcher.
// Lives inside the launcher and never has an independent inventory or cost.
UCLASS(NotBlueprintable)
class SKYRAIL_API ASkyRailDock final : public AFGBuildableRailroadStation
{
    GENERATED_BODY()
public:
    ASkyRailDock();
    void Configure(AFGBuildableRailroadTrack* Road,ASkyRailTerminal* Parent);
    virtual bool IsUseable_Implementation() const override {return false;}
    virtual void BeginPlay() override;
    UPROPERTY(SaveGame) TObjectPtr<ASkyRailTerminal> Terminal;
    UPROPERTY() TObjectPtr<UFGPowerConnectionComponent> Traction;
};

USTRUCT()
struct FSkyRailLink
{
    GENERATED_BODY()
    UPROPERTY(SaveGame) TObjectPtr<AFGRailroadVehicle> Lead;
    UPROPERTY(SaveGame) TObjectPtr<ASkyRailTerminal> Target;
};

UCLASS(Abstract, NotBlueprintable)
class SKYRAIL_API ASkyRailTerminal : public AFGBuildableFactory
{
    GENERATED_BODY()
public:
    ASkyRailTerminal();
    void Configure(bool bLaunch);
    virtual void PreRegisterAllComponents() override;
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Out) const override;
    virtual bool CanProduce_Implementation() const override {return true;}
    virtual bool CanDismantle_Implementation() const override;
    virtual void Dismantle_Implementation() override;
    virtual bool IsUseable_Implementation() const override {return true;}
    virtual void UpdateUseState_Implementation(AFGCharacterPlayer* Player, const FVector& Point, UPrimitiveComponent* Hit, FUseState& State) override;
    virtual FText GetLookAtDecription_Implementation(AFGCharacterPlayer* Player,const FUseState& State) const override;
    virtual void OnUse_Implementation(AFGCharacterPlayer* Player,const FUseState& State) override;

    void PrepareModels();
    FVector GuideSockets[10]{};
    void Animate(double Yaw,double Pitch,double Extension,double Pulse,double Lift=0.,const SkyRailPlan::Grip* Grip=nullptr);
    void OpenConsole(AFGCharacterPlayer* Player);
    bool IsLauncher() const {return bLauncher;}
    bool Ready() const;
    bool Running() const;
    int32 Graph() const;
    float MW() const {return bLauncher?120.f:60.f;}
    FVector RailCentre() const {return GetActorTransform().TransformPosition(FVector(0,0,600));}
    AFGTrainStationIdentifier* Identifier() const;
    void SetStationLabel(const FString& Name);
    FString Title() const;
    ASkyRailTerminal* OverrideFor(AFGRailroadVehicle* Lead) const;
    void SetOverride(AFGRailroadVehicle* Lead,ASkyRailTerminal* Target);
    void EnsureTrack();
    void RefreshPower();
    void SetMessage(const FString& New);
    UFUNCTION() void MaskRails();
    UPROPERTY(SaveGame,ReplicatedUsing=MaskRails) TObjectPtr<AFGBuildableRailroadTrack> Road;
    UPROPERTY(SaveGame,ReplicatedUsing=MaskRails) TArray<TObjectPtr<AFGBuildableRailroadTrack>> Bays;
    UPROPERTY(SaveGame,Replicated) TObjectPtr<ASkyRailDock> Stop;
    UPROPERTY(SaveGame,Replicated) TObjectPtr<AFGTrainStationIdentifier> Marker;
    UPROPERTY(SaveGame,Replicated) FString StationName;
    UPROPERTY(SaveGame,Replicated) bool bPaused=false;
    UPROPERTY(SaveGame,Replicated) TObjectPtr<ASkyRailTerminal> DefaultReceiver;
    UPROPERTY(SaveGame,Replicated) TArray<FSkyRailLink> Links;
    UPROPERTY(Replicated) FString Message;
    UPROPERTY(Replicated) TObjectPtr<AFGRailroadVehicle> OnDeck;
    UPROPERTY(Replicated) bool bInUse=false;
    UPROPERTY(Replicated) bool bClearExit=false;
    UPROPERTY(Replicated) int32 GraphHint=INDEX_NONE;
    UPROPERTY(SaveGame) TObjectPtr<AFGRailroadVehicle> HeldAuto;
    bool bManualLaunch=false;
    double NextSurvey=0.;
    double PreviewUntil=-1.;
    double FeedbackUntil=-1.;
    FString ActionResult;
private:
    UPROPERTY() bool bLauncher=false;
    UPROPERTY() TObjectPtr<UFGPowerConnectionComponent> Socket;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Housing;
    UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Parts;
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Assemblies;
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> Hardware;
    void GroupParts();
    UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> Energy;
    int8 bHasPose=0;
    double LastYaw=0., LastPitch=0., LastExtension=0., LastPulse=0., LastLift=0.;
    AFGBuildableRailroadTrack* AddRoad(FVector Local,double Length);
    void AttachStop();
    void SetPart(int32 Index,const FVector& P,const FRotator& Rot=FRotator::ZeroRotator);
};
UCLASS()
class SKYRAIL_API ASkyRailLauncher final : public ASkyRailTerminal
{
    GENERATED_BODY()
public:
    ASkyRailLauncher();
};
UCLASS()
class SKYRAIL_API ASkyRailReceiver final : public ASkyRailTerminal
{
    GENERATED_BODY()
public:
    ASkyRailReceiver();
};
