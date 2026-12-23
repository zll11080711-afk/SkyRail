#include "SkyRailTransfer.h"

#include "Buildables/FGBuildableRailroadStation.h"
#include "Buildables/FGBuildableRailroadTrack.h"
#include "Engine/World.h"
#include "FGLocomotive.h"
#include "FGLocomotiveMovementComponent.h"
#include "FGRailroadSignalBlock.h"
#include "FGRailroadSubsystem.h"
#include "FGRailroadTimeTable.h"
#include "FGRailroadTrackConnectionComponent.h"
#include "FGRailroadVehicle.h"
#include "FGRailroadVehicleMovementComponent.h"
#include "FGTrain.h"
#include "FGTrainReplicationActor.h"
#include "FGTrainScheduler.h"
#include "FGTrainStationIdentifier.h"

DEFINE_LOG_CATEGORY_STATIC(LogSkyRailTransfer, Log, All);

namespace SkyRailTransfer
{
    constexpr int32 MaxCars = 5;
    constexpr float Stationary = UFGRailroadVehicleMovementComponent::ZERO_FORWARD_VELOCITY_TOLERANCE;
    using FPosition = FRailroadTrackPosition;
    using FTrack = AFGBuildableRailroadTrack;
    using FPlan = TArray<FPosition, TInlineAllocator<MaxCars>>;
    using FFootprint = TArray<FTrack*, TInlineAllocator<8>>;

    bool Reject(FString& Error, const TCHAR* Message)
    {
        Error = Message;
        return false;
    }

    bool IsValidPosition(const FPosition& P)
    {
        return P.IsValid() && P.Track->GetTrackGraphID() != INDEX_NONE &&
            FMath::IsFinite(P.Track->GetLength()) && P.Track->GetLength() > 0.f &&
            FMath::IsFinite(P.Offset) && P.Offset >= 0.f && P.Offset <= P.Track->GetLength() &&
            (P.Forward == -1.f || P.Forward == 1.f);
    }

    bool IsOtherTrainOn(FTrack* Track, AFGTrain* Train)
    {
        for (AFGRailroadVehicle* V : Track->GetVehicles())
        {
            if (!IsValid(V) || V->GetTrain() != Train) return true;
        }
        return false;
    }

    // Merely checking for other cars misses a train that has been given a green
    // signal and is already committed to entering this block. Query as an
    // exclusive footprint; do not create a fake reservation in the scheduler.
    bool CheckBlock(const TSharedPtr<FFGRailroadSignalBlock>& Block, AFGTrain* Train, FString& Error)
    {
        if (!Block) return true;
        if (Block->IsOccupied() && !Block->IsOccupiedBy(Train))
            return Reject(Error, TEXT("Exit block occupied"));
        FFGRailroadBlockReservation Check;
        Check.Block = Block;
        Check.Train = Train;
        Check.Type = ERailroadBlockReservationType::RBRT_Exclusive;
        if (Block->HasOverlappingApprovedReservations(&Check))
            return Reject(Error, TEXT("Exit block reserved"));
        return true;
    }

    bool CanOccupy(FTrack* Track, AFGTrain* Train, FString& Error)
    {
        if (IsOtherTrainOn(Track, Train)) return Reject(Error, TEXT("Landing track occupied"));
        const auto Block = Track->GetSignalBlock().Pin();
        if (Block && Block->IsPathBlock()) return Reject(Error, TEXT("Exit must not be in a path block"));
        if (!CheckBlock(Block, Train, Error)) return false;
        for (FTrack* Neighbour : Track->GetOverlappingTracks())
        {
            if (!IsValid(Neighbour)) continue;
            if (IsOtherTrainOn(Neighbour, Train))
                return Reject(Error, TEXT("Crossing at exit occupied"));
            const auto Crossing = Neighbour->GetSignalBlock().Pin();
            if (Crossing != Block && !CheckBlock(Crossing, Train, Error)) return false;
        }
        return true;
    }

