#include "SkyRailTerminal.h"
#include "SkyRailCommon.h"
#include "SkyRailPanel.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "FGBuildableSubsystem.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRailroadVehicle.h"
#include "FGRailroadSubsystem.h"
#include "FGTrainPlatformConnection.h"
#include "FGTrainStationIdentifier.h"
#include "FGPowerConnectionComponent.h"
#include "FGPowerInfoComponent.h"
#include "FGUseableInterface.h"
#include "FGCharacterPlayer.h"
#include "FGRecipe.h"
#include "Hologram/FGFactoryHologram.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInstance.h"
#include "Net/UnrealNetwork.h"

DEFINE_LOG_CATEGORY(LogSkyRail);

namespace
{
template<class Prop,class T>
void Option(UObject* Obj,const TCHAR* Name,T Value)
{
    if(auto* P=FindFProperty<Prop>(Obj->GetClass(),Name))P->SetPropertyValue_InContainer(Obj,Value);
}
const TCHAR* MeshName(bool Launch,int32 Index)
{
    if(Launch){
        static const TCHAR* Fixed[]={TEXT("Base"),TEXT("Table"),TEXT("Beam"),TEXT("Rails")};
        static const TCHAR* Drive[]={TEXT("Barrel"),TEXT("Ram"),TEXT("Barrel"),TEXT("Ram"),
            TEXT("Extension"),TEXT("Lift1"),TEXT("Lift2"),TEXT("Lift3"),TEXT("Lift4")};
        if(Index<4)return Fixed[Index];
        return Index<16?TEXT("HalfRing"):Drive[Index-16];
    }
    static const TCHAR* Petal[]={TEXT("Shoulder"),TEXT("Forearm"),TEXT("Claw")};
    return !Index?TEXT("CatchBed"):Index==1?TEXT("Field"):Petal[(Index-2)%3];
}
}

USceneComponent* ASkyRailHologram::SetupComponent(USceneComponent* Parent,UActorComponent* Original,const FName& Name,const FName& Joint)
{
    if(auto* Mesh=Cast<UStaticMeshComponent>(Original);Mesh&&Name.ToString().StartsWith(TEXT("SR_"))){
        // Native CDO templates can have their mesh reference stripped when
        // collected as a lightweight buildable. Leave that template alone.
        auto* Model=SR::Asset<UStaticMesh>(TEXT("SM_")+Name.GetPlainNameString());
        if(!IsValid(Model))return nullptr;
        auto* Ghost=NewObject<UStaticMeshComponent>(this,Name,RF_Transient);
        Ghost->SetupAttachment(Parent?Parent:GetRootComponent(),Joint);
        Ghost->SetMobility(EComponentMobility::Movable);
        Ghost->SetGenerateOverlapEvents(false);
        Ghost->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Ghost->SetCastShadow(false);
        Ghost->SetStaticMesh(Model);
        Ghost->SetRelativeTransform(Mesh->GetRelativeTransform());
        if(mValidPlacementMaterial){
            for(int32 I=0;I<Ghost->GetNumMaterials();I++)Ghost->SetMaterial(I,mValidPlacementMaterial);
        }
        Ghost->SetRenderCustomDepth(true);
        Ghost->SetCustomDepthStencilValue(GetStencilForHologramMaterialState(GetHologramMaterialState()));
        Ghost->RegisterComponent();
        return Ghost;
    }
    if(auto* Mesh=Cast<UStaticMeshComponent>(Original);Mesh&&!Mesh->GetStaticMesh())return nullptr;
    return Super::SetupComponent(Parent,Original,Name,Joint);
}

