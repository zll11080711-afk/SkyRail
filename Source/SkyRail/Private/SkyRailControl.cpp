#include "SkyRailControl.h"
#include "SkyRailNetwork.h"
#include "SkyRailCommon.h"
#include "SkyRailTerminal.h"
#include "SkyRailPanel.h"
#include "SkyRailClearance.h"
#include "SkyRailTransfer.h"
#include "FGPlayerController.h"
#include "FGCharacterPlayer.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGTrain.h"
#include "FGLocomotive.h"
#include "FGTrainStationIdentifier.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Net/UnrealNetwork.h"

USkyRailInstance::USkyRailInstance()
{
    bRootModule=true;
    RemoteCallObjects.Add(USkyRailControl::StaticClass());
}
void USkyRailControl::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps)const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(USkyRailControl,bReady);
}

namespace SRControl
{
using Terminal=ASkyRailTerminal;
using Car=AFGRailroadVehicle;
using Station=AFGTrainStationIdentifier;
using Command=ESkyRailCommand;
using SR::L;

FString Stage(uint8 Code)
{
    using SkyRailPlan::Phase;
    switch(Phase(Code)){
        case Phase::Waiting:return L(TEXT("等待空泊位"),TEXT("Awaiting berth"));
        case Phase::Reserved:return L(TEXT("已预约 · 准备弹射"),TEXT("Reserved · preparing"));
        case Phase::Flying:return L(TEXT("飞行中"),TEXT("In flight"));
        case Phase::Capturing:return L(TEXT("重力捕获"),TEXT("Capturing"));
        case Phase::Hovering:return L(TEXT("悬停待放行"),TEXT("Holding"));
        case Phase::Releasing:return L(TEXT("下降对轨"),TEXT("Descending"));
        case Phase::Departing:return L(TEXT("正在驶离"),TEXT("Departing"));
    }
    return FString();
}
Car* Engine(AFGTrain* T)
{
    if(!IsValid(T))return nullptr;
    if(auto* Front=Cast<AFGLocomotive>(T->GetFirstVehicle()))return Front;
    return Cast<AFGLocomotive>(T->GetLastVehicle());
}
void Note(Terminal* S,const FString& Value)
{
    if(!IsValid(S))return;
    S->ActionResult=Value;
    S->FeedbackUntil=S->GetWorld()->GetTimeSeconds()+4.;
}
bool IsTerminal(Terminal* S,bool Launch)
{
    return IsValid(S)&&!S->GetIsDismantled()&&S->IsLauncher()==Launch;
}
FString Execute(Terminal* S,Command Cmd,AActor* Subject,AActor* Choice,const FString& Text)
{
    if(!IsValid(S)||!S->HasAuthority()||S->GetIsDismantled())return {};
    auto* Carriage=Cast<Car>(Subject);
    auto* R=Cast<Terminal>(Choice);
    const auto Wrong=L(TEXT("所选列车或站点已不可用"),TEXT("This train or station is no longer available"));
    if(Choice&&!IsTerminal(R,false))return Wrong;
    if(Cmd==Command::Rename){
        const auto Name=Text.TrimStartAndEnd().Left(45);
        if(Name.IsEmpty())return L(TEXT("请输入站名"),TEXT("Enter a station name"));
        if(Name!=S->Title()&&S->IsLauncher()){
            auto* Rail=AFGRailroadSubsystem::Get(S->GetWorld());
            if(Rail&&!Rail->IsStationNameAvailable(Name))return L(TEXT("此站名已使用"),TEXT("Station name in use"));
        }
        S->SetStationLabel(Name);
    }
    else if(Cmd==Command::Pause||Cmd==Command::Resume){
        S->bPaused=Cmd==Command::Pause;
        if(S->bPaused)S->bManualLaunch=false;
    }
    else if(!S->IsLauncher())return Wrong;
    else if(Cmd==Command::SetDefault) S->DefaultReceiver=R;
    else if(Cmd==Command::SetOverride||Cmd==Command::ClearOverride||Cmd==Command::Launch){
        if(!IsValid(Carriage)||!IsValid(Carriage->GetTrain())||Engine(Carriage->GetTrain())!=Carriage||
            (Carriage!=S->OnDeck&&S->Graph()!=Carriage->GetTrackGraphID()))return Wrong;
        if(Cmd==Command::Launch){
            if(!R||!R->Running()||!S->Running()||S->bInUse||S->OnDeck!=Carriage)
                return L(TEXT("请检查供电、列车位置和目的地"),TEXT("Check power, train position and destination"));
            if(S->OverrideFor(Carriage)!=R&&S->DefaultReceiver!=R)S->SetOverride(Carriage,R);
            S->bManualLaunch=true;
        }else S->SetOverride(Carriage,Cmd==Command::ClearOverride?nullptr:R);
    }else return {};
    S->NextSurvey=0.;S->ForceNetUpdate();
    return Cmd==Command::Launch?L(TEXT("已提交发射请求"),TEXT("Launch requested")):
        L(TEXT("设置已保存"),TEXT("Settings saved"));
}
FString Route(Terminal* S,Car* Lead,Terminal* There,Station* Unload,Terminal* Back,Terminal* Home,Station* Load)
{
    const auto Wrong=L(TEXT("请检查两端轨网、停靠点和列车"),TEXT("Check both rail networks, stops and train"));
    if(!IsTerminal(S,true)||!S->HasAuthority()||!IsTerminal(There,false)||!IsTerminal(Back,true)||
        !IsTerminal(Home,false)||!IsValid(Lead)||!IsValid(Lead->GetTrain())||!IsValid(Load)||!IsValid(Unload)||
        !IsValid(S->Identifier())||!IsValid(Back->Identifier())||S==Back||Load==Unload||Home==There||
        S->bInUse||S->OnDeck!=Lead||!IsValid(Load->GetStation())||!IsValid(Unload->GetStation()))return Wrong;
    auto* T=Lead->GetTrain();
    if(S->Graph()!=Home->Graph()||Home->Graph()!=Load->GetTrackGraphID()||S->Graph()!=T->GetTrackGraphID()||
       There->Graph()!=Back->Graph()||There->Graph()!=Unload->GetTrackGraphID()||
       Load->GetStation()->IsA<ASkyRailDock>()||Unload->GetStation()->IsA<ASkyRailDock>())return Wrong;
    FSkyRailConsist C; FString Why;
    if(!FSkyRailTransfer::Inspect(T,C,Why)||C.Lead!=Lead||T->IsDocked()||FMath::Abs(C.SpeedCmS)>2.f)
        return L(TEXT("请先将整列车停在发射器上"),TEXT("Stop the complete train on the launcher first"));
    for(auto* V:C.Vehicles)if(V->GetTrackPosition().Track.Get()!=S->Road)return Wrong;
    auto* Map=T->HasTimeTable()?T->GetTimeTable():T->NewTimeTable();
    if(!IsValid(Map))return Wrong;
    TArray<FTimeTableStop> Stops;
    for(auto* ID:{Load,S->Identifier(),Unload,Back->Identifier()}){
        FTimeTableStop& Stop=Stops.AddDefaulted_GetRef();
        Stop.Station=ID;
    }
    if(!Map->SetStops(Stops))return Wrong;
    S->SetOverride(Lead,There);Back->SetOverride(Lead,Home);
    Map->SetCurrentStop(1);Map->ForceNetUpdate();
    S->HeldAuto=Lead;
    S->NextSurvey=0;
    S->SetMessage({});
    if(T->IsSelfDrivingEnabled())T->SetSelfDrivingEnabled(false);
    return L(TEXT("往返已启用 · 先送达卸货站"),TEXT("Round trip enabled · delivering to the unloading stop"));
}

struct FConsole
{
    TWeakObjectPtr<Terminal> Site;
    TWeakObjectPtr<USkyRailControl> Controller;
    TWeakObjectPtr<Terminal> LastReceiver;
    TWeakObjectPtr<Car> LastLead;
    double CheckAfter=-1.;
    bool bClear=false;
    double Duration=0;
    FString Reason;

