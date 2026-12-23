#pragma once

// Shared simulation for the game and the headless tests. UE centimetres,
// seconds, degrees. Origins are rail centres at running height, +X forward.
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace SkyRailPlan
{
using Id = std::uint64_t;
struct Vec { double X{}, Y{}, Z{}; bool operator==(const Vec&) const = default; };
struct Pose { Vec Position{}; double Yaw{}, Pitch{}; };
struct Motion { double Yaw{}, Pitch{}, Extension{}, Lift{}; }; // deck angles, deployment 0..1, vertical lift cm

inline constexpr double PrepTime = 7.80;
inline constexpr double ResetTime = 6.85;
// Job.Arrival is the instant the nose crosses the sphere. Outside, it eases
// to a nonzero entry speed. Inside, the turn and levelling begin at once.
inline constexpr double FieldZ = 3950.0, FieldRadius = 4280.0;
inline constexpr double BrakeTime = 1.15;
inline constexpr double BlendTime = 1.20;
inline constexpr double LaneStart = 1.35;
inline constexpr double TurnEnd = 1.95;
inline constexpr double DescentStart = 2.65;
inline constexpr double CenterTime = 1.68; // remaining lateral travel while lowering
inline constexpr double LevelEnd = 3.05;
inline constexpr double BerthStart = 3.87;
inline constexpr double DescentEnd = 4.86;
inline constexpr double CaptureTime = 5.20;
inline constexpr double DivePitch = -60.0;
inline constexpr double ImpactY = 1300.0, ImpactZ = 4100.0; // deep aim point above rail, local X = 0
inline constexpr double ReleaseTime = 4.0;
inline constexpr double WheelsDown = ReleaseTime-.13; // lock closes before handoff
inline constexpr double DeckHalf = 4800.0;
inline constexpr double HingeX = -4600.0;
inline constexpr double MaxLift = 840.0;
inline constexpr double ExtensionLength = 9600.0;
inline constexpr int RingCount = 6;
inline constexpr double RingZ = 280.0;  // normal to the tilted deck
inline constexpr double RingInner = 715.0;
inline constexpr double RingOuter = 935.0;
inline constexpr double RingHalfDepth = 110.0;
inline constexpr double RingFirstX = -4100.0;
inline constexpr double RingLastX = DeckHalf + ExtensionLength;
inline constexpr double StraightEndX = RingLastX + 1000.0; // one half-car + margin
inline constexpr double LockedAt = .670;
inline constexpr double UnfoldAt = .694;
inline constexpr double FullOpen = .978; // the last latch seats before acceleration
inline constexpr double RingStart(int Index) { return .028*Index; }
double Penetration(double Seconds); // motion and field light share one depth
// Tilted deck coordinates. Negate Y for the opposite half of each pair.
Vec RingLocal(int Index,double Extension);
Vec RailSlide(double Extension); // movement relative to its stowed position, 80 cm under the deck
// Fixed-length links. The upper ends slide along the extension's guides.
struct Underframe { double Drop{}, BracePitch{}, JawY{}; };
Underframe FrameAt(double Extension,double Lift);
double RingX(int Index,double Extension=1.0);
inline constexpr int SlotCount = 4; // left low, right low, left high, right high

// Closure, in [0,1], at the three hinge pins of each receiver arm.
// One rig serves all four berths. A second arrival can reinforce a grip.
struct Flight;
struct Petal
{
    double Shoulder{}, Elbow{}, Wrist{};
    // Magnetic contact with a moving vehicle. Only the selected claws reach.
    double Reach{}, Pitch{}, Fore{}, Pull{};
    Vec Target{};
    bool operator==(const Petal&) const = default;
    double UpperAngle() const { return 62.-4.*Shoulder; }
    double ForeAngle() const { return 93.+17.*((1.-Reach)*Elbow+Reach*Fore); }
    double TipAngle() const { return (1.-Reach)*(160.+32.8*Wrist)+Reach*Pitch; }
};
struct Grip
{
    double Focus{}, Rise{};
    std::array<Petal,10> Arms{};
    bool operator==(const Grip&) const = default;
    void Include(double SinceEntry, double Heading, double SinceRelease=-1.);
    void Guide(const Flight& F, int Slot, double SinceEntry, bool Direct=false, double SinceRelease=-1.);
};

struct Route
{
    Vec Start{}, End{};
    double StartYaw{}, EndYaw{};
    double Length{8000.0};  // nose to tail
    double HeadX{3200.0};   // front vehicle's centre relative to each deck
    double Nose{800.0};     // nose ahead of front vehicle's centre
    double FixedPitch{};    // 0 = solve. Replicate/save Flight.AimPitch to rebuild in flight.
    std::array<double,5> Ends{}; // rear couplers measured from the nose
    int Cars{};
    void AddCar(double CentreOffset); // use the spacing supplied by the actual train
};

struct Checks
{
    // Return true for blocked. Sweep a sphere from A to B. Ignore the two
    // station actors, their rails, their users and trains already in flight.
    std::function<bool(const Vec&, const Vec&, double)> Blocked{};
    Vec WorldMin{-1.0e30,-1.0e30,-1.0e30};
    Vec WorldMax{ 1.0e30, 1.0e30, 1.0e30};
    double Radius{440.0};   // includes vehicle envelope + coupler motion
    double CenterZ{300.0};  // body centre above rails
};

enum class Failure : std::uint8_t { None, BadRoute, TooLong, TooClose, NoClearance, NoBerth };

struct Flight
{
    Route Path{};
    double Duration{}, TailClear{}, AimYaw{}, AimPitch{}, PeakSpeed{}, ArcLength{};
    double ApproachTime{};        // protected seconds before entering capture
    int ApproachMask{};           // 1 left, 2 right, 3 protect both
    int SlotMask{};               // available geometric berths, independent of occupancy
    int DirectMask{};             // inbound lanes with clearance to descend to the exit
    Failure Error{Failure::BadRoute};
    static constexpr double CaptureTime = SkyRailPlan::CaptureTime;
    static constexpr double ReleaseTime = SkyRailPlan::ReleaseTime;

    Motion Mechanism(double Alpha) const;
    Pose Aim(double Alpha, double BehindHead = 0.0) const;
    Pose Ring(double Alpha, int Index) const; // nominal world mid-point between the two halves
    double RingTime(int Index,double BehindHead=0.0) const; // seconds from launch, zero when already ahead
    Pose Sample(double Seconds, double BehindHead = 0.0) const;
    Pose Capture(double Seconds, int Slot, double BehindHead = 0.0, bool Direct=false) const;
    Pose Release(double Seconds, int Slot, double BehindHead = 0.0) const;
    double Travel(double Seconds) const;
    double TimeAt(double Distance) const;
    double RailTravel() const;     // distance from leading car centre to first curved point

    // Geometric cache. Do not replicate it. Rebuild from Path and chosen pitch.
    Vec Entry{}, Shell{};        // world aim point and the actual nose/field intersection
    double Depth{}, EntrySpeed{};
    double Run{}, Rise{}, LeadSlope{}, LastStraight{};
    static constexpr int Steps = 256;
    std::array<double, Steps + 1> Arc{};
};

bool Build(const Route& Path, Flight& Result, const Checks& Environment = {});
bool CanLaunch(int Locomotives, int Wagons, bool HeadForward);
Motion Reset(const Flight& F, double SinceTailClear);

enum class Phase : std::uint8_t
{
    Waiting, Reserved, Flying, Capturing, Hovering, Releasing, Departing
};

// Persist these plain fields alongside stable train/station identities. Slot -1
// means not occupying a berth. Arrival = nose entering the capture field.
// GrantedAt may be in the future: the booked train waits on a level deck.
struct Job
{
    Id Train{}, Launcher{}, Receiver{};
    double QueuedAt{}, GrantedAt{}, LaunchedAt{}, Arrival{}, ReleaseAt{};
    double FlightTime{}, TailTime{}, Guard{};
    int ApproachMask{}, SlotMask{}, Slot{-1};
    Phase State{Phase::Waiting};
    bool Enabled{true}; // ground only, e.g. entry signal or station maintenance
    int DirectMask{};
    bool Direct{}; // optional shortcut, still owns the same exit lock
    double Alpha(double Now) const; // mechanical preparation or reset, 0..1
    Pose At(const Flight& F, double Now, double BehindHead = 0.0) const;
};

struct Dispatcher
{
    // Server only. One instance for the whole world. Iterate snapshots/IDs
    // rather than keeping pointers across Enqueue, Cancel or ClearExit.
    std::vector<Job> Jobs;

    Job* Find(Id Train);
    const Job* Find(Id Train) const;
    bool Enqueue(Id Train, Id Launcher, Id Receiver, double Now, const Flight& F);
    bool Cancel(Id Train); // legal before take-off only
    // Enqueue every request for the frame before calling Tick. Tests power at
    // both stations. Advances transit and capture, never removes a train.
    void Tick(double Now, const std::function<bool(Id)>& Powered = {});
    bool Launch(Id Train, double Now); // call when Reserved and Alpha==1
    Id Next(Id Receiver, double Now=-1.) const;
    Id TryRelease(Id Receiver, double Now, bool ExitSafe); // zero if not granted
    bool TouchDown(Id Train, double Now); // confirm physical on-rail handoff first
    bool ClearExit(Id Train); // only after the departing tail cleared
    int Occupied(Id Receiver) const;
    int Waiting(Id Receiver) const;
    bool ExitBusy(Id Receiver) const;
    bool LauncherBusy(Id Launcher, double Now) const;
    bool CanRemove(Id Station, double Now) const;
    void Rebase(double Delta); // shift all absolute times after a clock reset
};
} // namespace SkyRailPlan

