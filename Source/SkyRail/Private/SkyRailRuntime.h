#pragma once
#include "SkyRailNetwork.h"
#include "SkyRailTerminal.h"
#include "SkyRailPlan.h"
#include "SkyRailEffects.h"
#include "SkyRailRide.h"
#include "FGTrain.h"
#include "FGRailroadVehicle.h"

namespace SR
{
inline SkyRailPlan::Vec V(FVector X){return {X.X,X.Y,X.Z};}
inline FVector V(SkyRailPlan::Vec X){return {X.X,X.Y,X.Z};}
inline SkyRailPlan::Id Id(AActor* A){return IsValid(A)?uint64(A->GetUniqueID())+1:0;}
inline SkyRailPlan::Route Route(const FSkyRailTrip& Trip)
{
    SkyRailPlan::Route Result{V(Trip.Origin),V(Trip.Destination),Trip.OriginYaw,Trip.DestinationYaw,
        Trip.Length,3200.,Trip.Nose,Trip.Pitch};
    for(float Centre:Trip.Gaps) Result.AddCar(Centre);
    return Result;
}
inline SkyRailPlan::Job Job(const FSkyRailTrip& T,const SkyRailPlan::Flight& F)
{
    SkyRailPlan::Job J;
    J.Train=T.Number;J.Launcher=Id(T.From);J.Receiver=Id(T.To);
    J.QueuedAt=T.Queued;J.GrantedAt=T.Granted;J.LaunchedAt=T.Started;
    J.Arrival=T.Arrives;J.ReleaseAt=T.Release;
    J.FlightTime=F.Duration;J.TailTime=F.TailClear;J.Guard=F.ApproachTime;
    J.ApproachMask=F.ApproachMask;J.SlotMask=T.SlotMask;J.Slot=T.Berth;
    J.DirectMask=T.DirectMask;J.Direct=T.bDirect;
    J.State=static_cast<SkyRailPlan::Phase>(T.Phase);
    return J;
}
inline void Copy(FSkyRailTrip& T,const SkyRailPlan::Job& J)
{
    T.Phase=uint8(J.State);T.Berth=J.Slot;
    T.bDirect=J.Direct;
    T.Queued=J.QueuedAt;T.Granted=J.GrantedAt;T.Started=J.LaunchedAt;
    T.Arrives=J.Arrival;T.Release=J.ReleaseAt;
}
struct FPresentation
{
    SkyRailPlan::Flight Flight;
    FSkyRailRide Ride;
    FSkyRailEffects FX;
    TArray<FTransform> Poses;
    double LastSurvey=-1.;
};
}
struct FSkyRailRuntime
{
    TArray<TWeakObjectPtr<ASkyRailTerminal>> Towers;
    TMap<int32,TUniquePtr<SR::FPresentation>> State;
    TMap<TWeakObjectPtr<ASkyRailTerminal>,SkyRailPlan::Grip> Grips;
    TMap<TWeakObjectPtr<ASkyRailTerminal>,TUniquePtr<FSkyRailField>> Fields;
    TSet<TWeakObjectPtr<ASkyRailTerminal>> LastActive;
    double NextRefresh=-1.;
    SR::FPresentation& Cache(const FSkyRailTrip& T)
    {
        auto& P=State.FindOrAdd(T.Number);
        if(!P){
            P=MakeUnique<SR::FPresentation>();
            SkyRailPlan::Build(SR::Route(T),P->Flight);
        }
        return *P;
    }
};