    FSkyRailPanelData Read()
    {
        FSkyRailPanelData D;
        auto* S=Site.Get();if(!S)return D;
        auto* W=S->GetWorld();
        auto* Rail=AFGRailroadSubsystem::Get(W);
        auto* N=ASkyRailNetwork::Get(W);
        auto* Current=S->OnDeck.Get();
        if(!IsValid(Current))Current=nullptr;
        D.Name=S->Title();D.bLauncher=S->IsLauncher();D.bPaused=S->bPaused||S->IsProductionPaused();
        D.bPowered=S->HasPower();
        D.Power=FString::Printf(TEXT("%.0f MW"),S->MW());
        D.bExitClear=S->bClearExit;
        D.Exit=S->bClearExit?L(TEXT("可以放行"),TEXT("Clear")):L(TEXT("等待出口空闲"),TEXT("Waiting for exit"));
        D.Status=S->Message;
        D.TrackGraph=S->Graph();
        D.CurrentTrain=Current;
        D.DefaultReceiver=S->DefaultReceiver;
        D.Slots.SetNum(4);
        const double Now=W->GetTimeSeconds();
        if(S->FeedbackUntil>Now)D.Feedback=S->ActionResult;
        D.bPreviewing=S->PreviewUntil>Now;
        TSet<Station*> Special;
        for(TActorIterator<Terminal> I(W);I;++I){
            Terminal* Other=*I;
            if(Other->GetIsDismantled())continue;
            if(IsValid(Other->Identifier()))Special.Add(Other->Identifier());
            if(Other==S)continue;
            FSkyRailOption Opt;
            Opt.Actor=Other;Opt.Name=Other->Title();Opt.TrackGraph=Other->Graph();
            double Metres=FVector::Distance(Other->GetActorLocation(),S->GetActorLocation())*.01;
            Opt.Detail=FString::Printf(TEXT("%.0f m%s"),Metres,Other->Running()?TEXT(""):*L(TEXT(" · 离线"),TEXT(" · Offline")));
            if(Other->IsLauncher()){D.Launchers.Add(Opt);continue;}
            if(Metres>=200.)D.Receivers.Add(Opt);
            if(Opt.TrackGraph==D.TrackGraph)D.HomeReceivers.Add(Opt);
        }
        if(D.bLauncher&&Rail){
            TArray<Station*> List;
            Rail->GetAllTrainStations(List);
            for(Station* Stop:List){
                if(!IsValid(Stop)||Special.Contains(Stop))continue;
                FSkyRailOption Opt;
                Opt.Actor=Stop;Opt.Name=Stop->GetStationName().ToString();Opt.TrackGraph=Stop->GetTrackGraphID();
                D.RemoteStations.Add(Opt);if(Opt.TrackGraph==D.TrackGraph)D.LocalStations.Add(Opt);
            }
            auto Row=[&](Car* Lead){
                if(!IsValid(Lead)||!IsValid(Lead->GetTrain()))return;
                FSkyRailOption Opt;
                Opt.Actor=Lead;Opt.Name=Lead->GetTrain()->GetTrainName().ToString();
                Opt.Destination=S->OverrideFor(Lead);
                if(Lead==Current)Opt.Detail=L(TEXT("本站列车"),TEXT("At this launcher"));
                else if(Opt.Destination)Opt.Detail=CastChecked<Terminal>(Opt.Destination)->Title();
                D.Trains.Add(Opt);
            };
            if(Current)Row(Current);
            TArray<AFGTrain*> Trains;
            if(D.TrackGraph!=INDEX_NONE)Rail->GetTrains(D.TrackGraph,Trains);
            for(auto* T:Trains){auto* Lead=Engine(T);if(Lead!=Current)Row(Lead);}
        }
        Terminal* Target=S->OverrideFor(Current);
        if(!IsValid(Target))Target=S->DefaultReceiver;
        bool Busy=false;
        if(N)for(const auto& J:N->Trips){
            const bool AtSource=D.bLauncher&&J.From==S;
            if(J.To!=(D.bLauncher?Target:S)&&!AtSource)continue;
            if(J.Phase==0)++D.Waiting;
            else if(J.Phase<6)++D.Inbound;
            if(J.Berth>=0&&J.Berth<4&&!D.bLauncher){
                auto& Row=D.Slots[J.Berth];
                Row.Actor=J.Vehicles.IsEmpty()?nullptr:J.Vehicles[0].Get();
                Row.Name=J.Name;Row.Detail=Stage(J.Phase);
            }
            if(AtSource&&!J.Vehicles.IsEmpty()&&J.Vehicles[0]==Current){
                D.Status=Stage(J.Phase);Busy=true;
                if(!IsValid(Target)&&IsValid(J.To))D.Status+=TEXT("  →  ")+J.To->Title();
            }
        }
        if(D.Status.IsEmpty()){
            if(D.bPaused)D.Status=L(TEXT("已暂停新任务"),TEXT("New departures paused"));
            else if(D.bLauncher)D.Status=Current?L(TEXT("已检测到列车"),TEXT("Train on deck")):
                L(TEXT("等待列车进站"),TEXT("Waiting for a train"));
            else D.Status=D.Inbound?L(TEXT("捕获区工作中"),TEXT("Capture field active")):
                L(TEXT("等待来车"),TEXT("Standing by"));
        }
        if(D.bLauncher){
            if(IsValid(Target)){
                if(Now>CheckAfter||LastReceiver!=Target||LastLead.Get()!=Current){
                    SkyRailPlan::Flight F;
                    bClear=ASkyRailNetwork::Survey(S,Target,Current?Current->GetTrain():nullptr,F,Reason);
                    Duration=F.Duration;
                    CheckAfter=Now+4.;LastReceiver=Target;LastLead=Current;
                }
                D.bClear=bClear;D.Clearance=bClear?L(TEXT("航路畅通"),TEXT("Clear")):L(TEXT("航路受阻"),TEXT("Blocked"));
                if(!bClear&&!Reason.IsEmpty())D.Status=Reason;
                if(bClear)D.ETA=FString::Printf(TEXT("%.1f s"),Duration);
                D.bCanLaunch=Current&&!Busy&&!S->bInUse&&Target->Running()&&IsValid(Current->GetTrain())&&
                    Current->GetTrackPosition().Offset>=7990.f&&!Current->IsDerailed();
            }else D.Clearance=L(TEXT("自动选路"),TEXT("Auto route"));
        }
        return D;
    }
};
}

