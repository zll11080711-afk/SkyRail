#include "SkyRailNetwork.h"
#include "SkyRailRuntime.h"
#include "SkyRailCommon.h"
#include "SkyRailPanel.h"
#include "SkyRailClearance.h"
#include "SkyRailTransfer.h"
#include "SkyRailRouting.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "FGLocomotive.h"
#include "FGLocomotiveMovementComponent.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "Buildables/FGBuildableRailroadSignal.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadSignalBlock.h"
#include "FGRailroadTimeTable.h"
#include "FGTrainStationIdentifier.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "Kismet/GameplayStatics.h"

ASkyRailNetwork::ASkyRailNetwork()
{
    ReplicationPolicy=ESubsystemReplicationPolicy::SpawnOnServer_Replicate;
    bAlwaysRelevant=true;
    SetNetUpdateFrequency(10.f);
}
ASkyRailNetwork* ASkyRailNetwork::Get(UWorld* W)
{
    if(W)for(TActorIterator<ASkyRailNetwork> I(W);I;++I)return *I;
    return nullptr;
}
void ASkyRailNetwork::BeginPlay()
{
    Super::BeginPlay();
    Runtime=MakeShared<FSkyRailRuntime>();
    AfterActors=FWorldDelegates::OnWorldPostActorTick.AddUObject(this,&ASkyRailNetwork::Step);
    UE_LOG(LogSkyRail,Log,TEXT("Active dispatcher authority=%d pending=%d"),HasAuthority(),Trips.Num());
}
void ASkyRailNetwork::EndPlay(const EEndPlayReason::Type Reason)
{
    FWorldDelegates::OnWorldPostActorTick.Remove(AfterActors);
    Runtime.Reset();
    if(GetNetMode()!=NM_DedicatedServer)FSkyRailPanel::Close();
    Super::EndPlay(Reason);
}
void ASkyRailNetwork::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps)const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ASkyRailNetwork,Trips);
}
double ASkyRailNetwork::Clock()const
{
    auto* W=GetWorld();
    auto* GS=W?W->GetGameState():nullptr;
    return GS?GS->GetServerWorldTimeSeconds():(W?W->GetTimeSeconds():0.);
}
void ASkyRailNetwork::PreSaveGame_Implementation(int32,int32)
{
    SavedAt=Clock();
    UE_LOG(LogSkyRail,Log,TEXT("Saved %d trip(s) at %.2f"),Trips.Num(),SavedAt);
}
void ASkyRailNetwork::PostLoadGame_Implementation(int32,int32){bReload=true;}
void ASkyRailNetwork::Step(UWorld* World,ELevelTick Type,float Delta)
{
    if(Type!=LEVELTICK_All||!Runtime||World!=GetWorld()||Delta<=0||!World->HasBegunPlay()||World->bIsTearingDown)return;
    const double Now=Clock();
    if(HasAuthority()){
        if(bReload){
            bReload=false;
            for(auto& T:Trips){
                auto J=SR::Job(T,Runtime->Cache(T).Flight);
                SkyRailPlan::Dispatcher Temp;
                Temp.Jobs.push_back(J);Temp.Rebase(Now-SavedAt);
                T.FoldUntil=T.FoldUntil>SavedAt ? Now+T.FoldUntil-SavedAt : -1.;
                SR::Copy(T,Temp.Jobs[0]);
                if(!T.Vehicles.IsEmpty()&&IsValid(T.Vehicles[0]))T.Train=T.Vehicles[0]->GetTrain();
            }
            UE_LOG(LogSkyRail,Log,TEXT("Resumed %d trip(s) at %.2f"),Trips.Num(),Now);
            ForceNetUpdate();
        }
        if(Now>=Runtime->NextRefresh){
            Runtime->NextRefresh=Now+1.;
            Runtime->Towers.Reset();
            for(TActorIterator<ASkyRailTerminal> I(World);I;++I){
                ASkyRailTerminal* T=*I;
                if(!T->HasActorBegunPlay()||T->GetIsDismantled())continue;
                if(!T->Ready())T->EnsureTrack();
                T->RefreshPower();
                if(T->GraphHint!=T->Graph()){T->GraphHint=T->Graph();T->ForceNetUpdate();}
                Runtime->Towers.Add(T);
            }
            Runtime->Towers.Sort([](const auto& A,const auto& B){return A->GetFName().LexicalLess(B->GetFName());});
        }
        for(auto& Weak:Runtime->Towers){
            auto* L=Weak.Get();
            if(L&&L->IsLauncher()&&L->Ready()&&!L->GetIsDismantled())Scan(L,Now,Delta);
        }
        Dispatch(Now,Delta);
    }
    if(Trips.Num()||Runtime->State.Num()||Runtime->LastActive.Num()||Runtime->Grips.Num())Render(Now,Delta);
}
bool ASkyRailNetwork::Survey(ASkyRailTerminal* L,ASkyRailTerminal* R,AFGTrain* Train,SkyRailPlan::Flight& Plan,FString& Reason)
{
    Reason.Reset();
    if(!IsValid(L)||!IsValid(R)||L->GetWorld()!=R->GetWorld()||!L->IsLauncher()||R->IsLauncher()){
        Reason=SR::L(TEXT("请选择重力捕获站"),TEXT("Select a gravity receiver"));return false;
    }
    SkyRailPlan::Route Route;
    Route.Start=SR::V(L->RailCentre());Route.End=SR::V(R->RailCentre());
    Route.StartYaw=L->GetActorRotation().Yaw;Route.EndYaw=R->GetActorRotation().Yaw;
    TArray<AActor*> Omit={L,R};
    for(auto* S:{L,R}){
        if(IsValid(S->Stop))Omit.Add(S->Stop);
        if(IsValid(S->Road)){
            Omit.Add(S->Road);
            for(int n=0;n<2;n++){
                auto* K=S->Road->GetConnection(n);if(!K)continue;
                // Signal housings are clear of a train at the rail joint, but
                // the conservative spherical clearance sweep includes them.
                auto SkipFittings=[&](UFGRailroadTrackConnectionComponent* Port){
                    if(IsValid(Port->GetFacingSignal()))Omit.AddUnique(Port->GetFacingSignal());
                    if(IsValid(Port->GetTrailingSignal()))Omit.AddUnique(Port->GetTrailingSignal());
                };
                SkipFittings(K);
                for(auto* Joint:K->GetConnections())if(Joint&&Joint->GetTrack()){
                    Omit.Add(Joint->GetTrack());
                    SkipFittings(Joint);
                }
            }
        }
        for(auto& Track:S->Bays)if(IsValid(Track)){
            Omit.Add(Track);
            for(auto& Car:Track->GetVehicles())if(IsValid(Car))Omit.Add(Car);
        }
    }
    if(IsValid(Train)&&Train->HasAuthority()){
        FSkyRailConsist C;
        if(!FSkyRailTransfer::Inspect(Train,C,Reason))return false;
        Route.Length=C.LengthCm;
        Route.Nose=.5*C.Lead->GetLength();
        for(float Centre:C.CenterOffsetsCm)Route.AddCar(Centre);
        for(auto* V:C.Vehicles)Omit.Add(V);
    }
    for(auto I=L->GetWorld()->GetPlayerControllerIterator();I;++I)if(I->IsValid()&&I->Get()->GetPawn())Omit.Add(I->Get()->GetPawn());
    auto Result=FSkyRailClearance::Build(L->GetWorld(),Route,Omit,Plan,Reason);
    UE_LOG(LogSkyRail,Log,TEXT("Survey %s -> %s clear=%d slots=%x pitch=%.1f duration=%.2f %s"),
        *L->Title(),*R->Title(),Result,Plan.SlotMask,Plan.AimPitch,Plan.Duration,*Reason);
    return Result;
}

