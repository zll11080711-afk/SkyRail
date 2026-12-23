#include "SkyRailPlan.h"
#include <algorithm>
#include <cmath>

namespace SkyRailPlan
{
namespace DispatchDetail
{
constexpr double Gap = 0.12; // small server tick margin
constexpr double Eps = 1.e-7;
constexpr double Slack = 0.32; // absorb a late server frame before the next booking
constexpr double EnterInner = DescentStart; // the overlapping levelling phase is no longer clear after this
constexpr double LeaveInner = ReleaseTime*0.85; // train is below the lower bay after this point
bool Overlap(double A, double B, double C, double D)
{
    return A < D+Gap && C < B+Gap;
}
bool Inbound(const Job& J)
{
    return J.State >= Phase::Reserved && J.State <= Phase::Capturing;
}
bool Occupies(const Job& J)
{
    return J.State >= Phase::Reserved && J.State <= Phase::Releasing;
}
bool UsingLauncher(const Job& J, double Now)
{
    return J.State == Phase::Reserved ||
           (J.State >= Phase::Flying && Now < J.LaunchedAt+J.TailTime+ResetTime);
}
int Lane(int Slot) { return 1 << (Slot & 1); }
int Mask(const Job& J) { return J.ApproachMask | Lane(J.Slot); }
void ReturnToQueue(Job& J)
{
    J.State = Phase::Waiting;
    J.Slot = -1;
    J.Arrival = J.LaunchedAt = J.GrantedAt = J.ReleaseAt = 0.0;
}
// Book the first compatible time. No stale queues or separately allocated
// reservations: the in-flight job itself owns the berth and approach window.
bool Window(const std::vector<Job>& All, const Job& NewJob, double& Arrival, int Slot)
{
    const int Protected = NewJob.ApproachMask | Lane(Slot);
    for (int Pass=0; Pass<=SlotCount; ++Pass)
    {
        // All trains in one pass compare against the same candidate.
        // An overlap with two parallel arrivals must not depend on list order.
        const double Previous = Arrival;
        for (const Job& Other : All)
        {
            if (Other.Receiver != NewJob.Receiver || Other.Train == NewJob.Train || !Occupies(Other))
                continue;
            if (Other.Slot == Slot) return false;
            // Opposite sides can approach together. A cross-over to a berth
            // on the far side reserves both reception corridors.
            if (Inbound(Other) && (Protected & Mask(Other)) &&
                Overlap(Previous-NewJob.Guard, Previous+CaptureTime,
                        Other.Arrival-Other.Guard, Other.Arrival+CaptureTime))
                Arrival = (std::max)(Arrival,Other.Arrival+CaptureTime+NewJob.Guard+Gap+Slack);
            if (Other.State == Phase::Releasing &&
                Overlap(Previous+EnterInner, Previous+CaptureTime,
                        Other.ReleaseAt, Other.ReleaseAt+LeaveInner))
                Arrival = (std::max)(Arrival,Other.ReleaseAt+LeaveInner+Gap+Slack-EnterInner);
        }
        if (Arrival == Previous) return true;
    }
    return false;
}
bool Earlier(double Left, Id A, double Right, Id B)
{
    return Left < Right || (Left == Right && A < B);
}

// Presentation only. Elapsed docking time survives a save/clock rebase.
// Each bay is a quarter-cycle apart, with one offset for the entire train.
double Hover(const Job& J,double Now)
{
    const auto Fade=[](double Seconds)
    {
        const double A=std::clamp(Seconds/0.9,0.0,1.0);
        return A*A*(3.0-2.0*A);
    };
    const double Age=Now-J.Arrival-CaptureTime;
    // Fade only the residual float. The moving cradle already descends
    // while the consist is still coming in from the side.
    const double Weight=Fade(Age)*(J.State==Phase::Releasing ? 1.0-Fade(Now-J.ReleaseAt) : 1.0);
    return 5.0*Weight*std::sin((Age/1.2+J.Slot)*1.5707963267948966);
}
} // namespace DispatchDetail

double Job::Alpha(double Now) const
{
    if (State == Phase::Waiting) return 0.0;
    if (State == Phase::Reserved)
        return Now >= GrantedAt + PrepTime ? 1.0 : std::clamp((Now-GrantedAt)/PrepTime,0.0,1.0);
    return std::clamp(1.0-(Now-LaunchedAt-TailTime)/ResetTime,0.0,1.0);
}

Pose Job::At(const Flight& F, double Now, double BehindHead) const
{
    switch (State)
    {
        case Phase::Waiting:
        case Phase::Reserved: return F.Aim(Alpha(Now),BehindHead);
        case Phase::Flying:
            // A rendered frame can cross the sphere before the phase
            // update arrives. Continue along the booked path on that frame.
            if(Now<Arrival || Slot<0) return F.Sample(Now-LaunchedAt,BehindHead);
            [[fallthrough]];
        case Phase::Capturing: return F.Capture(Now-Arrival,Slot,BehindHead);
        case Phase::Hovering:
        case Phase::Releasing:
        {
            if(Direct && State==Phase::Releasing)
                return F.Capture(DescentStart+Now-ReleaseAt,Slot,BehindHead,true);
            Pose Result=State==Phase::Hovering ? F.Capture(CaptureTime,Slot,BehindHead)
                                               : F.Release(Now-ReleaseAt,Slot,BehindHead);
            Result.Position.Z+=DispatchDetail::Hover(*this,Now);
            return Result;
        }
        case Phase::Departing: return F.Release(ReleaseTime,0,BehindHead);
    }
    return F.Aim(0.0,BehindHead);
}

const Job* Dispatcher::Find(Id Train) const
{
    for (const Job& J : Jobs) if (J.Train == Train) return &J;
    return nullptr;
}
Job* Dispatcher::Find(Id Train)
{
    for (Job& J : Jobs) if (J.Train == Train) return &J;
    return nullptr;
}
bool Dispatcher::Enqueue(Id Train, Id Launcher, Id Receiver, double Now, const Flight& F)
{
    if (Train == 0 || Launcher == 0 || Receiver == 0 || Launcher == Receiver ||
        !std::isfinite(Now) || F.Error != Failure::None || F.SlotMask == 0 ||
        F.ApproachMask == 0 || F.Duration <= 0.0 || Find(Train))
        return false;
    Job J;
    J.Train = Train;
    J.Launcher = Launcher;
    J.Receiver = Receiver;
    J.QueuedAt = Now;
    J.FlightTime = F.Duration;
    J.TailTime = F.TailClear;
    J.Guard = F.ApproachTime;
    J.ApproachMask = F.ApproachMask;
    J.SlotMask = F.SlotMask;
    J.DirectMask = F.DirectMask;
    Jobs.push_back(J);
    return true;
}
bool Dispatcher::Cancel(Id Train)
{
    for (auto It = Jobs.begin(); It != Jobs.end(); ++It)
        if (It->Train == Train && It->State <= Phase::Reserved)
        {
            Jobs.erase(It);
            return true;
        }
    return false;
}
void Dispatcher::Tick(double Now, const std::function<bool(Id)>& Powered)
{
    using namespace DispatchDetail;
    if (!std::isfinite(Now)) return;
    std::vector<Job*> Pending;
    for (Job& J : Jobs)
    {
        if (J.State == Phase::Flying && Now >= J.Arrival) J.State = Phase::Capturing;
        if (J.State == Phase::Capturing && Now >= J.Arrival+CaptureTime) J.State = Phase::Hovering;
        if (J.State > Phase::Reserved) continue; // no power or timeout check after take-off
        if (!J.Enabled || (Powered && (!Powered(J.Launcher) || !Powered(J.Receiver))))
        {
            if (J.State == Phase::Reserved) ReturnToQueue(J);
            continue;
        }
        if (J.State == Phase::Waiting && Now >= J.QueuedAt) Pending.push_back(&J);
    }
    std::sort(Pending.begin(), Pending.end(), [](const Job* A, const Job* B)
    {
        return Earlier(A->QueuedAt,A->Train,B->QueuedAt,B->Train);
    });
    for (Job* J : Pending)
    {
        if (LauncherBusy(J->Launcher,Now)) continue;
        const double Earliest = Now + PrepTime + J->FlightTime;
        double Best = 0.0;
        const int Preferred = J->ApproachMask == 2 ? 1 : 0;
        // Use same-side berths first. Prefer a lower berth within each lane.
        const int Order[SlotCount] = {Preferred,Preferred+2,1-Preferred,3-Preferred};
        for (int Slot : Order)
        {
            double ETA = Earliest;
            if ((J->SlotMask & (1 << Slot)) == 0 || !Window(Jobs,*J,ETA,Slot)) continue;
            if (Best != 0.0 && ETA >= Best) continue;
            Best = ETA;
            J->Slot = Slot;
            J->GrantedAt = Now + (ETA-Earliest);
            J->Arrival = ETA;
            J->State = Phase::Reserved;
            if (ETA == Earliest) break;
        }
    }
}
bool Dispatcher::Launch(Id Train, double Now)
{
    using namespace DispatchDetail;
    Job* J = Find(Train);
    if (!J || J->State != Phase::Reserved || !std::isfinite(Now) ||
        !J->Enabled || Now + Eps < J->GrantedAt+PrepTime) return false;
    // Late launch after a hitch may change the occupied time window.
    double Actual = Now+J->FlightTime;
    if (!Window(Jobs,*J,Actual,J->Slot) || Actual > Now+J->FlightTime+Eps)
    {
        ReturnToQueue(*J);
        return false;
    }
    J->LaunchedAt = Now;
    J->Arrival = Now + J->FlightTime;
    J->State = Phase::Flying;
    return true;
}
Id Dispatcher::Next(Id Receiver,double Now) const
{
    using namespace DispatchDetail;
    const Job* First = nullptr;
    // An older arrival always has priority, including one already committed
    // to a side bay. Never pull a train back out midway through that move.
    for (const Job& J : Jobs)
        if (J.Receiver == Receiver && (J.State == Phase::Hovering || J.State == Phase::Capturing) &&
            (!First || Earlier(J.Arrival,J.Train,First->Arrival,First->Train))) First = &J;
    if(!First) return 0;
    if(First->State==Phase::Hovering) return First->Train;
    const double Late=Now-(First->Arrival+DescentStart);
    if(Now<0. || Late<0. || Late>Slack || !(First->DirectMask & Lane(First->Slot))) return 0;
    return First->Train;
}
Id Dispatcher::TryRelease(Id Receiver, double Now, bool ExitSafe)
{
    using namespace DispatchDetail;
    if (!ExitSafe || !std::isfinite(Now) || ExitBusy(Receiver)) return 0;
    const Id Selected = Next(Receiver,Now);
    if (Selected == 0) return 0;
    // Protect the part of the descent which passes occupied berth heights.
    for (const Job& J : Jobs)
        if (J.Receiver == Receiver && J.Train!=Selected && Inbound(J) &&
            Overlap(Now,Now+LeaveInner,J.Arrival+EnterInner,J.Arrival+CaptureTime)) return 0;
    Job* J = Find(Selected);
    if (!J) return 0;
    J->Direct=J->State==Phase::Capturing;
    if(!J->Direct && Now+Eps < J->Arrival+CaptureTime) return 0;
    J->State = Phase::Releasing;
    J->ReleaseAt = J->Direct ? J->Arrival+DescentStart : Now;
    return Selected;
}
bool Dispatcher::TouchDown(Id Train, double Now)
{
    Job* J = Find(Train);
    if (!J || J->State != Phase::Releasing || !std::isfinite(Now) ||
        Now+DispatchDetail::Eps < J->ReleaseAt+ReleaseTime) return false;
    J->State = Phase::Departing;
    J->Slot = -1; // berth returned, exit is still held by the same job
    return true;
}
bool Dispatcher::ClearExit(Id Train)
{
    for (auto It = Jobs.begin(); It != Jobs.end(); ++It)
        if (It->Train == Train && It->State == Phase::Departing)
        {
            Jobs.erase(It);
            return true;
        }
    return false;
}
int Dispatcher::Occupied(Id Receiver) const
{
    int Count = 0;
    for (const Job& J : Jobs) if (J.Receiver == Receiver && DispatchDetail::Occupies(J)) ++Count;
    return Count;
}
int Dispatcher::Waiting(Id Receiver) const
{
    int Count = 0;
    for (const Job& J : Jobs) if (J.Receiver == Receiver && J.State == Phase::Waiting) ++Count;
    return Count;
}
bool Dispatcher::ExitBusy(Id Receiver) const
{
    for (const Job& J : Jobs) if (J.Receiver == Receiver && J.State >= Phase::Releasing) return true;
    return false;
}
bool Dispatcher::LauncherBusy(Id Launcher, double Now) const
{
    for (const Job& J : Jobs)
        if (J.Launcher == Launcher && DispatchDetail::UsingLauncher(J,Now)) return true;
    return false;
}
bool Dispatcher::CanRemove(Id Station, double Now) const
{
    for (const Job& J : Jobs)
        if ((J.Receiver == Station && J.State >= Phase::Reserved) ||
            (J.Launcher == Station && DispatchDetail::UsingLauncher(J,Now))) return false;
    return true;
}
void Dispatcher::Rebase(double Delta)
{
    if (!std::isfinite(Delta)) return;
    for (Job& J : Jobs)
    {
        J.QueuedAt += Delta;
        if (J.State >= Phase::Reserved)
        {
            J.GrantedAt += Delta;
            J.Arrival += Delta;
        }
        if (J.State >= Phase::Flying) J.LaunchedAt += Delta;
        if (J.State >= Phase::Releasing) J.ReleaseAt += Delta;
    }
}
} // namespace SkyRailPlan

