#pragma once
#include "CoreMinimal.h"
#include "FGRemoteCallObject.h"
#include "Module/GameInstanceModule.h"
#include "SkyRailControl.generated.h"

class ASkyRailTerminal;
class AFGTrainStationIdentifier;
class AFGRailroadVehicle;

UCLASS()
class SKYRAIL_API USkyRailControl final : public UFGRemoteCallObject
{
    GENERATED_BODY()
public:
    UPROPERTY(Replicated) bool bReady=true;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Out)const override;
    UFUNCTION(Server,Reliable)
    void ServerAction(ASkyRailTerminal* Terminal,uint8 Action,AActor* Subject,AActor* Choice,const FString& Value);
    UFUNCTION(Server,Reliable)
    void ServerRoute(ASkyRailTerminal* Here,AFGRailroadVehicle* Lead,ASkyRailTerminal* There,
        AFGTrainStationIdentifier* Unload,ASkyRailTerminal* Back,ASkyRailTerminal* Home,AFGTrainStationIdentifier* Load);
    UFUNCTION(Client,Reliable)
    void ClientNote(ASkyRailTerminal* Terminal,const FString& Note);
};
UCLASS()
class SKYRAIL_API USkyRailInstance final : public UGameInstanceModule
{
    GENERATED_BODY()
public:
    USkyRailInstance();
};