namespace
{
using Terminal=ASkyRailTerminal;
using Marker=AFGTrainStationIdentifier;
using Train=AFGTrain;
using Track=AFGBuildableRailroadTrack;
using Phase=SkyRailPlan::Phase;

int32 NextStop(Train* T,Marker* Here,Marker*& Target,bool* Automatic=nullptr)
{
    Target=nullptr;
    auto* M=T&&T->HasTimeTable()?T->GetTimeTable():nullptr;
    if(!IsValid(M)||!IsValid(Here)||M->GetNumStops()<2)return INDEX_NONE;
    const int Count=M->GetNumStops(),Current=M->GetCurrentStop();
    if(Current<0||Current>=Count)return INDEX_NONE;
    int Index=INDEX_NONE;
    if(M->GetStop(Current).Station==Here)Index=(Current+1)%Count;
    else if(M->GetStop((Current+Count-1)%Count).Station==Here)Index=Current;
    else if(M->IsValidStop(Current)){
        auto* Goal=M->GetStop(Current).Station.Get();
        if(IsValid(Goal)&&IsValid(Goal->GetStation())&&!Goal->GetStation()->IsA<ASkyRailDock>()){
            Index=Current;
            if(Automatic)*Automatic=true;
        }
    }
    if(Index!=INDEX_NONE&&M->IsValidStop(Index))Target=M->GetStop(Index).Station;
    return IsValid(Target)?Index:INDEX_NONE;
}
int32 ResumeIndex(const FSkyRailTrip& Trip)
{
    Train* T=Trip.Train;
    auto* M=IsValid(T)&&T->HasTimeTable()?T->GetTimeTable():nullptr;
    if(!Trip.bAutomatic||!IsValid(M)||!IsValid(Trip.To))return INDEX_NONE;
    const int N=M->GetNumStops();
    const int Graph=Trip.To->Graph();
    auto Match=[&](int I){
        if(I<0||I>=N||!M->IsValidStop(I))return false;
        Marker* S=M->GetStop(I).Station;
        return IsValid(S)&&IsValid(S->GetStation())&&S->GetTrackGraphID()==Graph;
    };
    if(Match(Trip.NextIndex)&&M->GetStop(Trip.NextIndex).Station==Trip.Next)return Trip.NextIndex;
    for(int i=0;i<N;i++)if(Match(i)&&M->GetStop(i).Station==Trip.Next)return i;
    const int First=FMath::Max(0,M->GetCurrentStop());
    for(int k=0;k<N;k++){int I=(First+k)%N;if(Match(I))return I;}
    return INDEX_NONE;
}
bool ReadyToExit(Terminal* R,Train* T,FString& Err)
{
    if(!IsValid(R)||!IsValid(R->Road)||!R->Road->GetConnection(1)||!R->Road->GetConnection(1)->IsConnected()){
        Err=SR::L(TEXT("出口未接轨"),TEXT("Connect a rail to the exit"));return false;
    }
    if(R->Road->IsOccupied()){
        Err=SR::L(TEXT("正在等待前车离开"),TEXT("Waiting for the previous train to clear"));return false;
    }
    auto* Next=R->Road->GetConnection(1)->GetConnection();
    if(!Next||!IsValid(Next->GetTrack())||Next->GetTrack()->IsOccupied()){
        Err=SR::L(TEXT("出口区段被占用"),TEXT("Exit track occupied"));return false;
    }
    return !T||FSkyRailTransfer::CanPlace(T,FRailroadTrackPosition(R->Road,8000,1),Err);
}
void HoldStill(const FSkyRailConsist& C)
{
    if(!C.Lead||!C.Lead->GetTrain())return;
    auto* T=C.Lead->GetTrain();
    if(T->IsSelfDrivingEnabled())T->SetSelfDrivingEnabled(false);
    T->mSimulationData.Velocity=0;
    for(auto* V:C.Vehicles)if(V&&V->GetRailroadVehicleMovementComponent())
        V->GetRailroadVehicleMovementComponent()->SetForwardSpeed(0.f);
    if(auto* M=C.Lead->GetLocomotiveMovementComponent())M->SetThrottleInput(0.f);
}
}
void ASkyRailNetwork::Scan(ASkyRailTerminal* L,double Now,float Delta)
{
    Track* Road=L->Road;
    if(Road->GetVehicles().IsEmpty()){
        if(L->OnDeck||L->HeldAuto){
            L->OnDeck=nullptr;L->HeldAuto=nullptr;L->bManualLaunch=false;L->ForceNetUpdate();
        }
        if(!L->bInUse){
            auto Block=Road->GetSignalBlock().Pin();
            if(Block&&Block->GetBlockValidation()==ERailroadBlockValidation::RBV_NoExitSignals&&
               Road->GetConnection(0)&&Road->GetConnection(0)->GetTrailingSignal())
                L->SetMessage(SR::L(TEXT("尽头区段无出口。在入口连接点两侧各放一台区块信号机"),TEXT("No exit signal. Pair block signals on both sides of the entrance joint.")));
            else if(!L->Message.IsEmpty())L->SetMessage({});
        }
        return;
    }
    AFGLocomotive* Lead=nullptr;
    for(auto& V:Road->GetVehicles()){
        auto* Candidate=Cast<AFGLocomotive>(V.Get());
        if(IsValid(Candidate)&&(!Lead||Candidate->GetTrackPosition().Offset>Lead->GetTrackPosition().Offset))Lead=Candidate;
    }
    if(!Lead||!IsValid(Lead->GetTrain()))return;
    auto* T=Lead->GetTrain();
    if(L->OnDeck!=Lead){L->OnDeck=Lead;L->NextSurvey=0;L->ForceNetUpdate();}
    for(const auto& Trip:Trips)if(Trip.Train==T)return;
    const auto& P=Lead->GetTrackPosition();
    if(P.Forward*(Lead->IsOrientationReversed()?-1.f:1.f)<0){
        L->SetMessage(SR::L(TEXT("车头需要朝向发射端"),TEXT("Face the locomotive toward launch")));return;
    }
    FSkyRailConsist C;
    FString Err;
    if(!FSkyRailTransfer::Inspect(T,C,Err)){
        L->SetMessage(SR::L(TEXT("限单车头和最多四节车厢"),TEXT("One forward locomotive and up to four wagons")));return;
    }
    const float Distance=8000.f-P.Offset;
    bool Auto=C.bSelfDriving||L->HeldAuto==Lead;
    const bool Driver=T->IsPlayerDriven()&&!Auto;
    const bool Command=L->bManualLaunch||Driver;
    // Self drivers use their own deceleration curve. Manual drivers are caught
    // on the straight approach, including high speed entries.
    if(Driver&&Distance>2.f&&C.SpeedCmS>0.f){
        const float Safe=FMath::Min(2350.f,FMath::Sqrt(2.f*785.f*Distance));
        if(C.SpeedCmS>Safe){
            const float NewSpeed=Safe*(Lead->IsOrientationReversed()?-1.f:1.f);
            T->mSimulationData.Velocity=NewSpeed;
            for(auto* V:C.Vehicles)V->GetRailroadVehicleMovementComponent()->SetForwardSpeed(NewSpeed);
        }
    }
    if(Distance>(Auto?3.f:10.f)||C.SpeedCmS<-.95f||(!Auto&&!Command)){
        if(Distance>120.f&&L->HeldAuto==Lead)L->HeldAuto=nullptr;
        if(FMath::Abs(Distance)<=10.f&&FMath::Abs(C.SpeedCmS)<1.f)
            L->SetMessage(SR::L(TEXT("列车已就位，可手动发射"),TEXT("Train in position. Ready for manual launch.")));
        else L->SetMessage(SR::L(TEXT("将列车沿入口轨驶入并停稳"),TEXT("Drive to the stop on the entry rail.")));
        return;
    }
    if(Auto&&FMath::Abs(C.SpeedCmS)>8.f&&Distance>0.f)return;
    for(auto* V:C.Vehicles)if(V->GetTrackPosition().Track.Get()!=Road)return;
    if(C.LengthCm>8001.f||C.Lead!=Lead)return;
    if(T->IsDocked())return;
    if(Auto)L->HeldAuto=Lead;
    HoldStill(C);
    if(!FSkyRailTransfer::Prepare(T,Err))return;
    if(FMath::Abs(Distance)>1.f){
        if(!FSkyRailTransfer::Move(T,FRailroadTrackPosition(Road,8000,1),false,INDEX_NONE,Err)){
            L->SetMessage(Err);return;
        }
    }
    if(!L->Running()||Now<L->NextSurvey)return;
    Marker* Next=nullptr;
    bool Automatic=false;
    const int Index=Auto?NextStop(T,L->Identifier(),Next,&Automatic):INDEX_NONE;
    if(Auto&&Index==INDEX_NONE){
        L->SetMessage(SR::L(TEXT("请检查时刻表中的发射站和下一站"),TEXT("Check the launch stop and its next stop")));return;
    }
    SkyRailPlan::Flight F;
    Terminal* R=nullptr;
    if(Automatic){
        R=SkyRailRouting::ExitFor(L,Lead,Next,F,Err);
        if(!R){L->SetMessage(Err);L->NextSurvey=Now+2.;return;}
    }else{
        R=L->OverrideFor(Lead);
        if(!IsValid(R))R=L->DefaultReceiver;
        // A single receiver on the target graph can be inferred. With several,
        // respect an explicit selection instead of guessing the player's line.
        if(!IsValid(R)&&Next){
            for(auto& Weak:Runtime->Towers){
                auto* Candidate=Weak.Get();
                if(!Candidate||Candidate->IsLauncher()||Candidate->Graph()!=Next->GetTrackGraphID())continue;
                if(R){R=nullptr;break;}
                R=Candidate;
            }
        }
        if(!IsValid(R)||R->IsLauncher()||!R->Ready()||R->GetIsDismantled()){
            L->SetMessage(SR::L(TEXT("请指定目的地捕获站"),TEXT("Choose a receiving station")));return;
        }
        if(Auto&&Next->GetTrackGraphID()!=R->Graph()){
            L->SetMessage(SR::L(TEXT("下一站与捕获站不在同一铁路网"),TEXT("The next stop is on a different rail network")));return;
        }
        if(!R->Running()){
            L->SetMessage(SR::L(TEXT("捕获站暂停或断电"),TEXT("Receiver paused or offline")));return;
        }
        if(!Survey(L,R,T,F,Err)){
            L->SetMessage(Err);
            L->NextSurvey=Now+5.;
            return;
        }
    }
    FSkyRailTrip& Trip=Trips.AddDefaulted_GetRef();
    Trip.Number=NextTrip++;Trip.From=L;Trip.To=R;Trip.Train=T;
    Trip.bAutomatic=Auto;Trip.Next=Next;Trip.NextIndex=Index;
    Trip.Gaps=C.CenterOffsetsCm;Trip.Name=T->GetTrainName().ToString();
    for(auto* V:C.Vehicles){Trip.Vehicles.Add(V);Trip.Models.Add(uint8(FSkyRailRide::Describe(V)));}
    Trip.Origin=SR::V(F.Path.Start);Trip.Destination=SR::V(F.Path.End);
    Trip.OriginYaw=F.Path.StartYaw;Trip.DestinationYaw=F.Path.EndYaw;
    Trip.Length=F.Path.Length;Trip.Nose=F.Path.Nose;Trip.Pitch=F.AimPitch;
    Trip.SlotMask=F.SlotMask;Trip.DirectMask=F.DirectMask;Trip.Queued=Now;
    auto& Cache=Runtime->Cache(Trip);
    Cache.Flight=F;Cache.LastSurvey=Now;
    L->bManualLaunch=false;
    L->SetMessage({});
    ForceNetUpdate();
    UE_LOG(LogSkyRail,Log,TEXT("Queued #%d %s -> %s cars=%d auto=%d next=%d"),Trip.Number,*L->Title(),*R->Title(),C.Vehicles.Num(),Auto,Index);
}