ASkyRailDock::ASkyRailDock()
{
    mDisplayName=SR::Label(TEXT("电磁弹射 · 发射点"),TEXT("EM Launcher · Launch stop"));
    mClearanceData.Reset();
    Option<FFloatProperty>(this,TEXT("mPowerConsumption"),0.f);
    Traction=CreateDefaultSubobject<UFGPowerConnectionComponent>(TEXT("PowerConnection"));
    Traction->SetupAttachment(GetRootComponent());
    Traction->SetIsHidden(true);
    SetActorHiddenInGame(true);
}
void ASkyRailDock::Configure(AFGBuildableRailroadTrack* Track,ASkyRailTerminal* OwnerTerminal)
{
    Terminal=OwnerTerminal;
    SetParentBuildableActor(Terminal);
    mRailroadTrack=Track;
    if(mPlatformConnection0)mPlatformConnection0->SetRailroadConnectionReference(Track->GetConnection(0));
    if(mPlatformConnection1)mPlatformConnection1->SetRailroadConnectionReference(Track->GetConnection(1));
}
void ASkyRailDock::BeginPlay()
{
    // Native class constructors may run before defaults are configured.
    // The station identifier needs these properties during registration.
    if(!GetDefaultCompassMaterial()){
        auto* Icon=SR::Asset<UMaterialInterface>(TEXT("MI_CompassIcon_TrainStation"),TEXT("/Game/FactoryGame/Interface/UI/Minimap/IconMaterials/"));
        if(auto* P=FindFProperty<FObjectPropertyBase>(GetClass(),TEXT("mCompassMaterial")))
            P->SetObjectPropertyValue_InContainer(this,Icon);
    }
    if(!GetDefaultRepresentationTexture()){
        if(auto* P=FindFProperty<FObjectPropertyBase>(GetClass(),TEXT("mActorRepresentationTexture")))
            P->SetObjectPropertyValue_InContainer(this,SR::Asset<UTexture2D>(TEXT("T_SR_Launch")));
    }
    UE_LOG(LogSkyRail,Log,TEXT("Platform map material %s icon %s"),*GetNameSafe(GetDefaultCompassMaterial()),*GetNameSafe(GetDefaultRepresentationTexture()));
    if(GetPowerInfo())Traction->SetPowerInfo(GetPowerInfo());
    Super::BeginPlay();
    if(Terminal)SetParentBuildableActor(Terminal);
    SetActorEnableCollision(false);
}

ASkyRailTerminal::ASkyRailTerminal()
{
    if(!GetRootComponent())SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("DeckOrigin")));
    mHologramClass=ASkyRailHologram::StaticClass();
    mFactoryTickFunction.bCanEverTick=true;
    bAlwaysRelevant=true;
    MaxRenderDistance=-1.f;
    Socket=CreateDefaultSubobject<UFGPowerConnectionComponent>(TEXT("PowerConnection"));
    Socket->SetupAttachment(GetRootComponent());
    Option<FIntProperty>(Socket,TEXT("mMaxNumConnectionLinks"),1);
    Housing=CreateDefaultSubobject<UStaticMeshComponent>(TEXT("GridContact"));
    Housing->SetupAttachment(GetRootComponent());
    Housing->SetMobility(EComponentMobility::Static);
    Housing->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Option<FBoolProperty>(this,TEXT("mIsUseable"),true);
}
ASkyRailLauncher::ASkyRailLauncher(){Configure(true);}
ASkyRailReceiver::ASkyRailReceiver(){Configure(false);}

