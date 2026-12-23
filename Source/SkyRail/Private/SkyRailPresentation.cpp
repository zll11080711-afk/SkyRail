#include "SkyRailRuntime.h"
#include "SkyRailCommon.h"

void ASkyRailNetwork::Render(double Now,float Delta)
{
    using namespace SkyRailPlan;
    TSet<TWeakObjectPtr<ASkyRailTerminal>> Active;
    TSet<int32> Kept;
    TMap<TWeakObjectPtr<ASkyRailTerminal>,Grip> Reach;
    for(const auto& T:Trips){
        Kept.Add(T.Number);
        auto& State=Runtime->Cache(T);
        auto& F=State.Flight;
        auto J=SR::Job(T,F);
        const bool bFolding=J.State==Phase::Waiting&&T.FoldUntil>Now;
        if(bFolding){
            J.State=Phase::Reserved;
            J.GrantedAt=Now-PrepTime*FMath::Clamp((T.FoldUntil-Now)/ResetTime,0.,1.);
        }
        const bool bCanAim=J.State>=Phase::Reserved&&J.Alpha(Now)>0.;
        if(bCanAim&&IsValid(T.From)){
            const auto M=F.Mechanism(J.Alpha(Now));
            double Wave=0.;
            if(J.State>=Phase::Flying&&Now-J.LaunchedAt<F.TailClear){
                const double X=F.Travel(Now-J.LaunchedAt)+F.Path.HeadX+F.Path.Nose;
                Wave=1.+(X-RingFirstX)*(RingCount-1)/(RingLastX-RingFirstX);
            }
            T.From->Animate(M.Yaw,M.Pitch,M.Extension,Wave,M.Lift);
            Active.Add(T.From.Get());
        }
        if(J.State>=Phase::Flying&&J.State<Phase::Departing&&IsValid(T.To)){
            auto Key=TWeakObjectPtr<ASkyRailTerminal>(T.To.Get());
            auto& G=Reach.FindOrAdd(Key);
            const double Lowering=J.State==Phase::Releasing ? Now-J.ReleaseAt : -1.;
            G.Include(Now-J.Arrival,F.AimYaw-F.Path.EndYaw,Lowering);
            G.Guide(F,J.Slot,Now-J.Arrival,J.Direct,Lowering);
            Runtime->Grips.FindOrAdd(Key);
            if(GetNetMode()!=NM_DedicatedServer&&F.Error==Failure::None&&
                Now>=J.Arrival-BrakeTime&&Now<J.Arrival+LevelEnd){
                auto& Sphere=Runtime->Fields.FindOrAdd(Key);
                if(!Sphere)Sphere=MakeUnique<FSkyRailField>();
                Sphere->Follow(SR::V(J.At(F,Now,-F.Path.Nose).Position),J.Arrival,T.FieldSeed);
            }
        }
        if(F.Error!=Failure::None||J.State==Phase::Waiting||J.State==Phase::Departing||
           (J.State==Phase::Reserved&&Now<J.GrantedAt)||T.Gaps.IsEmpty()||
           T.Gaps.Num()!=T.Models.Num()||T.Gaps.Num()!=T.Vehicles.Num()){
            State.Ride.End();State.FX.End();continue;
        }
        auto* Lead=T.Vehicles[0].Get();
        auto* Train=IsValid(Lead)?Lead->GetTrain():T.Train.Get();
        TArray<AFGRailroadVehicle*> Cars;
        Cars.Reserve(T.Vehicles.Num());
        for(const auto& V:T.Vehicles)Cars.Add(V.Get());
        if(!State.Ride.IsActive()){
            TArray<ESkyRailCarView> Models;
            for(auto Code:T.Models)Models.Add(ESkyRailCarView(Code));
            State.Ride.Begin(this,Train,Cars,Models);
        }else State.Ride.Bind(Train,Cars);
        State.Poses.Reset();
        for(float Offset:T.Gaps){
            const Pose P=J.At(F,Now,Offset);
            State.Poses.Emplace(FRotator(P.Pitch,P.Yaw,0),SR::V(P.Position));
        }
        double Shock=0.;
        if(J.State==Phase::Flying){
            const double X=F.Travel(Now-J.LaunchedAt)+F.Path.HeadX+F.Path.Nose;
            const double Excursion=.15+.72*FMath::Max(0.,1.-FMath::Abs(X-RingLastX)/11500.);
            Shock=Excursion*FMath::SmoothStep(0.,BrakeTime,J.Arrival-Now);
        }
        const float Align=J.State==Phase::Reserved ? float(J.Alpha(Now)) : J.State==Phase::Flying ? 1.f : 0.f;
        State.Ride.Update(State.Poses,Delta,float(Shock),Align);
        if(bFolding)State.FX.End();
        else if(GetNetMode()!=NM_DedicatedServer)State.FX.Update(this,J,F,Now,State.Poses);
    }
    for(auto Weak:Runtime->LastActive)if(!Active.Contains(Weak)&&Weak.IsValid())Weak->Animate(0,0,0,0,0);
    Runtime->LastActive=MoveTemp(Active);
    for(auto It=Runtime->Grips.CreateIterator();It;++It){
        auto* R=It.Key().Get();
        if(!R){Runtime->Fields.Remove(It.Key());It.RemoveCurrent();continue;}
        const Grip Goal=Reach.FindRef(It.Key());
        if(!(It.Value()==Goal)){
            R->Animate(0,0,0,0,0,&Goal);
            It.Value()=Goal;
        }
        const double Focus=Goal.Focus;
        if(GetNetMode()!=NM_DedicatedServer&&Focus>0.){
            auto& Sphere=Runtime->Fields.FindOrAdd(It.Key());
            if(!Sphere)Sphere=MakeUnique<FSkyRailField>();
            Sphere->Update(R,Goal,Now);
        }else Runtime->Fields.Remove(It.Key());
        if(Focus<=0.&&!Reach.Contains(It.Key()))It.RemoveCurrent();
    }
    for(auto I=Runtime->State.CreateIterator();I;++I)if(!Kept.Contains(I.Key()))I.RemoveCurrent();
}