    // Inspect the complete footprint, including overhangs and segments shorter
    // than one wagon. Crossing an ordinary rail joint is fine, straddling a
    // turnout isn't. The actual placement still uses vanilla track arithmetic.
    bool CheckExtent(AFGTrain* Train, const FPosition& Lead, float SignedLength,
                     FFootprint& Seen, FString& Error)
    {
        FTrack* Segment = Lead.Track.Get();
        int32 Exit = Lead.Forward * SignedLength > 0.f ? 1 : 0;
        float Remaining = FMath::Abs(SignedLength) -
            (Exit ? Segment->GetLength() - Lead.Offset : Lead.Offset);
        while (Remaining > 0.01f)
        {
            const UFGRailroadTrackConnectionComponent* Joint = Segment->GetConnection(Exit);
            if (!IsValid(Joint) || !Joint->IsConnected()) return Reject(Error, TEXT("Exit track too short"));
            const UFGRailroadTrackConnectionComponent* Entry = Joint->GetConnection(0);
            if (!IsValid(Entry) || Joint->GetConnection(1) || Entry->GetConnection(1) ||
                Entry->GetConnection(0) != Joint)
                return Reject(Error, TEXT("Exit overlaps a turnout or unfinished joint"));
            Segment = Entry->GetTrack();
            if (!IsValid(Segment) || !Segment->HasActorBegunPlay() ||
                Segment->GetWorld() != Lead.Track->GetWorld() ||
                Segment->GetTrackGraphID() != Lead.Track->GetTrackGraphID() ||
                !FMath::IsFinite(Segment->GetLength()) || Segment->GetLength() <= 0.f)
                return Reject(Error, TEXT("Exit graph is rebuilding"));
            if (Seen.Contains(Segment)) return Reject(Error, TEXT("Exit track loops under train"));
            Seen.Add(Segment);
            if (!CanOccupy(Segment, Train, Error)) return false;
            Exit = Entry == Segment->GetConnection(0) ? 1 : 0;
            Remaining -= Segment->GetLength();
        }
        return true;
    }

    bool MakePlan(AFGTrain* Train, const FSkyRailConsist& C, const FPosition& Lead,
                  FPlan& Destinations, FString& Error)
    {
        if (!IsValidPosition(Lead) || Lead.Track->GetWorld() != Train->GetWorld() ||
            !Lead.Track->HasActorBegunPlay())
            return Reject(Error, TEXT("Receiver track is not ready"));

        const float Nose = C.Lead->GetLength() * .5f;
        FFootprint Seen;
        Seen.Add(Lead.Track.Get());
        if (!CanOccupy(Lead.Track.Get(), Train, Error) ||
            !CheckExtent(Train, Lead, Nose, Seen, Error) ||
            !CheckExtent(Train, Lead, Nose - C.LengthCm, Seen, Error)) return false;

        FPosition Cursor = Lead;
        for (int32 I = 0; I < C.Vehicles.Num(); ++I)
        {
            if (I)
            {
                const float Delta = C.CenterOffsetsCm[I - 1] - C.CenterOffsetsCm[I];
                float Moved = 0.f;
                if (!AFGRailroadSubsystem::MoveTrackPosition(Cursor, Delta, Moved) ||
                    !IsValidPosition(Cursor) || Cursor.Track->GetTrackGraphID() != Lead.Track->GetTrackGraphID())
                    return Reject(Error, TEXT("Incomplete track behind locomotive"));
            }

            // TrackPosition::Forward is the consist axis. MoveVehicle applies
            // each individual car's orientation. Do not invert a backwards wagon.
            FPosition& At = Destinations.Add_GetRef(Cursor);
            if (C.Lead->IsOrientationReversed()) At.Forward *= -1.f;
        }
        return true;
    }

