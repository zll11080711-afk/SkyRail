#include "SkyRailClearance.h"

#include "AbstractInstanceManager.h"
#include "CollisionQueryParams.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/LineBatchComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "FGMapCompassSettings.h"
#include "FGMapFunctionLibrary.h"
#include "FGMinimapCaptureActor.h"
#include "FGWorldHeightData.h"
#include "GameFramework/Actor.h"
#include "GameFramework/WorldSettings.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace SkyRailSpace
{
using namespace SkyRailPlan;

FVector Point(Vec P) { return FVector(P.X,P.Y,P.Z); }

FString Local(const TCHAR* Chinese,const TCHAR* English)
{
    return FInternationalization::Get().GetCurrentLanguage()->GetTwoLetterISOLanguageName()==TEXT("zh")
        ? Chinese : English;
}

// The train follows the planned path. It must never push nearby vehicles,
// wake world-partition cells or enter the game's sky damage zone to check it.
struct FSurvey
{
    UWorld* World;
    FVector Start, End;
    const TArray<AActor*>& Ignore;
    AFGMinimapCaptureActor* Map=nullptr;
    UFGWorldHeightData* Heights=nullptr;
    FCollisionQueryParams Query{SCENE_QUERY_STAT(SkyRailSurvey),false};
    FCollisionResponseParams Mask{ECR_Ignore};
    TArray<FHitResult> Hits;
    bool bTerrain=false;
    bool bObstacle=false;
    int32 Tests=0;

    FSurvey(UWorld* InWorld,const Route& Path,const TArray<AActor*>& Ignored)
        : World(InWorld),Start(Point(Path.Start)),End(Point(Path.End)),Ignore(Ignored)
    {
        Query.bFindInitialOverlaps=true;
        Query.AddIgnoredActors(Ignore);
        // Keep touches so a hit on an ignored instanced platform cannot hide
        // another solid just behind it. A multi sweep may return only touches.
        Mask.CollisionResponse.SetResponse(ECC_WorldStatic,ECR_Overlap);
        Mask.CollisionResponse.SetResponse(ECC_WorldDynamic,ECR_Overlap);
        Hits.Reserve(16);
    }

    void SetLimits(Checks& Limits)
    {
        // Map settings describe terrain, not the sky. Keep a separate safety
        // cap below the ~200,000 cm upper kill altitude of the stock world.
        Limits.WorldMax.Z=160000.0;
        Limits.WorldMin.Z=-150000.0;
        if(const auto* Settings=World->GetWorldSettings();Settings && Settings->KillZ<0.f)
            Limits.WorldMin.Z=FMath::Max(Limits.WorldMin.Z,double(Settings->KillZ));

        Map=UFGMapFunctionLibrary::GetMinimapCaptureActor(World);
        if(!IsValid(Map)) return;
        FVector2D A=FVector2D::ZeroVector,B=FVector2D::ZeroVector;
        UFGMapFunctionLibrary::GetWorldBounds(World,A,B);
        if(!A.ContainsNaN() && !B.ContainsNaN() && FMath::Abs(A.X-B.X)>100.0 && FMath::Abs(A.Y-B.Y)>100.0)
        {
            Limits.WorldMin.X=FMath::Min(A.X,B.X);
            Limits.WorldMax.X=FMath::Max(A.X,B.X);
            Limits.WorldMin.Y=FMath::Min(A.Y,B.Y);
            Limits.WorldMax.Y=FMath::Max(A.Y,B.Y);
        }

        // Height data is a baked overview of the whole terrain, independent
        // of the player's loaded cells. It does not contain player structures.
        if(const auto* Settings=UFGMapCompassSettings::Get())
        {
            UFGWorldHeightData* Grid=Settings->GetWorldHeightData();
            if(IsValid(Grid) && Grid->mHeightDataResolution>1 &&
                int64(Grid->mHeightDataResolution)*Grid->mHeightDataResolution<=Grid->mHeightData.Num())
                Heights=Grid;
        }
    }

    bool BelowTerrain(const FVector& Position,double Radius) const
    {
        // Avoid replacing accurate pad-level collision checks with a coarse
        // height cell from a nearby cliff. Ignore map edges with missing cells.
        if(!Heights || Position.Z>85000.0 ||
            FVector::DistSquared2D(Position,Start)<FMath::Square(12000.0) ||
            FVector::DistSquared2D(Position,End)<FMath::Square(11500.0))
            return false;
        const FVector2D UV=UFGMapFunctionLibrary::GetNormalizedPosition(Map,Position);
        const double Margin=1.0/Heights->mHeightDataResolution;
        if(UV.ContainsNaN() || UV.X<Margin || UV.X>1-Margin || UV.Y<Margin || UV.Y>1-Margin)
            return false;
        const double Ground=Heights->GetZValueFromNormalizedPosition(UV);
        return FMath::IsFinite(Ground) && Ground>-150000.0 && Ground<85000.0 && Ground+Radius>Position.Z;
    }

    bool Blocked(Vec A,Vec B,double Radius)
    {
        const FVector From=Point(A),To=Point(B);
        ++Tests;
        if(BelowTerrain(To,Radius))
        {
            bTerrain=true;
            return true;
        }
        Hits.Reset();
        World->SweepMultiByChannel(Hits,From,To,FQuat::Identity,ECC_Visibility,
            FCollisionShape::MakeSphere(float(Radius)),Query,Mask);
        for(const FHitResult& Hit:Hits)
        {
            const auto* Component=Hit.GetComponent();
            if(!Component || Component->GetCollisionResponseToChannel(ECC_Visibility)!=ECR_Block)
                continue;
            if(auto* Manager=Cast<AAbstractInstanceManager>(Hit.GetActor()))
            {
                FInstanceHandle Handle;
                if(Manager->ResolveHit(Hit,Handle))
                {
                    AActor* Owner=AAbstractInstanceManager::GetOwnerByHandle(Handle);
                    if(Owner && Ignore.Contains(Owner)) continue;
                }
            }
            bObstacle=true;
            return true;
        }
        return false;
    }
};

FString Problem(Failure Error,const FSurvey& Survey)
{
    switch(Error)
    {
        case Failure::TooClose:
            return Local(TEXT("站点过近或高差过大"),TEXT("Stations too close or too steep"));
        case Failure::TooLong:
            return Local(TEXT("列车超出平台"),TEXT("Train beyond deck"));
        case Failure::NoBerth:
            return Local(TEXT("进站或降落区受阻"),TEXT("Capture or landing area blocked"));
        case Failure::NoClearance:
            if(Survey.bObstacle)
                return Local(TEXT("轨道或航线受阻"),TEXT("Track or flight path blocked"));
            if(Survey.bTerrain)
                return Local(TEXT("地形阻挡航线"),TEXT("Terrain in flight path"));
            return Local(TEXT("超出边界或坡度限制"),TEXT("Beyond map or pitch limit"));
        default:
            return Local(TEXT("无效线路"),TEXT("Invalid route"));
    }
}

// Single ephemeral ISM: no Tick, physics, UI overlay or shipping-only debug
// helpers. Repeated previews replace the existing geometry, even on failure.
TWeakObjectPtr<AActor> PreviewActor;

struct FTrace
{
    FVector Origin;
    TArray<FTransform> Parts;
    explicit FTrace(FVector InOrigin):Origin(InOrigin) { Parts.Reserve(380); }

    void Bar(FVector A,FVector B,double Width)
    {
        const FVector D=B-A;
        const double Length=D.Size();
        if(Length<1.0) return;
        Parts.Emplace(D.Rotation(),(A+B)*0.5-Origin,FVector(Length,Width,Width)/100.0);
    }

    void Arrow(FVector Tip,FVector Dir,double Size)
    {
        const FVector Side=(-Dir.Y*FVector::ForwardVector+Dir.X*FVector::RightVector).GetSafeNormal();
        const FVector Base=Tip-Dir*Size;
        Bar(Base+Side*(Size*0.47),Tip,Size*0.11);
        Bar(Base-Side*(Size*0.47),Tip,Size*0.11);
    }

    void Arc(FVector Center,double Radius,FVector X,FVector Y,int32 Segments)
    {
        FVector Last=Center+X*Radius;
        for(int32 I=1;I<=Segments;++I)
        {
            const double Angle=UE_DOUBLE_PI*I/10.;
            const FVector Current=Center+(X*FMath::Cos(Angle)+Y*FMath::Sin(Angle))*Radius;
            Bar(Last,Current,29.0);
            Last=Current;
        }
    }

    void AddPath(const Flight& F)
    {
        const FVector Joint=Point(F.Aim(1.,F.Path.HeadX-DeckHalf).Position);
        const FVector Tip=Point(F.Aim(1.,F.Path.HeadX-RingLastX).Position);
        const FVector Side=FRotator(0.,F.AimYaw,0.).Quaternion().GetAxisY()*185.;
        Bar(Joint+Side,Tip+Side,32.);
        Bar(Joint-Side,Tip-Side,32.);
        for(int32 I=0;I<RingCount;++I)
        {
            const auto Ring=F.Ring(1.0,I);
            const FQuat Aim=FRotator(Ring.Pitch,Ring.Yaw,0.0).Quaternion();
            const FVector Y=Aim.GetAxisY();
            const FVector Offset=Y*RingLocal(I,1.).Y;
            const double Radius=(RingInner+RingOuter)*.5;
            Arc(Point(Ring.Position)+Offset,Radius,Aim.GetAxisZ(), Y,10);
            Arc(Point(Ring.Position)-Offset,Radius,Aim.GetAxisZ(),-Y,10);
        }
        const int32 Steps=FMath::Clamp(FMath::CeilToInt(F.ArcLength/2600.0),40,164);
        const double Spacing=F.ArcLength/Steps;
        FVector Last=Point(F.Aim(1.0,F.Path.HeadX+DeckHalf).Position);
        for(int32 I=0;I<=Steps;++I)
        {
            // Join the nose's inbound tangent to its path inside the field.
            const FVector P=Point(F.Sample(F.TimeAt(Spacing*I),-F.Path.Nose).Position);
            const FVector D=P-Last;
            const double Width=FMath::Clamp(30.0+0.00015*FVector::Dist(P,Origin),30.0,98.0);
            Bar(Last,P,Width);
            if(I>0 && I%8==2)
                Arrow(Last+D*0.6,D.GetSafeNormal(),Width*11.0);
            Last=P;
        }
        const FQuat Dive=FRotator(DivePitch,F.AimYaw,0.0).Quaternion();
        Arrow(Last-Dive.GetAxisX()*600.,Dive.GetAxisX(),520.);
        // Show one admissible descent, never advertise a reserved slot.
        int32 Slot=0;
        while(Slot<SlotCount && (F.SlotMask&(1<<Slot))==0) ++Slot;
        if(Slot>=SlotCount) return;
        const bool Direct=(F.DirectMask & (1<<(Slot&1)))!=0;
        for(int32 I=1;I<=40;++I)
        {
            const FVector P=Point((Direct ? F.Capture((DescentStart+WheelsDown)*I/40.,Slot,-F.Path.Nose,true)
                                         : I<=32 ? F.Capture(CaptureTime*I/32.,Slot,-F.Path.Nose)
                                        : F.Release(ReleaseTime*(I-32)/8.,Slot,-F.Path.Nose)).Position);
            Bar(Last,P,29.0);
            Last=P;
        }
        Arc(Last,300.,FVector::ForwardVector,FVector::RightVector,20);
    }
};
} // namespace SkyRailSpace

