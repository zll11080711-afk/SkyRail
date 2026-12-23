#include "SkyRailContent.h"
#include "SkyRailNetwork.h"
#include "SkyRailRouting.h"
#include "SkyRailCommon.h"
#include "SkyRailTerminal.h"
#include "FGRecipeManager.h"
#include "FGSchematicManager.h"
#include "FGCharacterPlayer.h"
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UnrealType.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Kismet/GameplayStatics.h"

void USkyRailDescription::Configure(UClass* Building,UClass* Model)
{
    mBuildableClass=Building;
    auto* B=Building->GetDefaultObject<ASkyRailTerminal>();
    mDisplayName=B->mDisplayName;
    mDescription=B->mDescription;
    mCategory=UFGItemDescriptor::GetCategory(Model);
    mSubCategories.Reset();
    UFGItemDescriptor::GetSubCategories(Model,mSubCategories);
    auto* Icon=SR::Asset<UTexture2D>(B->IsLauncher()?TEXT("T_SR_Launch"):TEXT("T_SR_Catch"));
    auto* Small=Icon?Icon:UFGItemDescriptor::GetSmallIcon(Model);
    auto* Big=Icon?Icon:UFGItemDescriptor::GetBigIcon(Model);
    UFGItemDescriptor::SetSmallIcon(GetClass(),Small);
    UFGItemDescriptor::SetBigIcon(GetClass(),Big);
    B->PrepareModels();

    // Keep the previous set alive across travel until every replacement is held.
    // Only retain shared assets, never the world, a placed actor or a preview.
    TSet<TStrongObjectPtr<UObject>> Assets;
    auto Keep=[&Assets](UObject* Asset){if(Asset)Assets.Emplace(Asset);};
    Keep(Small);
    Keep(Big);
    TArray<UObject*> Components;
    B->GetDefaultSubobjects(Components);
    for(auto* Component:Components){
        if(auto* Part=Cast<UStaticMeshComponent>(Component))Keep(Part->GetStaticMesh());
    }
    auto* Dock=GetMutableDefault<ASkyRailDock>();
    Keep(Dock->GetDefaultCompassMaterial());
    Keep(Dock->GetDefaultRepresentationTexture());
    TemplateAssets=MoveTemp(Assets);
}
void USkyRailRecipe::Configure(UClass* Result,UClass* Template,int32 Factor)
{
    mDisplayNameOverride=true;
    mDisplayName=Result->GetDefaultObject<UFGItemDescriptor>()->mDisplayName;
    mProduct={FItemAmount(Result,1)};
    mIngredients=Template->GetDefaultObject<UFGRecipe>()->GetIngredients();
    for(auto& Part:mIngredients)Part.Amount*=Factor;
    mProducedIn.Reset();
    for(auto& C:UFGRecipe::GetProducedIn(Template))if(C)mProducedIn.Add(TSoftClassPtr<UObject>(C.Get()));
    mManufactoringDuration=1.f;
}
USkyRailUnlock::USkyRailUnlock(){mRecipes={USkyRailLaunchRecipe::StaticClass(),USkyRailCatchRecipe::StaticClass()};}
USkyRailSchematic::USkyRailSchematic()
{
    mType=ESchematicType::EST_Custom;
    mTechTier=6;
    mDisplayName=SR::Label(TEXT("火车电磁弹射系统"),TEXT("Electromagnetic Train Launcher"));
    mTimeToComplete=0.f;
    mUnlocks.Add(CreateDefaultSubobject<USkyRailUnlock>(TEXT("SkyRailStations")));
}
USkyRailWorldModule::USkyRailWorldModule()
{
    bRootModule=true;
    mSchematics.Add(USkyRailSchematic::StaticClass());
    ModSubsystems.Add(ASkyRailNetwork::StaticClass());
}
void USkyRailWorldModule::DispatchLifecycleEvent(ELifecyclePhase Phase)
{
    UClass* Station=SR::Vanilla<UFGRecipe>(TEXT("Buildable/Factory/Train/Station/Recipe_TrainStation"));
    if(Phase==ELifecyclePhase::CONSTRUCTION){
        SkyRailRouting::Install();
        UClass* Model=SR::Vanilla<UFGItemDescriptor>(TEXT("Buildable/Factory/Train/Station/Desc_TrainStation"));
        if(Station&&Model){
            // A native train stop needs the same map/compass defaults that
            // ordinary blueprinted stations give to their identifier.
            if(auto* Base=SR::Vanilla<AFGBuildableRailroadStation>(TEXT("Buildable/Factory/Train/Station/Build_TrainStation"))){
                auto* Std=Base->GetDefaultObject<AFGBuildableRailroadStation>();
                auto* Dock=GetMutableDefault<ASkyRailDock>();
                if(auto* P=FindFProperty<FObjectPropertyBase>(Dock->GetClass(),TEXT("mCompassMaterial")))
                    P->SetObjectPropertyValue_InContainer(Dock,Std->GetDefaultCompassMaterial());
                if(auto* P=FindFProperty<FObjectPropertyBase>(Dock->GetClass(),TEXT("mActorRepresentationTexture")))
                    P->SetObjectPropertyValue_InContainer(Dock,Std->GetDefaultRepresentationTexture());
            }
            GetMutableDefault<USkyRailLaunchDesc>()->Configure(ASkyRailLauncher::StaticClass(),Model);
            GetMutableDefault<USkyRailCatchDesc>()->Configure(ASkyRailReceiver::StaticClass(),Model);
            GetMutableDefault<USkyRailLaunchRecipe>()->Configure(USkyRailLaunchDesc::StaticClass(),Station,3);
            GetMutableDefault<USkyRailCatchRecipe>()->Configure(USkyRailCatchDesc::StaticClass(),Station,2);
            UE_LOG(LogSkyRail,Log,TEXT("Registered launch and gravity terminals. Recipe parts: %d"),GetDefault<USkyRailLaunchRecipe>()->GetIngredients().Num());
        }else UE_LOG(LogSkyRail,Error,TEXT("Unable to resolve the rail station template."));
    }
    Super::DispatchLifecycleEvent(Phase);
    UWorld* W=GetWorld();
    if(Phase!=ELifecyclePhase::INITIALIZATION||!Station||!W||W->GetNetMode()==NM_Client)return;
    TSharedRef<FTimerHandle> Check=MakeShared<FTimerHandle>();
    W->GetTimerManager().SetTimer(*Check,FTimerDelegate::CreateWeakLambda(this,[W,Station,Check](){
        if(!W->HasBegunPlay())return;
        auto* R=AFGRecipeManager::Get(W);
        auto* S=AFGSchematicManager::Get(W);
        if(!R||!S||!R->IsRecipeAvailable(Station))return;
        if(!S->IsSchematicPurchased(USkyRailSchematic::StaticClass())){
            if(auto* P=Cast<AFGCharacterPlayer>(UGameplayStatics::GetPlayerCharacter(W,0)))
                S->GiveAccessToSchematic(USkyRailSchematic::StaticClass(),P);
        }
        if(!R->IsRecipeAvailable(USkyRailLaunchRecipe::StaticClass())||!R->IsRecipeAvailable(USkyRailCatchRecipe::StaticClass()))
            R->AddAvailableRecipes(GetDefault<USkyRailUnlock>()->GetRecipesToUnlock());
        W->GetTimerManager().ClearTimer(*Check);
        UE_LOG(LogSkyRail,Log,TEXT("Railways unlocked, both SkyRail recipes available"));
    }),4.f,true,1.f);
}