void ASkyRailTerminal::Configure(bool bLaunch)
{
    bLauncher=bLaunch;
    mDisplayName=bLaunch?SR::Label(TEXT("电磁列车弹射器"),TEXT("Electromagnetic Train Launcher")):
        SR::Label(TEXT("重力列车捕获站"),TEXT("Gravity Train Receiver"));
    mDescription=bLaunch?
        SR::Label(TEXT("入口接轨并通电。自动驾驶只需设置普通车站，手动发车请选择捕获站。单车头朝前，最多四节车厢。"),
                  TEXT("Connect the entrance and power. Schedule ordinary stops for automatic routing, or select a receiver for manual launch. One forward locomotive and up to four wagons.")):
        SR::Label(TEXT("接收空中列车。设有四个悬浮泊位。连接出口轨，列车按到达顺序放行。"),
                  TEXT("Four gravity berths hold arriving trains. Connect a rail at the exit. Trains depart in arrival order."));
    Option<FFloatProperty>(this,TEXT("mPowerConsumption"),MW());
    const FVector Contact=bLaunch?FVector(336,4790,117):FVector(387,5980,133);
    Housing->SetRelativeLocationAndRotation(Contact,FRotator(0,90,0));
    Socket->SetRelativeLocation(Contact+FVector(0,88,0));
    mClearanceData.Reset();
    auto Zone=[&](double X,double Y,double Low,double High,bool Main){
        const double Hz=(High-Low)*.5;
        FFGClearanceData& Box=mClearanceData.AddDefaulted_GetRef();
        Box.ClearanceBox=FBox(FVector(-X,-Y,-Hz),FVector(X,Y,Hz));
        Box.RelativeTransform=FTransform(FVector(0,0,Low+Hz));
        Box.ExcludeForSnapping=!Main;
    };
    if(bLaunch){
        Zone(4800,4800,0,350,true);
        Zone(4600,4660,350,1970,false);
        // Reserve the height of the two resting banks without blocking
        // the central aisle or making the footprint longer than the base.
        for(double Side : {-1.,1.}){
            Zone(3630,480,1970,2680,false);
            mClearanceData.Last().RelativeTransform.AddToTranslation(FVector(0,Side*1500,0));
        }
    }else{
        Zone(6000,6000,0,235,true);
        Zone(5950,5950,235,1000,false);
        Zone(6780,6780,1000,6600,false);
    }
    const int Count=bLaunch?25:32;
    for(int i=0;i<Count;++i){
        const auto Key=FName(*FString::Printf(TEXT("SR_%s_%d"),MeshName(bLaunch,i),i));
        auto* Part=CreateDefaultSubobject<UStaticMeshComponent>(Key);
        Part->SetupAttachment(GetRootComponent());
        Part->SetMobility(i?EComponentMobility::Movable:EComponentMobility::Static);
        Part->SetGenerateOverlapEvents(false);
        if(i==0||(bLaunch&&i<3))Part->SetCollisionProfileName(TEXT("BlockAll"));
        else Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        if(!bLaunch&&i==1){Part->SetCastShadow(false);Part->SetTranslucentSortPriority(-1);}
        Parts.Add(Part);
    }
    Animate(0,0,0,0,0);
}
void ASkyRailTerminal::PrepareModels()
{
    for(int i=0;i<Parts.Num();++i){
        if(!Parts[i]||Parts[i]->GetStaticMesh())continue;
        auto* Mesh=SR::Asset<UStaticMesh>(FString(TEXT("SM_SR_"))+MeshName(bLauncher,i));
        if(Mesh)Parts[i]->SetStaticMesh(Mesh);
    }
    if(Housing&&!Housing->GetStaticMesh())
        Housing->SetStaticMesh(SR::Asset<UStaticMesh>(TEXT("SM_PowerPoleWall_MK1"),TEXT("/Game/FactoryGame/Buildable/Factory/PowerPoleWall/Mesh/")));
}
void ASkyRailTerminal::PreRegisterAllComponents()
{
    if(!IsTemplate()&&!IsRunningCommandlet()&&Parts.Num())PrepareModels();
    Super::PreRegisterAllComponents();
}
void ASkyRailTerminal::GroupParts()
{
    // Keep the native templates for the build gun. Only placed machines
    // need an instance stream for the repeated, rigid moving links.
    if(!Assemblies.IsEmpty())return;
    const int Base=bLauncher?4:2, Stride=bLauncher?1:3, Copies=bLauncher?12:10;
    for(int Kind=0;Kind<Stride;++Kind)if(!Parts[Base+Kind]->GetStaticMesh())return;
    for(int Kind=0;Kind<Stride;++Kind){
        auto* Group=NewObject<UInstancedStaticMeshComponent>(this,NAME_None,RF_Transient);
        Group->SetupAttachment(GetRootComponent());
        Group->SetMobility(EComponentMobility::Movable);
        Group->SetStaticMesh(Parts[Base+Kind]->GetStaticMesh());
        Group->SetGenerateOverlapEvents(false);
        Group->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Group->SetCanEverAffectNavigation(false);
        if(bLauncher)Group->SetNumCustomDataFloats(1);
        Group->PreAllocateInstancesMemory(Copies);
        for(int K=0;K<Copies;++K){
            auto* Piece=Parts[Base+Kind+Stride*K].Get();
            Group->AddInstance(Piece->GetRelativeTransform());
            Piece->SetVisibility(false);
            Piece->SetHiddenInGame(true);
            Piece->SetCastShadow(false);
        }
        Assemblies.Add(Group);
        Group->RegisterComponent();
    }
    // Only five meshes for all the additional moving pieces. They are built
    // on the rendering clients, never persisted as actors or attached to rail.
    const auto AddHardware=[this](const TCHAR* Key, int32 Count){
        UStaticMesh* Mesh=SR::Asset<UStaticMesh>(Key);
        if(!Mesh){
            UE_LOG(LogSkyRail,Warning,TEXT("Missing mechanical detail %s"),Key);
            return;
        }
        auto* Group=NewObject<UInstancedStaticMeshComponent>(this,NAME_None,RF_Transient);
        Group->SetupAttachment(GetRootComponent());
        Group->SetMobility(EComponentMobility::Movable);
        Group->SetStaticMesh(Mesh);
        Group->SetGenerateOverlapEvents(false);
        Group->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Group->SetCanEverAffectNavigation(false);
        Group->PreAllocateInstancesMemory(Count);
        for(int32 N=0;N<Count;++N)Group->AddInstance(FTransform::Identity);
        Hardware.Add(Group);
        Group->RegisterComponent();
    };
    if(bLauncher){
        AddHardware(TEXT("SM_SR_Keel"),1);
        AddHardware(TEXT("SM_SR_Brace"),48);
        AddHardware(TEXT("SM_SR_Dog"),2);
    }else{
        AddHardware(TEXT("SM_SR_Shock"),40);
        AddHardware(TEXT("SM_SR_Chrome"),40);
    }
    if(Hardware.Num()!=(bLauncher?3:2)){
        for(auto& Group:Hardware)Group->DestroyComponent();
        Hardware.Reset();
    }
}
void ASkyRailTerminal::BeginPlay()
{
    if(GetPowerInfo())Socket->SetPowerInfo(GetPowerInfo());
    Super::BeginPlay();
    if(GetPowerInfo()&&Socket->GetPowerInfo()!=GetPowerInfo())Socket->SetPowerInfo(GetPowerInfo());
    if(HasAuthority()){
        if(StationName.IsEmpty()){
            const FIntVector Loc=FIntVector(GetActorLocation()/100.);
            StationName=FString::Printf(TEXT("%s %04u"),bLauncher?TEXT("SR-L"):TEXT("SR-R"),GetTypeHash(Loc)%10000u);
        }
        EnsureTrack();
    }
    if(GetNetMode()!=NM_DedicatedServer&&FApp::CanEverRender()){
        GroupParts();
        if(!bLauncher&&Parts[1]->GetStaticMesh())Energy=Parts[1]->CreateDynamicMaterialInstance(0);
    }
    if(!HasAuthority())MaskRails();
    bHasPose=0;
    Animate(0,0,0,0,0);
    UE_LOG(LogSkyRail,Log,TEXT("%s ready=%d road=%s bays=%d models=%d mesh=%s"),*StationName,Ready(),*GetNameSafe(Road),Bays.Num(),Parts.Num(),*GetNameSafe(Parts[0]->GetStaticMesh()));
}
void ASkyRailTerminal::EndPlay(const EEndPlayReason::Type Reason)
{
    Super::EndPlay(Reason);
}