bool FSkyRailClearance::Build(UWorld* World,const SkyRailPlan::Route& Route,const TArray<AActor*>& Ignore,
                             SkyRailPlan::Flight& Flight,FString& Reason)
{
    using namespace SkyRailSpace;
    Reason.Reset();
    if(!IsValid(World) || !IsInGameThread())
    {
        Flight=SkyRailPlan::Flight{};
        Reason=Local(TEXT("当前无法检查线路"),TEXT("Survey unavailable"));
        return false;
    }
    const double Started=FPlatformTime::Seconds();
    FSurvey Survey(World,Route,Ignore);
    SkyRailPlan::Checks Limits;
    Survey.SetLimits(Limits);
    Limits.Blocked=[&Survey](Vec A,Vec B,double Radius){return Survey.Blocked(A,B,Radius);};
    const bool bOK=SkyRailPlan::Build(Route,Flight,Limits);
    if(!bOK) Reason=Problem(Flight.Error,Survey);
    UE_LOG(LogTemp,Verbose,TEXT("SkyRail survey: %d checks, %.2f ms, pitch %.1f, mask %x, error %d"),
        Survey.Tests,(FPlatformTime::Seconds()-Started)*1000.0,Flight.AimPitch,
        uint32(Flight.SlotMask),int32(Flight.Error));
    return bOK;
}

