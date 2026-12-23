#pragma once
#include "CoreMinimal.h"
#include "Module/GameWorldModule.h"
#include "Resources/FGBuildingDescriptor.h"
#include "FGRecipe.h"
#include "FGSchematic.h"
#include "Unlocks/FGUnlockRecipe.h"
#include "UObject/StrongObjectPtr.h"
#include "SkyRailContent.generated.h"

UCLASS(Abstract)
class SKYRAIL_API USkyRailDescription : public UFGBuildingDescriptor
{
    GENERATED_BODY()
public:
    void Configure(UClass* Building,UClass* Template);
private:
    // Native defaults outlive the world and GC skips their late-bound references.
    TSet<TStrongObjectPtr<UObject>> TemplateAssets;
};
UCLASS(Abstract)
class SKYRAIL_API USkyRailRecipe : public UFGRecipe
{
    GENERATED_BODY()
public:
    void Configure(UClass* Result,UClass* Template,int32 Factor);
};
UCLASS()
class SKYRAIL_API USkyRailLaunchDesc final : public USkyRailDescription
{
    GENERATED_BODY()
};
UCLASS()
class SKYRAIL_API USkyRailCatchDesc final : public USkyRailDescription
{
    GENERATED_BODY()
};
UCLASS()
class SKYRAIL_API USkyRailLaunchRecipe final : public USkyRailRecipe
{
    GENERATED_BODY()
};
UCLASS()
class SKYRAIL_API USkyRailCatchRecipe final : public USkyRailRecipe
{
    GENERATED_BODY()
};
UCLASS()
class SKYRAIL_API USkyRailUnlock final : public UFGUnlockRecipe
{
    GENERATED_BODY()
public:
    USkyRailUnlock();
};
UCLASS()
class SKYRAIL_API USkyRailSchematic final : public UFGSchematic
{
    GENERATED_BODY()
public:
    USkyRailSchematic();
};
UCLASS()
class SKYRAIL_API USkyRailWorldModule final : public UGameWorldModule
{
    GENERATED_BODY()
public:
    USkyRailWorldModule();
    virtual void DispatchLifecycleEvent(ELifecyclePhase Phase) override;
};