void ASkyRailNetwork::Dispatch(double Now,float Delta)
{
    using namespace SkyRailPlan;
    Dispatcher D;
    bool Changed=false;
    // Recover genuine references after loading. The locomotive can outlive
    // its train metadata when the native subsystem rebuilds a consist.
    for(int i=Trips.Num()-1;i>=0;i--){
        auto& T=Trips[i];
        auto* V=T.Vehicles.IsEmpty()?nullptr:T.Vehicles[0].Get();
        if(IsValid(V)&&IsValid(V->GetTrain())&&V->GetTrain()!=T.Train)T.Train=V->GetTrain();
        auto* L=T.From.Get();auto* R=T.To.Get();
        if(!IsValid(V)||!IsValid(R)||R->GetIsDismantled()){
            UE_LOG(LogSkyRail,Warning,TEXT("Removed invalid trip %d (vehicle or receiver removed)"),T.Number);
            Trips.RemoveAt(i);Changed=true;continue;
        }
        auto& State=Runtime->Cache(T);
        Job J=SR::Job(T,State.Flight);
        if(J.State<=Phase::Reserved){
            bool Cancel=!IsValid(L)||L->GetIsDismantled()||!IsValid(L->Road)||V->GetTrackPosition().Track.Get()!=L->Road;
            if(!Cancel){
                auto* Selected=L->OverrideFor(V);
                if(!Selected)Selected=L->DefaultReceiver;
                if(Selected&&Selected!=R)Cancel=true;
                if(T.bAutomatic){
                    Marker* Next=nullptr;
                    int32 Index=NextStop(T.Train,L->Identifier(),Next);
                    if(Index==INDEX_NONE||Next!=T.Next||R->Graph()!=Next->GetTrackGraphID())Cancel=true;
                    else T.NextIndex=Index;
                }
            }
            if(Cancel||T.bAborted){
                if(IsValid(L)){
                    if(!T.bAborted)L->SetMessage(SR::L(TEXT("已取消发射预约"),TEXT("Launch reservation cancelled")));
                    L->NextSurvey=Now+.5;
                }
                if(!IsValid(L)||!IsValid(L->Road)||V->GetTrackPosition().Track.Get()!=L->Road||
                   (J.Alpha(Now)<=0.&&T.FoldUntil<=Now)){
                    Trips.RemoveAt(i);Changed=true;continue;
                }
                T.bAborted=true;
            }
            if(IsValid(T.Train)){
                FSkyRailConsist C;FString Problem;
                if(!FSkyRailTransfer::Inspect(T.Train,C,Problem)||C.Vehicles.Num()!=T.Vehicles.Num()||
                    FMath::Abs(V->GetTrackPosition().Offset-8000.f)>30.f){
                    Trips.RemoveAt(i);Changed=true;continue;
                }
                if(J.State==Phase::Reserved||T.FoldUntil>Now)HoldStill(C);
            }
            J.Enabled=!T.bAborted&&T.FoldUntil<=Now&&IsValid(T.Train)&&L->Running()&&R->Running()&&L->Ready()&&R->Ready();
            for(int B=0;B<R->Bays.Num();B++)if(IsValid(R->Bays[B])&&R->Bays[B]->IsOccupied())J.SlotMask&=~(1<<B);
        }
        D.Jobs.push_back(J);
    }
    D.Tick(Now);
    for(auto& T:Trips){
        auto* J=D.Find(T.Number);
        if(!J||J->State!=Phase::Reserved||!J->Enabled||J->Alpha(Now)<1.)continue;
        auto* L=T.From.Get();auto* R=T.To.Get();
        if(!R->Bays.IsValidIndex(J->Slot)||!IsValid(R->Bays[J->Slot]))continue;
        FString Err;
        auto& Cache=Runtime->Cache(T);
        if(Now-Cache.LastSurvey>6.){
            SkyRailPlan::Flight Fresh;
            if(!Survey(L,R,T.Train,Fresh,Err)||!(Fresh.SlotMask&(1<<J->Slot))||FMath::Abs(Fresh.AimPitch-T.Pitch)>.01){
                L->SetMessage(Err);
                L->NextSurvey=Now+1.;
                D.Cancel(T.Number);
                continue;
            }
            T.DirectMask=J->DirectMask=Fresh.DirectMask;
            Cache.LastSurvey=Now;
        }
        const FRailroadTrackPosition Berth(R->Bays[J->Slot],8000.f,1);
        if(!FSkyRailTransfer::CanPlace(T.Train,Berth,Err)){
            L->SetMessage(Err);
            J->State=Phase::Waiting;J->Slot=-1;continue;
        }
        if(!D.Launch(T.Number,Now))continue;
        T.FieldSeed=1+int32(FGuid::NewGuid().A%0x7ffffffeu);
        L->HeldAuto=nullptr;
        L->SetMessage({});
        UE_LOG(LogSkyRail,Log,TEXT("Airborne #%d berth=%d at %.3f arrival %.3f"),T.Number,J->Slot,Now,J->Arrival);
    }
    // Hold the native entry signal until the moving deck is level again.
    // The destination berth is already reserved. The visible train follows
    // the flight independently of which rail owns its native block.
    for(auto& T:Trips){
        auto* J=D.Find(T.Number);
        if(!J||J->State<Phase::Flying||J->State>=Phase::Departing||
           Now<J->LaunchedAt+J->TailTime+ResetTime||!IsValid(T.From)||!IsValid(T.Train))continue;
        auto* L=T.From.Get();auto* R=T.To.Get();
        auto* Lead=T.Vehicles[0].Get();
        if(!IsValid(L->Road)||Lead->GetTrackPosition().Track.Get()!=L->Road)continue;
        if(!R->Bays.IsValidIndex(J->Slot)||!IsValid(R->Bays[J->Slot]))continue;
        FString Err;
        if(!FSkyRailTransfer::Move(T.Train,FRailroadTrackPosition(R->Bays[J->Slot],8000.f,1),false,INDEX_NONE,Err)){
            L->SetMessage(Err);
            continue;
        }
        UE_LOG(LogSkyRail,Log,TEXT("Deck reset #%d at %.3f"),T.Number,Now);
    }
    // Source, berth, and outfeed are independent. Check the physical exit
    // before reserving descent and again at physical handoff.
    for(auto& Weak:Runtime->Towers){
        auto* S=Weak.Get();if(!S)continue;
        const auto Key=SR::Id(S);
        bool Active=!D.CanRemove(Key,Now);
        if(S->bInUse!=Active){S->bInUse=Active;S->ForceNetUpdate();}
        if(S->IsLauncher())continue;
        FString Err;
        auto Id=D.Next(Key,Now);
        auto* Next=Id?Trips.FindByPredicate([Id](const auto& T){return Id==uint64(T.Number);}):nullptr;
        bool Clear=!D.ExitBusy(Key)&&ReadyToExit(S,Next?Next->Train.Get():nullptr,Err);
        if(S->bClearExit!=Clear){S->bClearExit=Clear;S->ForceNetUpdate();}
        if(Next&&!Clear&&!Err.IsEmpty())S->SetMessage(Err);
        if(Clear&&!S->Message.IsEmpty())S->SetMessage({});
        if(Next&&Clear&&S->Running()&&D.TryRelease(Key,Now,true)){
            S->bClearExit=false;
            UE_LOG(LogSkyRail,Log,TEXT("Descent #%d at %.3f direct=%d"),Next->Number,Now,D.Find(Id)->Direct);
        }
    }
    for(int i=Trips.Num()-1;i>=0;i--){
        auto& T=Trips[i];
        auto* J=D.Find(T.Number);
        if(!J){Trips.RemoveAt(i);Changed=true;continue;}
        Terminal* R=T.To;
        if(J->State==Phase::Releasing&&J->ReleaseAt+ReleaseTime<=Now&&R->Ready()&&IsValid(T.Train)){
            FString Err;
            if(!ReadyToExit(R,T.Train,Err)){R->SetMessage(Err);continue;}
            int32 Resume=ResumeIndex(T);
            if(!FSkyRailTransfer::Move(T.Train,FRailroadTrackPosition(R->Road,8000,1),Resume!=INDEX_NONE,Resume,Err)){
                R->SetMessage(Err);continue;
            }
            D.TouchDown(T.Number,Now);
            if(T.bAutomatic&&Resume==INDEX_NONE)
                R->SetMessage(SR::L(TEXT("已安全落轨，请重新指定下一站"),TEXT("Landed. Select a new destination stop.")));
            else R->SetMessage({});
            UE_LOG(LogSkyRail,Log,TEXT("Landed #%d at %.3f graph=%d stop=%d AI=%d"),T.Number,Now,R->Graph(),Resume,T.Train->IsSelfDrivingEnabled());
        }
        if(J->State==Phase::Departing&&IsValid(R->Road)&&!R->Road->IsOccupied()){
            UE_LOG(LogSkyRail,Log,TEXT("Exit clear #%d at %.3f"),T.Number,Now);
            Trips.RemoveAt(i);Changed=true;continue;
        }
        if(T.Phase==uint8(Phase::Reserved)&&J->State==Phase::Waiting){
            const double Alpha=FMath::Clamp((Now-T.Granted)/PrepTime,0.,1.);
            T.FoldUntil=Now+Alpha*ResetTime;
        }
        if(T.Phase!=uint8(J->State)||T.Berth!=J->Slot){
            UE_LOG(LogSkyRail,Log,TEXT("Trip #%d phase=%d bay=%d t=%.3f"),T.Number,int(J->State),J->Slot,Now);
            Changed=true;
        }
        SR::Copy(T,*J);
    }
    if(Changed)ForceNetUpdate();
}
