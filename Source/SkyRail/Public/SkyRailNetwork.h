#pragma once

#include "CoreMinimal.h"
#include "Subsystem/ModSubsystem.h"
#include "FGSaveInterface.h"
#include "SkyRailNetwork.generated.h"

class ASkyRailTerminal;
class AFGTrain;
class AFGTrainStationIdentifier;
class AFGRailroadVehicle;
struct FSkyRailRuntime;
namespace SkyRailPlan {struct Flight;}

// All phases use one persistent ticket. Its car references point to the actual
// freight wagons. Never serialize, duplicate or transfer individual stacks.
USTRUCT()
struct SKYRAIL_API FSkyRailTrip
{
    GENERATED_BODY()
    UPROPERTY(SaveGame) int32 Number=0;
    // Cosmetic only. A train keeps its pattern across replication and saves.
    UPROPERTY(SaveGame) int32 FieldSeed=0;
    UPROPERTY(SaveGame) TObjectPtr<ASkyRailTerminal> From;
    UPROPERTY(SaveGame) TObjectPtr<ASkyRailTerminal> To;
    UPROPERTY(SaveGame) TObjectPtr<AFGTrain> Train;
    UPROPERTY(SaveGame) TArray<TObjectPtr<AFGRailroadVehicle>> Vehicles;
    UPROPERTY(SaveGame) TArray<uint8> Models;
    UPROPERTY(SaveGame) TArray<float> Gaps;
    UPROPERTY(SaveGame) FString Name;
    UPROPERTY(SaveGame) bool bAutomatic=false;
    UPROPERTY(SaveGame) TObjectPtr<AFGTrainStationIdentifier> Next;
    UPROPERTY(SaveGame) int32 NextIndex=INDEX_NONE;
    UPROPERTY(SaveGame) FVector Origin=FVector::ZeroVector;
    UPROPERTY(SaveGame) FVector Destination=FVector::ZeroVector;
    UPROPERTY(SaveGame) double OriginYaw=0;
    UPROPERTY(SaveGame) double DestinationYaw=0;
    UPROPERTY(SaveGame) double Length=0;
    UPROPERTY(SaveGame) double Nose=800;
    UPROPERTY(SaveGame) double Pitch=0;
    UPROPERTY(SaveGame) int32 SlotMask=0;
    UPROPERTY(SaveGame) int32 Berth=-1;
    UPROPERTY(SaveGame) uint8 Phase=0;
    UPROPERTY(SaveGame) double Queued=0;
    UPROPERTY(SaveGame) double Granted=0;
    UPROPERTY(SaveGame) double Started=0;
    UPROPERTY(SaveGame) double Arrives=0;
    UPROPERTY(SaveGame) double Release=0;
    UPROPERTY(SaveGame) double FoldUntil=-1.;
    UPROPERTY(SaveGame) bool bAborted=false;
    UPROPERTY(SaveGame) int32 DirectMask=0;
    UPROPERTY(SaveGame) bool bDirect=false;
};

UCLASS(NotBlueprintable)
class SKYRAIL_API ASkyRailNetwork final : public AModSubsystem, public IFGSaveInterface
{
    GENERATED_BODY()
public:
    ASkyRailNetwork();
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Props) const override;
    virtual bool ShouldSave_Implementation()const override{return Trips.Num()>0;}
    virtual bool NeedTransform_Implementation() override{return false;}
    virtual void PreSaveGame_Implementation(int32 SaveVersion,int32 GameVersion) override;
    virtual void PostLoadGame_Implementation(int32 SaveVersion,int32 GameVersion) override;
    virtual void GatherDependencies_Implementation(TArray<UObject*>& Out) override {}
    void Step(UWorld* World,ELevelTick Type,float Delta);
    UPROPERTY(SaveGame,Replicated) TArray<FSkyRailTrip> Trips;
    static ASkyRailNetwork* Get(UWorld* World);
    static bool Survey(ASkyRailTerminal* L,ASkyRailTerminal* R,AFGTrain* Train,SkyRailPlan::Flight& Plan,FString& Reason);
    double Clock() const;
private:
    UPROPERTY(SaveGame) double SavedAt=0;
    UPROPERTY(SaveGame) int32 NextTrip=1;
    FDelegateHandle AfterActors;
    TSharedPtr<FSkyRailRuntime> Runtime;
    bool bReload=false;
    void Scan(ASkyRailTerminal* L,double Now,float Delta);
    void Dispatch(double Now,float Delta);
    void Render(double Now,float Delta);
};