void ASkyRailTerminal::OpenConsole(AFGCharacterPlayer* Player)
{
    using namespace SRControl;
    if(!IsValid(Player)||!Player->IsLocallyControlled())return;
    AFGPlayerController* PC=Cast<AFGPlayerController>(Player->GetController());
    if(!PC)return;
    TSharedRef<FConsole> C=MakeShared<FConsole>();
    C->Site=this;
    C->Controller=PC->GetRemoteCallObjectOfClass<USkyRailControl>();
    FSkyRailPanel::Open(PC,this,[C](){return C->Read();},
        [C](Command Cmd,AActor* Subject,AActor* Choice,const FString& Text){
            auto* S=C->Site.Get();if(!S)return;
            C->CheckAfter=0;
            if(Cmd==Command::Preview){
                SkyRailPlan::Flight F;FString Msg;
                double Now=S->GetWorld()->GetTimeSeconds();
                if(S->PreviewUntil>Now){
                    FSkyRailClearance::Preview(S->GetWorld(),F,false,0);
                    S->PreviewUntil=-1;return;
                }
                auto* R=Cast<Terminal>(Choice);
                bool Clear=ASkyRailNetwork::Survey(S,R,IsValid(S->OnDeck)?S->OnDeck->GetTrain():nullptr,F,Msg);
                FSkyRailClearance::Preview(S->GetWorld(),F,Clear,10.f);
                S->PreviewUntil=Now+10.f;
                if(!Clear)Note(S,Msg);
                return;
            }
            if(S->HasAuthority())Note(S,Execute(S,Cmd,Subject,Choice,Text));
            else if(auto* Control=C->Controller.Get())Control->ServerAction(S,uint8(Cmd),Subject,Choice,Text);
            else Note(S,L(TEXT("等待服务器建立连接"),TEXT("Waiting for the server")));
        },
        [C](AActor* V,AActor* To,AActor* Far,AActor* Return,AActor* R,AActor* Local){
            auto* S=C->Site.Get();if(!S)return;
            Car* Lead=Cast<Car>(V);
            Terminal* There=Cast<Terminal>(To);Station* Unload=Cast<Station>(Far);
            Terminal* Back=Cast<Terminal>(Return);Terminal* Home=Cast<Terminal>(R);
            Station* Load=Cast<Station>(Local);
            C->CheckAfter=0;
            if(S->HasAuthority())Note(S,Route(S,Lead,There,Unload,Back,Home,Load));
            else if(auto* Control=C->Controller.Get())Control->ServerRoute(S,Lead,There,Unload,Back,Home,Load);
        });
}
void USkyRailControl::ClientNote_Implementation(ASkyRailTerminal* S,const FString& Text)
{
    SRControl::Note(S,Text);
}
void USkyRailControl::ServerAction_Implementation(ASkyRailTerminal* S,uint8 Action,AActor* Subject,AActor* Choice,const FString& Text)
{
    if(!IsValid(S)||S->GetWorld()!=GetWorld()||Action>=uint8(ESkyRailCommand::Preview))return;
    ClientNote(S,SRControl::Execute(S,ESkyRailCommand(Action),Subject,Choice,Text.Left(64)));
}
void USkyRailControl::ServerRoute_Implementation(ASkyRailTerminal* S,AFGRailroadVehicle* Lead,ASkyRailTerminal* There,
    AFGTrainStationIdentifier* Unload,ASkyRailTerminal* Back,ASkyRailTerminal* Home,AFGTrainStationIdentifier* Load)
{
    if(!IsValid(S)||S->GetWorld()!=GetWorld())return;
    ClientNote(S,SRControl::Route(S,Lead,There,Unload,Back,Home,Load));
}