void FSkyRailClearance::Preview(UWorld* World,const SkyRailPlan::Flight& Flight,bool bClear,float Duration)
{
    using namespace SkyRailSpace;
    if(!IsValid(World) || !IsInGameThread() || World->GetNetMode()==NM_DedicatedServer) return;
    if(auto* Existing=PreviewActor.Get();Existing && Existing->GetWorld()==World)
    {
        Existing->Destroy();
        PreviewActor.Reset();
    }
    if(!FMath::IsFinite(Duration) || Duration<=0.f) return;
    // A failed adaptive check can leave a partially solved curve. Rebuild
    // only the nominal shape for the red preview, never a second world scan.
    SkyRailPlan::Flight Nominal;
    const auto* Visible=&Flight;
    if(Flight.Error!=Failure::None)
    {
        if(!SkyRailPlan::Build(Flight.Path,Nominal)) return;
        Visible=&Nominal;
        bClear=false;
    }
    if(Visible->Duration<=0.0) return;
    FTrace Trace(Point(Visible->Path.Start));
    Trace.AddPath(*Visible);
    if(Trace.Parts.IsEmpty()) return;

    FActorSpawnParameters Spawn;
    Spawn.ObjectFlags=RF_Transient;
    Spawn.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    AActor* Marker=World->SpawnActor<AActor>(AActor::StaticClass(),Trace.Origin,FRotator::ZeroRotator,Spawn);
    if(!Marker) return;
    PreviewActor=Marker;
    Marker->SetReplicates(false);
    Marker->SetActorEnableCollision(false);
    Marker->SetActorTickEnabled(false);
    Marker->SetLifeSpan(FMath::Clamp(Duration,.1f,60.f));
    const FLinearColor Tint=bClear ? FLinearColor(.03f,.73f,1.f,1.f):FLinearColor(1.f,.08f,.015f,1.f);
    UStaticMesh* Cube=LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Cube.Cube"),nullptr,LOAD_NoWarn);
    auto* Field=LoadObject<UMaterialInterface>(nullptr,TEXT("/SkyRail/M_SR_Field.M_SR_Field"),nullptr,LOAD_NoWarn);
    if(!Cube || !Field)
    {
        // Some cooked clients omit the engine primitives. Draw the same
        // world-space geometry on a private transient component in that case.
        auto* Lines=NewObject<ULineBatchComponent>(Marker,NAME_None,RF_Transient);
        Marker->SetRootComponent(Lines);
        Lines->SetCanEverAffectNavigation(false);
        TArray<FBatchedLine> Bars;
        Bars.Reserve(Trace.Parts.Num());
        for(const FTransform& Part:Trace.Parts)
            Bars.Emplace(Trace.Origin+Part.TransformPosition(FVector(-50,0,0)),
                         Trace.Origin+Part.TransformPosition(FVector(50,0,0)),
                         Tint,-1.f,float(Part.GetScale3D().Y*100.0),uint8(0));
        Lines->DrawLines(Bars);
        Lines->RegisterComponent();
        Lines->SetComponentTickEnabled(false);
        return;
    }
    auto* Mesh=NewObject<UInstancedStaticMeshComponent>(Marker,NAME_None,RF_Transient);
    Marker->SetRootComponent(Mesh);
    Mesh->SetMobility(EComponentMobility::Movable);
    Mesh->SetWorldLocation(Trace.Origin);
    Mesh->SetCanEverAffectNavigation(false);
    Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Mesh->SetGenerateOverlapEvents(false);
    Mesh->SetCastShadow(false);
    Mesh->SetStaticMesh(Cube);
    if(auto* Mat=UMaterialInstanceDynamic::Create(Field,Mesh))
    {
        Mat->SetVectorParameterValue(TEXT("Tint"),Tint);
        Mat->SetScalarParameterValue(TEXT("Pulse"),2.5f);
        Mat->SetScalarParameterValue(TEXT("Opacity"),.68f);
        Mesh->SetMaterial(0,Mat);
    }
    Mesh->AddInstances(Trace.Parts,false,false,false);
    Mesh->RegisterComponent();
}

