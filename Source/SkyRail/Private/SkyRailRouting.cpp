#include "SkyRailRouting.h"

#include "SkyRailTerminal.h"
#include "SkyRailNetwork.h"
#include "SkyRailPlan.h"
#include "SkyRailCommon.h"
#include "SkyRailTransfer.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGTrainStationIdentifier.h"
#include "FGLocomotive.h"
#include "FGTrain.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRailroadSignalBlock.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "RailroadNavigation.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Patching/NativeHookManager.h"

namespace SkyRailRouting
{
namespace
{
using Station=AFGBuildableRailroadStation;
using Marker=AFGTrainStationIdentifier;
using Terminal=ASkyRailTerminal;
using Result=FRailroadPathFindingResult;
using Filter=FRailroadGraphAStarFilter;
using Point=FRailroadGraphAStarPathPoint;

// Compare actual rail distances with one transfer, in seconds. Allow time
// for stopping on the launcher and accelerating away from the receiver.
constexpr double Cruise=2700.; // cm/s
constexpr double Transfer=SkyRailPlan::PrepTime+SkyRailPlan::CaptureTime+SkyRailPlan::ReleaseTime+8.;

int32 Graph(Terminal* T)
{
    return T->HasAuthority()?T->Graph():T->GraphHint;
}
bool Ready(Terminal* T)
{
    if(!IsValid(T)||!T->HasActorBegunPlay()||T->GetIsDismantled()||!T->Ready()||!T->Running())return false;
    auto* Port=T->Road->GetConnection(T->IsLauncher()?0:1);
    if(!IsValid(Port)||!Port->IsConnected())return false;
    const auto Block=T->Road->GetSignalBlock().Pin();
    return !Block||!Block->IsPathBlock();
}
bool ValidPath(const Result& Route)
{
    return Route.Result==ERailroadPathFindingResult::RPFR_Success && Route.Path.IsValid() && !Route.Path->PathPoints.IsEmpty();
}
double Distance(const Result& Route,AFGLocomotive* Loco)
{
    const auto& Start=Route.Path->PathPoints[0];
    const auto At=Loco->GetTrackPosition();
    const auto* Joint=Start.TrackConnection.Get();
    const double Approach=Joint?FMath::Abs(At.Offset-Joint->GetTrackPosition().Offset):0.;
    return FMath::Max(0.,Approach+Start.Distance-Loco->GetLength()*.5);
}

// Ask the vanilla directed track graph if a forward-only train can actually
// leave this receiver and reach the correct side of the passenger's stop.
// No probe train, fake switch, or connection across power grids is needed.
double ExitDistance(Terminal* Exit,Station* Goal)
{
    auto* From=Exit->Road->GetConnection(1);
    const auto At=Goal->GetTrackPosition();
    if(!IsValid(From)||!At.IsValid())return -1.;
    auto* To=At.Track->GetConnection(At.Forward>0?1:0);
    if(!IsValid(To)||To->GetStation()!=Goal)return -1.;
    FRailroadGraphAStarHelper GraphQuery;
    FGraphAStar<FRailroadGraphAStarHelper> Solver(GraphQuery);
    TArray<Point> Points;
    Filter Rules;
    Rules.AcceptsPartialSolution=false;
    Rules.IgnoreSignals=false;
    if(Solver.FindPath(Point(From),Point(To),Rules,Points)!=EGraphAStarResult::SearchSuccess||
       Points.IsEmpty()||Points.Last().TrackConnection!=To)return -1.;
    double Cm=Exit->Road->GetLength()-8000.;
    for(const auto& Node:Points){
        const auto* K=Node.TrackConnection;
        if(!IsValid(K)||!IsValid(K->GetTrack()))return -1.;
        if(K!=From)Cm+=K->GetTrack()->GetLength();
    }
    return FMath::Max(0.,Cm-800.);
}

struct FOption
{
    Terminal* Start=nullptr;
    Terminal* Exit=nullptr;
    Result Approach;
    double Seconds=0.;
};

bool Choose(AFGLocomotive* Loco,Station* Goal,Terminal* OnDeck,double BestTime,FOption& Pick,
            SkyRailPlan::Flight& Flight,FString& Why)
{
    if(!IsValid(Loco)||!IsValid(Goal)||!IsValid(Loco->GetTrain())||Goal->IsA<ASkyRailDock>())return false;
    const int32 Source=Loco->GetTrackGraphID(),Target=Goal->GetTrackGraphID();
    auto* W=Loco->GetWorld();
    if(!W||W->bIsTearingDown||Source==INDEX_NONE||Target==INDEX_NONE||BestTime<=Transfer)return false;
    // Vanilla-only networks finish here, before inspecting rolling stock or searching any extra rail paths.
    TArray<Terminal*,TInlineAllocator<4>> Gates;
    if(OnDeck)Gates.Add(OnDeck);
    else for(TActorIterator<ASkyRailLauncher> It(W);It;++It){
        auto* L=*It;
        if(L->Graph()==Source&&Ready(L)&&IsValid(L->Stop))Gates.Add(L);
    }
    if(Gates.IsEmpty())return false;
    FSkyRailConsist Cars;
    if(!FSkyRailTransfer::Inspect(Loco->GetTrain(),Cars,Why)||Cars.Lead!=Loco||Cars.LengthCm>8001.f)return false;
    TArray<FOption> Starts;
    for(auto* L:Gates){
        if(OnDeck){Starts.Add({L,nullptr,{},0.});break;}
        const auto Path=FRailroadNavigation::FindPathSync(Loco,L->Stop);
        if(!ValidPath(Path))continue;
        const double Cost=Distance(Path,Loco)/Cruise;
        if(Cost+Transfer<BestTime)Starts.Add({L,nullptr,Path,Cost});
    }
    if(Starts.IsEmpty())return false;
    TArray<FOption> Options;
    for(TActorIterator<ASkyRailReceiver> It(W);It;++It){
        auto* R=*It;
        // Finish the last mile after landing. A train first started on a receiver
        // can still depart for a disconnected graph when it has no direct path.
        if(!OnDeck&&BestTime<TNumericLimits<double>::Max()&&R->Road==Loco->GetTrackPosition().Track.Get())return false;
        if(R->Graph()!=Target||!Ready(R))continue;
        const double Ground=ExitDistance(R,Goal);
        if(Ground<0)continue;
        for(auto& Leg:Starts){
            auto* L=Leg.Start;
            auto* Pin=L->OverrideFor(Loco);
            if(!Pin)Pin=L->DefaultReceiver;
            if(IsValid(Pin)&&Pin!=R)continue;
            const double Run=FVector::Distance(L->RailCentre(),R->RailCentre());
            const double Total=Leg.Seconds+Transfer+1.5+Run*.000015+Ground/Cruise;
            if(Total<BestTime)Options.Add({L,R,Leg.Approach,Total});
        }
    }
    Options.Sort([](const FOption& A,const FOption& B){
        if(A.Seconds!=B.Seconds)return A.Seconds<B.Seconds;
        if(A.Start!=B.Start)return A.Start->GetFName().LexicalLess(B.Start->GetFName());
        return A.Exit->GetFName().LexicalLess(B.Exit->GetFName());
    });
    for(const auto& Candidate:Options){
        if(!ASkyRailNetwork::Survey(Candidate.Start,Candidate.Exit,Loco->GetTrain(),Flight,Why))continue;
        Pick=Candidate;
        return true;
    }
    return false;
}

// The timetable editor normally asks for only one physical graph. Extend its
// choices without changing any station's real graph ID or conductor.
void AddStations(const AFGRailroadSubsystem* Rail,int32 ID,TArray<Marker*>& Out)
{
    if(!IsInGameThread()||ID==INDEX_NONE||!IsValid(Rail))return;
    UWorld* W=Rail->GetWorld();
    if(!W||!W->HasBegunPlay()||W->bIsTearingDown)return;
    bool bLinked=false;
    for(TActorIterator<ASkyRailLauncher> It(W);It;++It)
        if(Graph(*It)==ID){bLinked=true;break;}
    if(!bLinked)return;
    TSet<int32> Remote;
    for(TActorIterator<ASkyRailReceiver> It(W);It;++It){
        int32 Destination=Graph(*It);
        if(Destination!=INDEX_NONE&&Destination!=ID)Remote.Add(Destination);
    }
    if(Remote.IsEmpty())return;
    TSet<Marker*> Launchers;
    for(TActorIterator<ASkyRailLauncher> It(W);It;++It)Launchers.Add(It->Identifier());
    TArray<Marker*> Global;
    Rail->GetAllTrainStations(Global);
    for(auto* S:Global)
        if(IsValid(S)&&Remote.Contains(S->GetTrackGraphID())&&!Launchers.Contains(S))Out.AddUnique(S);
}
}

Terminal* ExitFor(Terminal* Here,AFGLocomotive* Engine,Marker* Destination,
                  SkyRailPlan::Flight& Flight,FString& Why)
{
    FOption Plan;
    if(IsValid(Destination)&&Choose(Engine,Destination->GetStation(),Here,TNumericLimits<double>::Max(),Plan,Flight,Why))
        return Plan.Exit;
    if(Why.IsEmpty())Why=SR::L(TEXT("未找到能正向驶往下一站的捕获站，请检查出轨、信号和供电"),
        TEXT("No receiver can reach the next stop. Check the exit, signals and power."));
    return nullptr;
}

void Install()
{
#if !WITH_EDITOR
    static bool Installed=false;
    if(Installed)return;
    Installed=true;
    SUBSCRIBE_METHOD_AFTER(AFGRailroadSubsystem::GetTrainStations,AddStations);
    SUBSCRIBE_METHOD(FRailroadNavigation::FindPathSync,[](auto& Call,AFGLocomotive* Loco,Station* Goal,Filter Rules){
        if(!IsInGameThread()||Rules.IgnoreSignals||Rules.AcceptsPartialSolution||!IsValid(Goal)||
           Goal->IsA<ASkyRailDock>()||!IsValid(Goal->GetStationIdentifier())||!IsValid(Loco)||!Loco->HasAuthority())return;
        auto* Train=Loco->GetTrain();
        if(!IsValid(Train)||!Train->IsSelfDrivingEnabled()||!Train->HasTimeTable())return;
        auto* M=Train->GetTimeTable();
        if(!IsValid(M)||M->GetNumStops()<2||!M->IsValidStop(M->GetCurrentStop())||
           M->GetStop(M->GetCurrentStop()).Station!=Goal->GetStationIdentifier())return;
        const auto Direct=Call(Loco,Goal,Rules);
        FOption Pick;
        SkyRailPlan::Flight Travel;
        FString Why;
        const double ByRail=ValidPath(Direct)?Distance(Direct,Loco)/Cruise:TNumericLimits<double>::Max();
        if(!Choose(Loco,Goal,nullptr,ByRail,Pick,Travel,Why))return;
        // The native controller drives the real approach, and still watches the
        // original destination for timetable edits. The player sees no extra stop.
        Pick.Approach.Path->Station=Goal;
        Call.Override(Pick.Approach);
        UE_LOG(LogSkyRail,Log,TEXT("Auto route %s via %s -> %s to %s, %.1fs"),
            *GetNameSafe(Train),*Pick.Start->Title(),*Pick.Exit->Title(),*Goal->GetStationIdentifier()->GetStationName().ToString(),Pick.Seconds);
    });
#endif
}
}