    bool CheckStop(AFGTrain* Train, int32 GraphID, bool bAuto, int32 NextStop, FString& Error)
    {
        if (!bAuto && NextStop == INDEX_NONE) return true;
        const AFGRailroadTimeTable* Table = Train->GetTimeTable();
        if (!IsValid(Table)) return Reject(Error, TEXT("No timetable"));
        const int32 Index = NextStop == INDEX_NONE ? Table->GetCurrentStop() : NextStop;
        if (Index < 0 || Index >= Table->GetNumStops() || !Table->IsValidStop(Index))
            return Reject(Error, TEXT("Next stop was removed"));
        const AFGTrainStationIdentifier* Stop = Table->GetStop(Index).Station.Get();
        if (!IsValid(Stop) || !IsValid(Stop->GetStation())) return Reject(Error, TEXT("Next station unavailable"));
        if (bAuto && Stop->GetTrackGraphID() != GraphID)
            return Reject(Error, TEXT("Next station is not on the destination network"));
        return true;
    }

    void Place(AFGTrain* Train, const FSkyRailConsist& C, const FPlan& Positions)
    {
        const int32 Graph = Positions[0].Track->GetTrackGraphID();
        const bool bNewGraph = Train->GetTrackGraphID() != Graph;
        if (bNewGraph) Train->DisconnectFromThirdRail();
        const float Dt = FMath::Max(Train->GetWorld()->GetDeltaSeconds(), .001f);
        Train->mSimulationData.Velocity = 0.f;
        Train->mSimulationData.CatchAtConnectionDistance = -1.f;
        FVector Midpoint = FVector::ZeroVector;

        for (int32 I = 0; I < C.Vehicles.Num(); ++I)
        {
            AFGRailroadVehicle* V = C.Vehicles[I];
            UFGRailroadVehicleMovementComponent* Movement = V->GetRailroadVehicleMovementComponent();
            Movement->SetForwardSpeed(0.f);
            // This call pairs OnVehicleEntered and OnVehicleExited on authority.
            // Calling those functions separately would double-count the block.
            V->SetTrackPosition(Positions[I]);
            Movement->MoveVehicle(Dt, Positions[I], !V->IsSimulated());
            FVector Location, Direction;
            Positions[I].GetWorldLocationAndDirection(Location, Direction);
            Midpoint += Location;
        }
        Train->mSimulationData.TrainLocation = Midpoint / static_cast<double>(C.Vehicles.Num());
        Train->mSimulationData.FirstVehicle = Train->GetFirstVehicle();
        if (bNewGraph)
        {
            Train->SetTrackGraphID(Graph);
            Train->ConnectToThirdRail();
        }
        for (AFGRailroadVehicle* V : C.Vehicles)
        {
            if (!V->IsSimulated()) V->GetRailroadVehicleMovementComponent()->UpdateCouplerRotationAndLength();
            V->ForceNetUpdate();
        }
        // The normal next PreTick rebuilds simulation caches; PostTick sends
        // an atomic first-car snapshot. Keep the same replication actor.
        if (AFGTrainReplicationActor* Replica = Train->GetTrainReplicationActor())
        {
            Replica->ForceNetUpdate();
        }
        Train->ForceNetUpdate();
    }

    bool IsApplied(const FSkyRailConsist& C, const FPlan& P)
    {
        for (int32 I = 0; I < C.Vehicles.Num(); ++I)
        {
            AFGRailroadVehicle* V = C.Vehicles[I];
            const FPosition& At = V->GetTrackPosition();
            if (!At.IsValid() || At.Track != P[I].Track || At.Forward != P[I].Forward ||
                !FMath::IsNearlyEqual(At.Offset, P[I].Offset, .1f) ||
                !At.Track->GetVehicles().Contains(V)) return false;
        }
        return true;
    }
}