AFGBuildableRailroadTrack* ASkyRailTerminal::AddRoad(FVector Local,double Length)
{
    auto* B=AFGBuildableSubsystem::Get(GetWorld());
    auto* RailClass=SR::Vanilla<AFGBuildableRailroadTrack>(TEXT("Buildable/Factory/Train/Track/Build_RailroadTrackIntegrated"));
    auto* Rec=SR::Vanilla<UFGRecipe>(TEXT("Recipes/Buildings/Recipe_RailroadTrackIntegrated"));
    if(!B||!RailClass||!Rec)return nullptr;
    const FTransform Base(GetActorQuat(),GetActorTransform().TransformPosition(Local));
    auto* R=Cast<AFGBuildableRailroadTrack>(B->BeginSpawnBuildable(RailClass,Base));
    if(!R)return nullptr;
    R->SetBuiltWithRecipe(Rec);
    R->SetIsOwnedByPlatform(true);
    R->SetParentBuildableActor(this);
    auto* Data=R->GetMutableSplinePointData();
    const FVector Delta(Length,0,0);
    Data->Reset();
    Data->Emplace(FVector::ZeroVector,Delta);
    Data->Emplace(Delta,Delta);
    R->FinishSpawning(Base);
    return R;
}
void ASkyRailTerminal::MaskRails()
{
    // The launcher has its own rails on the moving beam. Keep the socket and
    // collision on the logical track. Sky berths have no visible rail at all.
    if(bLauncher&&IsValid(Road))Road->SetBuildableHiddenInGame(true,false);
    for(auto& Bay:Bays)if(IsValid(Bay)){
        Bay->SetBuildableHiddenInGame(true,true);
        Bay->SetActorEnableCollision(false);
    }
}
void ASkyRailTerminal::AttachStop()
{
    if(!IsValid(Road)||IsValid(Stop))return;
    auto* B=AFGBuildableSubsystem::Get(GetWorld());
    auto* Recipe=SR::Vanilla<UFGRecipe>(TEXT("Buildable/Factory/Train/Station/Recipe_TrainStation"));
    if(!B||!Recipe)return;
    FTransform Where(GetActorRotation()+FRotator(0,180,0),RailCentre()+GetActorForwardVector()*3200.);
    Stop=Cast<ASkyRailDock>(B->BeginSpawnBuildable(ASkyRailDock::StaticClass(),Where));
    if(!Stop)return;
    Stop->Configure(Road,this);
    Stop->SetBuiltWithRecipe(Recipe);
    Stop->FinishSpawning(Where);
    Marker=Stop->GetStationIdentifier();
    if(Marker) Marker->SetStationName(FText::FromString(StationName));
}
void ASkyRailTerminal::EnsureTrack()
{
    if(!HasAuthority()||GetIsDismantled()||!AFGBuildableSubsystem::Get(GetWorld()))return;
    if(!IsValid(Road))Road=AddRoad(FVector(-4800,0,600),bLauncher?8800:11200);
    if(!IsValid(Road))return;
    Road->SetParentBuildableActor(this);
    if(bLauncher){
        AttachStop();
        if(IsValid(Stop)&&!IsValid(Marker)) Marker=Stop->GetStationIdentifier();
    }else{
        Bays.SetNum(4);
        for(int i=0;i<4;i++){
            if(!IsValid(Bays[i]))Bays[i]=AddRoad(FVector(-4800,(i&1)?1400:-1400,i<2?2100:3600),9600);
            if(auto* R=Bays[i].Get()){
                R->SetParentBuildableActor(this);
            }
        }
    }
    MaskRails();
    GraphHint=Road->GetTrackGraphID();
}
void ASkyRailTerminal::RefreshPower()
{
    // Give each terminal one vanilla grid socket. The through conductor of
    // its ground track connects to that socket like a normal station. The
    // physically isolated holding tracks never join the two factories.
    if(!HasAuthority()||!IsValid(Road)||!IsValid(Socket)||Road->GetTrackGraphID()==INDEX_NONE)return;
    auto* Rail=AFGRailroadSubsystem::Get(GetWorld());
    if(!Rail)return;
    auto* Bus=Rail->GetThirdRailForTrack(Road);
    if(!IsValid(Bus)||Bus==Socket||!Bus->IsHidden()||Socket->HasHiddenConnection(Bus))return;
    TArray<UFGCircuitConnectionComponent*> Old;
    Socket->GetHiddenConnections(Old);
    for(auto* Prior:Old)if(IsValid(Prior)&&Prior!=Bus)Socket->RemoveHiddenConnection(Prior);
    Socket->AddHiddenConnection(Bus);
}
bool ASkyRailTerminal::Ready() const
{
    if(!IsValid(Road)||Road->GetTrackGraphID()==INDEX_NONE)return false;
    if(bLauncher)return IsValid(Stop)&&IsValid(Identifier());
    if(Bays.Num()!=4)return false;
    for(const auto& R:Bays)if(!IsValid(R)||R->GetTrackGraphID()==INDEX_NONE)return false;
    return true;
}
bool ASkyRailTerminal::Running() const
{
    return !bPaused&&!GetIsDismantled()&&HasPower()&&!IsProductionPaused();
}
int32 ASkyRailTerminal::Graph()const{return IsValid(Road)?Road->GetTrackGraphID():GraphHint;}
AFGTrainStationIdentifier* ASkyRailTerminal::Identifier() const
{
    return IsValid(Stop)?Stop->GetStationIdentifier():Marker.Get();
}
void ASkyRailTerminal::SetStationLabel(const FString& Text)
{
    FString New=Text.TrimStartAndEnd().Left(45);
    if(New.IsEmpty()||!HasAuthority())return;
    StationName=New;
    if(auto* S=Identifier())S->SetStationName(FText::FromString(New));
    ForceNetUpdate();
}
FString ASkyRailTerminal::Title() const
{
    return IsValid(Identifier())?Identifier()->GetStationName().ToString():StationName;
}
ASkyRailTerminal* ASkyRailTerminal::OverrideFor(AFGRailroadVehicle* Lead) const
{
    for(const auto& Link:Links)if(Lead&&Link.Lead==Lead&&IsValid(Link.Target))return Link.Target;
    return nullptr;
}
void ASkyRailTerminal::SetOverride(AFGRailroadVehicle* Lead,ASkyRailTerminal* Target)
{
    if(!HasAuthority()||!IsValid(Lead))return;
    Links.RemoveAll([=](const auto& X){return X.Lead==Lead||!IsValid(X.Lead)||!IsValid(X.Target);});
    if(IsValid(Target)){auto& X=Links.AddDefaulted_GetRef();X.Lead=Lead;X.Target=Target;}
    ForceNetUpdate();
}
void ASkyRailTerminal::SetMessage(const FString& New)
{
    if(Message==New)return;
    Message=New;
    ForceNetUpdate();
}
void ASkyRailTerminal::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps)const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ASkyRailTerminal,Road);
    DOREPLIFETIME(ASkyRailTerminal,Bays);
    DOREPLIFETIME(ASkyRailTerminal,Stop);
    DOREPLIFETIME(ASkyRailTerminal,Marker);
    DOREPLIFETIME(ASkyRailTerminal,StationName);
    DOREPLIFETIME(ASkyRailTerminal,bPaused);
    DOREPLIFETIME(ASkyRailTerminal,DefaultReceiver);
    DOREPLIFETIME(ASkyRailTerminal,Links);
    DOREPLIFETIME(ASkyRailTerminal,Message);
    DOREPLIFETIME(ASkyRailTerminal,OnDeck);
    DOREPLIFETIME(ASkyRailTerminal,bInUse);
    DOREPLIFETIME(ASkyRailTerminal,bClearExit);
    DOREPLIFETIME(ASkyRailTerminal,GraphHint);
}
bool ASkyRailTerminal::CanDismantle_Implementation()const
{
    if(bInUse||(IsValid(Road)&&Road->IsOccupied()))return false;
    for(const auto& R:Bays)if(IsValid(R)&&R->IsOccupied())return false;
    return Super::CanDismantle_Implementation();
}
void ASkyRailTerminal::Dismantle_Implementation()
{
    if(HasAuthority()){
        if(!CanDismantle_Implementation())return;
        if(IsValid(Stop))IFGDismantleInterface::Execute_Dismantle(Stop);
        if(IsValid(Road)&&!Road->GetIsDismantled())IFGDismantleInterface::Execute_Dismantle(Road);
        for(auto& B:Bays)if(IsValid(B))IFGDismantleInterface::Execute_Dismantle(B);
    }
    Super::Dismantle_Implementation();
}
void ASkyRailTerminal::UpdateUseState_Implementation(AFGCharacterPlayer*,const FVector&,UPrimitiveComponent*,FUseState& State)
{
    State.SetUseState(UFGUseState_Valid::StaticClass());
}
FText ASkyRailTerminal::GetLookAtDecription_Implementation(AFGCharacterPlayer*,const FUseState&)const
{
    return FText::FromString(Title());
}
void ASkyRailTerminal::OnUse_Implementation(AFGCharacterPlayer* P,const FUseState&)
{
    if(P&&P->IsLocallyControlled())OpenConsole(P);
}