bool FSkyRailTransfer::Inspect(AFGTrain* Train, FSkyRailConsist& Out, FString& Error)
{
    using namespace SkyRailTransfer;
    Error.Reset();
    Out = FSkyRailConsist{};
    if (!IsInGameThread() || !IsValid(Train) || !Train->HasAuthority() || !Train->HasActorBegunPlay())
        return Reject(Error, TEXT("Train not ready on authority"));
    if (Train->IsDerailed() || Train->HasPendingCollision())
        return Reject(Error, TEXT("Train is derailed or has a pending collision"));

    AFGRailroadVehicle* First = Train->GetFirstVehicle();
    AFGRailroadVehicle* Last = Train->GetLastVehicle();
    if (!IsValid(First) || !IsValid(Last) || Train->GetTrackGraphID() == INDEX_NONE)
        return Reject(Error, TEXT("Train graph not ready"));
    Out.Lead = Cast<AFGLocomotive>(First);
    if (!Out.Lead) Out.Lead = Cast<AFGLocomotive>(Last);
    if (!Out.Lead || Out.Lead->IsCoupledAt(ERailroadVehicleCoupler::RVC_FRONT))
        return Reject(Error, TEXT("One forward-facing locomotive required"));

    // Construction may have started from the rear car. Walk the actual couplers
    // instead of assuming the game assigned train->FirstVehicle to the loco.
    AFGRailroadVehicle* Previous = nullptr;
    AFGRailroadVehicle* Car = Out.Lead;
    while (Car)
    {
        if (!IsValid(Car) || Car->GetTrain() != Train || Car->IsDerailed() ||
            !IsValid(Car->GetRailroadVehicleMovementComponent()) || !IsValidPosition(Car->GetTrackPosition()) ||
            Car->GetTrackGraphID() != Train->GetTrackGraphID())
            return Reject(Error, TEXT("Train or track still initializing"));
        if (Out.Vehicles.Num() >= MaxCars) return Reject(Error, TEXT("Maximum is one locomotive and four wagons"));
        if (Car != Out.Lead && Car->IsA<AFGLocomotive>()) return Reject(Error, TEXT("Only one locomotive allowed"));
        const float Length = Car->GetLength();
        if (!FMath::IsFinite(Length) || Length <= 0.f || Out.Vehicles.Contains(Car))
            return Reject(Error, TEXT("Invalid train geometry"));

        const float Offset = Previous ? Out.CenterOffsetsCm.Last() +
            AFGRailroadSubsystem::GetCouplingDistance(Previous->GetLength(), Length) : 0.f;
        Out.Vehicles.Add(Car);
        Out.CenterOffsetsCm.Add(Offset);
        Out.LengthCm += Length;

        AFGRailroadVehicle* Front = Car->GetCoupledVehicleAt(ERailroadVehicleCoupler::RVC_FRONT);
        AFGRailroadVehicle* Back = Car->GetCoupledVehicleAt(ERailroadVehicleCoupler::RVC_BACK);
        if (Previous != Front && Previous != Back) return Reject(Error, TEXT("Incomplete coupling"));
        AFGRailroadVehicle* Next = Front == Previous ? Back : Front;
        Previous = Car;
        Car = Next;
    }
    if (Out.Vehicles.Last() != (Out.Lead == First ? Last : First) ||
        (Train->mConsistData.Vehicles.Num() > 0 && Out.Vehicles.Num() != Train->mConsistData.Vehicles.Num()))
        return Reject(Error, TEXT("Vehicle list is being rebuilt"));
    Out.SpeedCmS = Train->mSimulationData.Velocity * (Out.Lead->IsOrientationReversed() ? -1.f : 1.f);
    Out.bSelfDriving = Train->IsSelfDrivingEnabled();
    if (AFGRailroadTimeTable* Table = Train->GetTimeTable(); IsValid(Table))
        Out.CurrentStop = Table->GetCurrentStop();
    return true;
}

bool FSkyRailTransfer::CanPlace(AFGTrain* Train, const FRailroadTrackPosition& Lead, FString& Error)
{
    FSkyRailConsist C;
    SkyRailTransfer::FPlan Destinations;
    return Inspect(Train, C, Error) && SkyRailTransfer::MakePlan(Train, C, Lead, Destinations, Error);
}

bool FSkyRailTransfer::Prepare(AFGTrain* Train, FString& Error)
{
    using namespace SkyRailTransfer;
    FSkyRailConsist C;
    if (!Inspect(Train, C, Error)) return false;
    if (Train->IsDocked() || IsValid(Train->mDockedAtStation.Get()))
    {
        if (!Train->IsDockingCancelRequested()) Train->CancelDockingSequence();
        return Reject(Error, TEXT("Waiting for the station to release the train"));
    }
    if (!FMath::IsFinite(C.SpeedCmS) || FMath::Abs(C.SpeedCmS) > Stationary)
        return Reject(Error, TEXT("Waiting for complete stop"));
    if (C.bSelfDriving) Train->SetSelfDrivingEnabled(false);
    return true;
}

bool FSkyRailTransfer::Move(AFGTrain* Train, const FRailroadTrackPosition& Lead,
                            bool bResumeAuto, int32 NextStop, FString& Error)
{
    using namespace SkyRailTransfer;
    FSkyRailConsist C;
    FPlan Destinations;
    if (!Inspect(Train, C, Error) || !MakePlan(Train, C, Lead, Destinations, Error) ||
        !CheckStop(Train, Lead.Track->GetTrackGraphID(), bResumeAuto, NextStop, Error)) return false;
    AFGRailroadSubsystem* Rail = AFGRailroadSubsystem::Get(Train->GetWorld());
    AFGTrainScheduler* Scheduler = IsValid(Rail) ? Rail->GetTrainScheduler() : nullptr;
    if (!IsValid(Scheduler)) return Reject(Error, TEXT("Train scheduler unavailable"));

    FPlan Origin;
    for (AFGRailroadVehicle* V : C.Vehicles) Origin.Add(V->GetTrackPosition());
    const int32 SourceGraph = Train->GetTrackGraphID();
    if (!Prepare(Train, Error)) return false;

    // Remove only from the signal scheduler. AFGRailroadSubsystem::RemoveTrain
    // would destroy the real train, its timetable and the registration we need.
    Scheduler->RemoveTrain(Train);
    Train->mAtcData = FTrainAtcData{};
    Train->mSelfDrivingData = FTrainSelfDrivingData{};
    Place(Train, C, Destinations);
    const bool bApplied = IsApplied(C, Destinations);
    if (!bApplied) Place(Train, C, Origin);
    Scheduler->AddTrain(Train);

    if (!bApplied)
    {
        if (C.bSelfDriving) Train->SetSelfDrivingEnabled(true);
        UE_LOG(LogSkyRailTransfer, Error, TEXT("Track registration failed for %s, restored source=%d"),
            *GetNameSafe(Train), IsApplied(C, Origin));
        return Reject(Error, TEXT("Destination registration failed"));
    }

    // Supply the exact intended index. Never increment blindly after docking.
    if (AFGRailroadTimeTable* Table = Train->GetTimeTable();
        IsValid(Table) && NextStop != INDEX_NONE && Table->GetCurrentStop() != NextStop)
    {
        Table->SetCurrentStop(NextStop);
        Table->ForceNetUpdate();
    }
    if (bResumeAuto) Train->SetSelfDrivingEnabled(true);
    UE_LOG(LogSkyRailTransfer, Log, TEXT("Moved %s cars=%d graph=%d->%d offset=%.0f auto=%d stop=%d"),
        *GetNameSafe(Train), C.Vehicles.Num(), SourceGraph, Train->GetTrackGraphID(),
        Lead.Offset, Train->IsSelfDrivingEnabled(), Train->HasTimeTable() ? Train->GetTimeTable()->GetCurrentStop() : INDEX_NONE);
    return true;
}

