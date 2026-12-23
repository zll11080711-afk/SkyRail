#include "SkyRailPlan.h"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace SkyRailPlan
{
namespace Detail
{
constexpr double Radians = 0.017453292519943295;
constexpr double InnerArmRadius = 4700.0; // vertical keep-out below the high turn
constexpr double RingSweep = RingOuter+50.0; // rim depth and curvature between samples
constexpr double SlideSweep = 285.0; // rail width 492, stowed underside 213 below the deck
constexpr double DiveLength = 22000.0; // ease into the steep final tangent near the receiver
const double DiveX = std::cos(DivePitch*Radians), DiveZ = std::sin(DivePitch*Radians);
const double DiveGrade = DiveZ / DiveX;
constexpr double LaneY = 500.0;          // bypass an occupied upper bay at y=1400
constexpr double BerthY = 1400.0;
constexpr double MinimumRun = 5500.0;
constexpr double Accel = 0.95;
constexpr double LimitSpeed = 75000.0;

double Unit(double V) { return std::clamp(V, 0.0, 1.0); }
double Ease(double V) { const double T = Unit(V); return T*T*(3.0 - 2.0*T); }
// Minimum jerk stroke. Acceleration as well as velocity vanishes at both stops.
double Stroke(double V)
{
    const double T=Unit(V);
    return Unit(T*T*T*(10.+T*(-15.+6.*T)));
}
// A loaded slewing drive ramps up, runs at capped speed, then brakes.
// Integral of cubic easing on both shoulders, with no angular overrun.
double Slew(double V)
{
    constexpr double Ramp=.30;
    const double T=Unit(V), D=(std::min)(T,1.-T), U=D/Ramp;
    const double X=D<Ramp ? Ramp*U*U*U*(1.-.5*U) : D-.5*Ramp;
    const double Angle=X/(1.-Ramp);
    return T<.5 ? Angle : 1.-Angle;
}
// One slow yield, followed by a much smaller recovery. Never add an
// oscillator to the train, its wheel contact or the extended guide rail.
double Settle(double T)
{
    return Stroke(T/.30)-1.22*Stroke((T-.30)/.46)+.22*Stroke((T-.76)/.39);
}
// Integral of Stroke. Half a unit at full speed, preserving the booked flight.
double RampDistance(double V) { return V*V*V*V*(2.5+V*(V-3.)); }
double Unwrap(double From, double To) { return From + std::remainder(To - From, 360.0); }
double LimitPitch(double Value) { return std::clamp(Value, 8.0, 75.0); }
Vec Add(Vec A, Vec B) { return {A.X+B.X, A.Y+B.Y, A.Z+B.Z}; }
Vec Sub(Vec A, Vec B) { return {A.X-B.X, A.Y-B.Y, A.Z-B.Z}; }
Vec Scale(Vec A, double K) { return {A.X*K, A.Y*K, A.Z*K}; }
Vec Blend(Vec A, Vec B, double T) { return Add(A, Scale(Sub(B,A),T)); }
Vec Horizontal(double Yaw) { return {std::cos(Yaw*Radians), std::sin(Yaw*Radians), 0.0}; }
Vec Right(double Yaw) { return Horizontal(Yaw + 90.0); }
double Lateral(Vec P, const Route& R)
{
    const Vec D = Sub(P, R.End), Y = Right(R.EndYaw);
    return D.X*Y.X + D.Y*Y.Y;
}
bool ValidVec(Vec P) { return std::isfinite(P.X) && std::isfinite(P.Y) && std::isfinite(P.Z); }
int Side(int Slot) { return (Slot & 1) == 0 ? -1 : 1; }
double Level(int Slot) { return Slot < 2 ? 1500.0 : 3000.0; }
Vec Local(const Route& R, double Y, double Z)
{
    Vec P = Add(R.End, Scale(Right(R.EndYaw), Y));
    P.Z += Z;
    return P;
}

Pose Tilted(const Flight& F, Motion M, double X, double Z=0.0)
{
    const double Yaw = F.Path.StartYaw + M.Yaw;
    const double Along = X - HingeX;
    const double C = std::cos(M.Pitch*Radians), S = std::sin(M.Pitch*Radians);
    Vec P = Add(F.Path.Start, Scale(Horizontal(Yaw), HingeX + Along*C - Z*S));
    P.Z += M.Lift + Along*S + Z*C;
    return {P,Yaw,M.Pitch};
}

Pose Aligned(Vec Origin, double Yaw, double X)
{
    return {Add(Origin, Scale(Horizontal(Yaw), X)),Yaw,0.0};
}
Pose OnAxis(Vec Origin, double Yaw, double Pitch, double X)
{
    Vec P=Add(Origin,Scale(Horizontal(Yaw),X*std::cos(Pitch*Radians)));
    P.Z+=X*std::sin(Pitch*Radians);
    return {P,Yaw,Pitch};
}
double ExitYaw(const Flight& F)
{
    // A train arriving almost head-on may need to rotate a few degrees
    // beyond 180. Turn the tail outwards, away from the other live lane.
    const double Delta=std::remainder(F.Path.EndYaw-F.AimYaw,360.0);
    const double SideSign=Lateral(F.Entry,F.Path)>0.0 ? 1.0 : -1.0;
    return F.AimYaw+Delta+(Delta*SideSign < -90.0 ? 360.0*SideSign : 0.0);
}

// Lower the crest of short hops by up to 1/48 of the run. The quartic
// vanishes with its slope at both ends and spreads out the tightest bend.
double ShortBend(double Run) { return Unit((32000.0-Run)/10000.0)/3.0; }

// Evaluate position and both derivatives in the vertical plane. The first
// and last three Bezier controls are collinear: zero curvature where the
// train leaves the rail and where the descending tangent straightens out.
struct AxisSample { double P,V,A; };
AxisSample Quintic(double U,double B,double C,double D,double E,double F)
{
    const double V=1.-U, U2=U*U, V2=V*V;
    const double A0=V2*V, A1=3.*V2*U, A2=3.*V*U2, A3=U2*U;
    const double Q0=A0*B+A1*C+A2*D+A3*E;
    const double Q1=A0*(C-B)+A1*(D-C)+A2*(E-D)+A3*(F-E);
    const double Q2=A0*B+A1*(C-B)+A2*(D-C)+A3*(E-D);
    const double L=Q0+U*Q1, R=Q0-V*Q2;
    return {V*R+U*L,5.*(L-R),20.*(Q1-Q2)};
}
struct Profile
{
    AxisSample X,Z;
    double Speed() const { return std::sqrt(X.V*X.V+Z.V*Z.V); }
};
Profile Section(const Flight& F,double U)
{
    const double L=F.Run, H=F.Rise, V=1.-U;
    // Keep the previously surveyed tight-hop profile where a full arc
    // would not fit between the two straight sections.
    const double W=Stroke((L-24000.)/26000.);
    Profile P{};
    if(W>0.)
    {
        const double Launch=L*.355;
        const double Descent=(std::min)(L*.247,42800.);
        const auto Axis=[&](double Lead,double Tail,double Finish){
            return Quintic(U,.26*Lead,Lead,Finish-Tail,Finish-.26*Tail,Finish);
        };
        P={Axis(Launch,Descent,L),Axis(Launch*F.LeadSlope,Descent*DiveGrade,H)};
        if(W>=1.)return P;
    }
    const double D=(std::min)(L,DiveLength), K=ShortBend(L);
    const double T=(std::max)(0.,1.-V*L/D);
    const double Extra=DiveGrade*D/3., Lift=(H-Extra)/L;
    const double Z=(H-Extra)*U*U*(3.-2.*U)+F.LeadSlope*L*U*V*V+Extra*T*T*T-K*L*U*U*V*V;
    const double G=V*(6.*Lift*U+F.LeadSlope*(1.-3.*U)-2.*K*U*(1.-2.*U))+DiveGrade*T*T;
    const double J=(6.*Lift*(1.-2.*U)+F.LeadSlope*(6.*U-4.)-K*(2.-12.*U*V))/L+2.*DiveGrade*T/D;
    const double Q=1.-W;
    return {{Q*L*U+W*P.X.P,Q*L+W*P.X.V,W*P.X.A},
            {Q*Z+W*P.Z.P,Q*L*G+W*P.Z.V,Q*L*L*J+W*P.Z.A}};
}
Pose Curve(const Flight& F, double U)
{
    const double Straight=F.Path.Nose+F.LastStraight;
    const Profile Point=Section(F,U);
    Vec P=Add(F.Shell,Scale(Horizontal(F.AimYaw),-Straight*DiveX+Point.X.P-F.Run));
    P.Z+=Point.Z.P-F.Rise-Straight*DiveZ;
    return {P,F.AimYaw,std::atan2(Point.Z.V,Point.X.V)/Radians};
}
// Concentrate arc-length and clearance samples in the final bend. The
// preceding long, shallow arch needs fewer samples per horizontal metre.
double Step(int I)
{
    const double T=static_cast<double>(I)/Flight::Steps;
    return T*(2.0-T);
}
Pose Along(const Flight& F, double Distance)
{
    const double D = Distance - F.RailTravel();
    if (D <= 0.0)
        return Tilted(F, F.Mechanism(1.0), F.Path.HeadX + Distance);
    if (D >= F.Arc.back())
        return OnAxis(F.Shell,F.AimYaw,DivePitch,Distance-F.ArcLength-F.Path.Nose);
    const auto It = std::lower_bound(F.Arc.begin()+1, F.Arc.end(), D);
    const auto I = static_cast<std::size_t>(It - F.Arc.begin());
    const double Fraction = (D - F.Arc[I-1]) / (F.Arc[I] - F.Arc[I-1]);
    // Correct the in-bin speed variation, visible on long steep routes.
    const double U0 = Step(static_cast<int>(I)-1), U1=Step(static_cast<int>(I));
    const double V0=Section(F,U0).Speed(), V1=Section(F,U1).Speed();
    // Cubic inverse of distance over this interval, using the true endpoint
    // rates. This keeps coupler spacing steady even on several-km crossings.
    const double Mean=(F.Arc[I]-F.Arc[I-1])/(U1-U0);
    const double U=Fraction+Fraction*(1.-Fraction)*
        ((1.-Fraction)*(Mean/V0-1.)-Fraction*(Mean/V1-1.));
    return Curve(F,U0+U*(U1-U0));
}

bool SolveArc(Flight& F, double Span, double Direct)
{
    const double Pitch = F.AimPitch*Radians;
    const double Length = StraightEndX - HingeX;
    const double Straight=F.LastStraight+F.Path.Nose;
    F.Run = Span - (Straight+F.Depth)*DiveX - HingeX - Length*std::cos(Pitch);
    if (F.Run < MinimumRun) return false;
    F.Rise = F.Shell.Z - F.Path.Start.Z - MaxLift - Length*std::sin(Pitch) - Straight*DiveZ;
    F.LeadSlope = std::tan(Pitch);
    F.Arc[0] = 0.0;
    double LastRate = 0.0;
    for (int I=0; I<=Flight::Steps; ++I)
    {
        const double U = Step(I);
        const Profile P=Section(F,U);
        const double Rate=P.Speed();
        const double Turn=std::abs(P.X.V*P.Z.A-P.Z.V*P.X.A);
        // Exclude hairpin pitches on very short links. Normal wagons then
        // differ only slightly between their rigid chord and the spline.
        if (P.X.V<=0. || std::abs(P.Z.V)>3.733*P.X.V || Turn*5000.>Rate*Rate*Rate)
            return false;
        if (I>0)
        {
            const double Previous = Step(I-1);
            const double Mid=Section(F,(U+Previous)*.5).Speed();
            F.Arc[I]=F.Arc[I-1]+(LastRate+4.*Mid+Rate)*(U-Previous)/6.;
        }
        LastRate = Rate;
    }
    F.ArcLength = F.RailTravel() + F.Arc.back() + F.LastStraight;
    const double Ramps = (Accel + BrakeTime)*0.5;
    const double EffectiveLength=F.ArcLength-F.EntrySpeed*BrakeTime*.5;
    F.Duration=(std::max)({1.5+Direct*0.000015,Accel+BrakeTime,Ramps+EffectiveLength/LimitSpeed});
    F.PeakSpeed=EffectiveLength/(F.Duration-Ramps);
    if(F.PeakSpeed<=F.EntrySpeed) return false;
    F.TailClear = F.TimeAt(F.RailTravel() + F.Path.Length - F.Path.Nose + 100.0);
    const double Protect = 19000.0 + F.Path.Nose;
    F.ApproachTime = F.Duration - F.TimeAt(F.ArcLength-Protect);
    const double Rear = Lateral(Along(F, F.ArcLength-Protect-F.Path.Length).Position, F.Path);
    const double Front = Lateral(Along(F, F.ArcLength+F.Path.Nose).Position, F.Path);
    constexpr double SafeSide=LaneY+300.0; // body centre offset as cars pitch down
    F.ApproachMask = Rear >= SafeSide && Front >= SafeSide ? 2 :
                     Rear <= -SafeSide && Front <= -SafeSide ? 1 : 3;
    return true;
}

bool Inside(const Checks& C, Vec P,double R)
{
    return P.X >= C.WorldMin.X+R && P.X <= C.WorldMax.X-R &&
           P.Y >= C.WorldMin.Y+R && P.Y <= C.WorldMax.Y-R &&
           P.Z >= C.WorldMin.Z+R && P.Z <= C.WorldMax.Z-R;
}
bool Sweep(const Checks& C, Vec A, Vec B, double R)
{
    return Inside(C,A,R) && Inside(C,B,R) && (!C.Blocked || !C.Blocked(A,B,R));
}
Vec Body(Pose P, const Checks& C)
{
    const double Pitch = P.Pitch*Radians;
    Vec B = Add(P.Position, Scale(Horizontal(P.Yaw), -std::sin(Pitch)*C.CenterZ));
    B.Z += std::cos(Pitch)*C.CenterZ;
    return B;
}
bool Clear(const Checks& C, Pose A, Pose B)
{
    const Vec P = Body(A,C), Q = Body(B,C);
    return Sweep(C,P,Q,C.Radius);
}
double JoinAt(int Index) { return .32+.08*Index; }
bool ClearHalf(const Flight& F, const Checks& C, Motion M, int Bank, Vec A, Vec B)
{
    const Vec Outer=Scale(Right(F.Path.StartYaw+M.Yaw),Side(Bank));
    const auto At=[&](Vec P,double Y,double Z)
    {
        return Add(Tilted(F,M,P.X,P.Z+Z).Position,Scale(Outer,P.Y+Y));
    };
    if(Sweep(C,At(A,0.,0.),At(B,0.,0.),RingSweep)) return true;
    // A central object may be in the empty half. Refine the hit using the
    // two quarter arcs on this side only. A 935 cm quarter fits inside a
    // 671 cm sphere including axial depth. Allow 39 cm for sweep curvature.
    constexpr double Q=RingOuter*.5;
    return Sweep(C,At(A,Q,Q),At(B,Q,Q),710.) && Sweep(C,At(A,Q,-Q),At(B,Q,-Q),710.);
}
bool ClearStart(const Flight& F, const Checks& C)
{
    // First lift and turn both stowed rows with the loaded deck. The
    // sliding rail occupies a lower band than the train's own capsule.
    const int Count = 28 + static_cast<int>(std::ceil(
        std::abs(F.AimYaw-F.Path.StartYaw)/1.8 + F.AimPitch/2.6));
    for (int I=0; I<=Count; ++I)
    {
        const Motion M = F.Mechanism(UnfoldAt*I/Count);
        if (!Clear(C,Tilted(F,M,-DeckHalf),Tilted(F,M,DeckHalf)) ||
            !Sweep(C,Tilted(F,M,-DeckHalf,-137.5).Position,
                     Tilted(F,M, DeckHalf,-137.5).Position,SlideSweep)) return false;
        for(int Bank=0;Bank<2;++Bank)
            if(!ClearHalf(F,C,M,Bank,RingLocal(0,0.),RingLocal(RingCount-1,0.))) return false;
    }
    // In the aimed frame the rail slides along X, then rises 80 cm.
    // Include the lower chords that deploy after the guide clears the
    // carrier. The bottom is 359 cm below rail height at full stroke.
    const Motion Final=F.Mechanism(1.0);
    if(!Sweep(C,Tilted(F,Final,-DeckHalf,-175.).Position,
                Tilted(F,Final, RingLastX,-175.).Position,315.)) return false;
    for(int K=0;K<RingCount;++K)
    {
        // Each opposing pair first moves along X/Z, then closes along Y.
        // Six chords bound the curved part to within 32 cm. The reverse
        // reset traverses exactly the same volumes.
        const double Start=RingStart(K);
        Vec Prev=RingLocal(K,Start);
        for(int S=1;S<=7;++S)
        {
            const Vec Next=RingLocal(K,S==7 ? 1. : Start+(JoinAt(K)-Start)*S/6.);
            for(int Bank=0;Bank<2;++Bank)
                if(!ClearHalf(F,C,Final,Bank,Prev,Next)) return false;
            Prev=Next;
        }
    }
    if(!Clear(C,Tilted(F,Final,DeckHalf),Tilted(F,Final,StraightEndX))) return false;
    // A single swept chain covers every coupler's path through free flight.
    Pose Last = Curve(F,0.0);
    for (int I=1; I<=Flight::Steps; ++I)
    {
        const Pose Next = Curve(F,Step(I));
        if (!Clear(C,Last,Next)) return false;
        Last = Next;
    }
    return Clear(C,Last,Along(F,F.ArcLength+F.Path.Nose));
}
template <class Locate>
bool ClearConsist(const Route& R,const Checks& C,bool Straight,Locate At)
{
    if(Straight||R.Cars==1)
        return Clear(C,At(R.Length-R.Nose),At(-R.Nose));
    // The middle of a bent consist can lie well outside its end-to-end chord.
    // First bound all five spans with one capsule. Only refine a close hit.
    const Vec Nose=Body(At(-R.Nose),C);
    const Vec Rear=Body(At(R.Length-R.Nose),C);
    const Vec D=Sub(Rear,Nose);
    const auto Dot=[](Vec A,Vec B){return A.X*B.X+A.Y*B.Y+A.Z*B.Z;};
    const double Norm=(std::max)(1.,Dot(D,D));
    std::array<Vec,10> Pins;
    double ExtraSq=0.;
    double Front=0.;
    for(int I=0;I<R.Cars;++I)
    {
        const double Span=R.Ends[I]-Front;
        const auto P=At(Front+.5*Span-R.Nose);
        for(int K=0;K<2;++K){
            const Vec V=Body(OnAxis(P.Position,P.Yaw,P.Pitch,(.5-K)*Span),C);
            Pins[2*I+K]=V;
            const Vec Offset=Sub(V,Nose);
            const Vec Diff=Sub(Offset,Scale(D,Unit(Dot(Offset,D)/Norm)));
            ExtraSq=(std::max)(ExtraSq,Dot(Diff,Diff));
        }
        Front=R.Ends[I];
    }
    if(Sweep(C,Nose,Rear,C.Radius+std::sqrt(ExtraSq)))return true;
    for(int I=0;I<R.Cars;++I)
        if(!Sweep(C,Pins[2*I],Pins[2*I+1],C.Radius))return false;
    return true;
}
bool ClearCapture(const Flight& F,const Checks& C,double T,int Slot,bool Direct=false)
{
    return ClearConsist(F.Path,C,T>=LevelEnd,[&](double D){return F.Capture(T,Slot,D,Direct);});
}
bool ClearTurn(const Flight& F,const Checks& C)
{
    // The first part of the dive is shared. Check the entire train until
    // the lateral move starts, then check the four possible lane changes.
    const int Rot=30+static_cast<int>(std::ceil(std::abs(ExitYaw(F)-F.AimYaw)/4.0));
    for (int I=0; I<=Rot; ++I)
    {
        const double T=LaneStart*I/Rot;
        if (!ClearCapture(F,C,T,0))
            return false;
    }
    return true;
}
bool ClearBerth(const Flight& F, int Slot, const Checks& C)
{
    for (int I=1; I<=84; ++I)
    {
        const double T = LaneStart+(CaptureTime-LaneStart)*I/84.0;
        // The upper berth shares its lower partner's entire approach until
        // the drop. Reuse a successful sweep of that common path.
        if(Slot>=2 && T<=DescentStart && (F.SlotMask & (1<<(Slot-2)))) continue;
        if (!ClearCapture(F,C,T,Slot)) return false;
    }
    for (int I=1; I<=24; ++I)
    {
        const double T = ReleaseTime*I/24.0;
        if (!ClearConsist(F.Path,C,T>=WheelsDown,[&](double D){return F.Release(T,Slot,D);})) return false;
    }
    return true;
}
} // namespace Detail

void Grip::Include(double Age, double Heading, double Released)
{
    using namespace Detail;
    if(Age<=-1.72 || Released>=ReleaseTime) return;
    // Forces are sampled from network time, never accumulated in a frame loop.
    // A parked train leaves a steady grip. Release first opens the wrists,
    // then unloads the rest of the arm as the wheels approach the track.
    const auto Hold=[Released](double Lag){
        if(Released<0.) return .56;
        return (.56-.24*Stroke((Released-Lag)/1.1))*(1.-Stroke((Released-2.24-Lag)/(1.76-Lag)));
    };
    const bool Parked=Age>=CaptureTime;
    const double Transfer=Released>=0. ? Stroke((Age-4.1)/(CaptureTime-4.1)) : 0.;
    const double Power=Parked ? Hold(0.) :
        (.76*Stroke((Age+1.72)/1.65)+.24*Stroke((Age+.06)/.52)-.44*Stroke((Age-1.35)/3.85));
    Focus=(std::max)(Focus,Power+Transfer*(Hold(0.)-Power));
    // Lift the soft magnetic volume into the approaching tail, then bring it
    // down with the load. The timetable still uses the fixed brake marker.
    if(Age<3.10)
        Rise=(std::max)(Rise,1350.*Stroke((Age+1.72)/1.55)*(1.-Stroke((Age-1.35)/1.75)));
    for(int I=0;I<10;++I)
    {
        // The far bank braces first, keeping the mouth open on the approach.
        const double Near=Parked ? 0. : .5-.5*std::cos((18.+36.*I-Heading)*Radians);
        const auto Load=[&](double Link){
            const double Lag=.125*Link;
            if(Parked) return Hold(.25-Lag);
            const double Preload=.73-.22*Near;
            const double Brace=Preload*Slew((Age+1.72-.38*Near-Lag)/1.33);
            // The claw gives under load, followed by the elbow and root.
            // Decelerate the train inside the field, then take up the slack.
            const double T=Age-.19*Near-(.25-Lag);
            const double Yield=(.31-.15*Near)*Stroke((T+.09)/.51);
            const double TakeUp=(1.-Preload+.31-.15*Near)*Slew((T-.35)/1.04);
            const double Relax=.44*Stroke((Age-1.78-.30*Near-Lag)/2.82);
            const double Give=(.020+.012*Link)*Settle(Age-1.41-.16*Near-.5*Lag);
            const double Catch=Unit(Brace-Yield+TakeUp-Relax-Give);
            return Catch+Transfer*(Hold(.25-Lag)-Catch);
        };
        auto& P=Arms[I];
        P.Shoulder=(std::max)(P.Shoulder,Load(0.));
        P.Elbow=(std::max)(P.Elbow,Load(1.));
        P.Wrist=(std::max)(P.Wrist,Load(2.));
    }
}

void Grip::Guide(const Flight& F, int Slot, double Age, bool Direct, double Released)
{
    using namespace Detail;
    const bool Lowering=!Direct && Released>=0.;
    if((Lowering ? Released>=WheelsDown : Age<=-1.14 || Age>=4.52) ||
       F.Error!=Failure::None || Slot<0 || Slot>=SlotCount) return;
    const auto& R=F.Path;
    const double Rear=R.Cars>1 ? .5*(R.Ends[R.Cars-1]+R.Ends[R.Cars-2])-R.Nose : 0.;
    const auto Track=[&](int I,double Reach,double Pitch,double Pull,double Behind,double Contact){
        auto& P=Arms[I];
        const double Pole=Pitch+1.45*Settle(Contact);
        if(Reach>0. && (Reach>P.Reach || (Reach==P.Reach && Pole>P.Pitch))){
            P.Reach=Reach;
            P.Pitch=Pole;
            // The long link scoops in after the pole has rotated down. The
            // wrist phase alone is almost invisible from the ground.
            // Leave space at the inner rim when an already lowered shoulder
            // reaches under a parked load.
            P.Fore=.06+(Lowering ? .79 : .94)*Slew((Pitch-158.)/40.)-.038*Settle(Contact-.12);
        }
        if(Pull<=0. || Pull<P.Pull) return;
        const Pose Car=Lowering ? F.Release(Released,Slot,Behind) :
                       Age<0. ? F.Sample(F.Duration+Age,Behind) : F.Capture(Age,Slot,Behind,Direct);
        const Vec Point=Body(Car,Checks{});
        if(Pull==P.Pull && std::tie(Point.X,Point.Y,Point.Z)<=std::tie(P.Target.X,P.Target.Y,P.Target.Z)) return;
        P.Target=Point;
        P.Pull=Pull;
    };
    if(Lowering){
        // A waiting load is cradled by its own side. Follow the two ends
        // in order and let go before the wheels touch, even with other bays full.
        for(int J=0;J<R.Cars;++J){
            if(J!=0 && J!=R.Cars-1) continue;
            const double T=Released-.055*J;
            const double Reach=Stroke(T/1.06)*(1.-Stroke((T-1.90)/1.70));
            const double Pull=.60*Stroke((T-.14)/.76)*(1.-Stroke((T-2.05)/1.27));
            Track(Side(Slot)>0?J:9-J,Reach,182.+39.*Slew((T-.42)/1.86),Pull,J?Rear:0.,T-1.47);
        }
        return;
    }
    // Catch either side of the nose, then follow the cars through the mouth.
    // Each side can cradle a different train. The five pole shoes along a
    // side correspond to the five possible car centres in order of exit.
    const bool Left=Lateral(F.Entry,R)>0.;
    const double Feed=Stroke((Age-.06)/1.44);
    for(int J=0;J<2;++J){
        const double T=Age-.12*J;
        const double Reach=Stroke((T+1.14)/.96)*(1.-Stroke((T-.84)/.86));
        const double Pull=Stroke((T+.28)/.42)*(1.-Stroke((T-.74)/.86));
        Track(Left?1+2*J:8-2*J,Reach,150.+47.*Slew((T+.10)/1.42),Pull,Rear*Feed*(.35+.51*J),T);
    }
    for(int J=0;J<R.Cars;++J){
        const int Bank=Side(Slot)>0?J:9-J;
        const double Offset=J==0?0.:.5*(R.Ends[J-1]+R.Ends[J])-R.Nose;
        if(J==0 || J==4){
            const double T=Age-.12*J;
            const double Reach=Stroke((T-.42)/.90)*(1.-Stroke((T-2.78)/1.08));
            const double Pull=Stroke((T-.86)/.76)*(1.-Stroke((T-2.90)/.96));
            Track(Bank,Reach,168.+48.*Slew((T-1.13)/1.82),Pull,Offset,T-2.52);
        }else{
            // Brief handover down the flank. Avoid a permanent lattice
            // across the cars and keep the entrance clear for the dive.
            const double T=Age-1.71-.28*(J-1);
            const double Reach=Stroke(T/.77)*(1.-Stroke((T-1.08)/1.02));
            const double Pull=.82*Stroke(T/.46)*(1.-Stroke((T-.44)/.56));
            Track(Bank,Reach,172.+41.*Slew((T+.09)/1.33),Pull,Offset,T-.84);
        }
    }
}

bool CanLaunch(int Locomotives, int Wagons, bool HeadForward)
{
    return Locomotives == 1 && Wagons >= 0 && Wagons <= 4 && HeadForward;
}

void Route::AddCar(double CentreOffset)
{
    if(Cars>=static_cast<int>(Ends.size()))return;
    const double Front=Cars==0 ? 0. : Ends[Cars-1];
    Ends[Cars++]=2.*(Nose+CentreOffset)-Front;
}

bool Build(const Route& Path, Flight& Result, const Checks& Environment)
{
    using namespace Detail;
    const Route R = Path; // allow rebuilding Result in place from Result.Path
    Result = Flight{};
    Result.Path = R;
    if (!ValidVec(R.Start) || !ValidVec(R.End) || !std::isfinite(R.Length) ||
        !std::isfinite(R.HeadX) || !std::isfinite(R.Nose) || !std::isfinite(R.FixedPitch) ||
        !std::isfinite(R.StartYaw) || !std::isfinite(R.EndYaw) ||
        R.Nose <= 0.0 || R.Length <= R.Nose || R.Length < 2.0*R.Nose - 1.0 ||
        (R.FixedPitch != 0.0 && (R.FixedPitch < 8.0 || R.FixedPitch > 75.0)) ||
        !std::isfinite(Environment.Radius) || Environment.Radius < 0.0 ||
        !std::isfinite(Environment.CenterZ))
        return false;
    const double XMax=(std::max)(std::abs(R.HeadX+R.Nose),std::abs(R.HeadX+R.Nose-R.Length));
    // An off-centre consist that fits the rectangular deck may still clip
    // the circular receiver when shifted sideways to the outermost berth.
    if (XMax > DeckHalf+0.01 || std::hypot(XMax,BerthY)+Environment.Radius > InnerArmRadius)
    {
        Result.Error = Failure::TooLong;
        return false;
    }
    const double Direct = std::hypot(R.End.X-R.Start.X,R.End.Y-R.Start.Y);
    if (!std::isfinite(Direct) || Direct < 20000.0)
    {
        Result.Error = Failure::TooClose;
        return false;
    }
    // Editor and clearance previews have no train. Use the vanilla car length
    // in that case. In-game the same saved offsets feed survey and rendering.
    auto& Layout=Result.Path;
    if(!Layout.Cars)
    {
        Layout.Cars=std::clamp(int(std::round(R.Length/1600.)),1,5);
        for(int I=0;I<Layout.Cars;++I)Layout.Ends[I]=R.Length*(I+1)/Layout.Cars;
    }
    if(Layout.Cars<1 || Layout.Cars>5)return false;
    Layout.Ends[Layout.Cars-1]=Layout.Length;
    for(int I=0;I<Layout.Cars;++I)
        if(!(Layout.Ends[I]>(I ? Layout.Ends[I-1] : 0.)))return false;
    // Directly opposing trains along the exit axis also get separate sides.
    const double LateralStart=Lateral(R.Start,R);
    const Vec Offset=Sub(R.Start,R.End), Axis=Horizontal(R.EndYaw);
    const double SideCoordinate=std::abs(LateralStart)<1.0 ? Offset.X*Axis.X+Offset.Y*Axis.Y : LateralStart;
    const double Sign=SideCoordinate>0.0 ? 1.0 : -1.0;
    Result.Entry = Local(R,Sign*ImpactY,ImpactZ);
    const Vec D = Sub(Result.Entry,R.Start);
    const double Span = std::hypot(D.X,D.Y);
    Result.AimYaw = Unwrap(R.StartYaw, std::atan2(D.Y,D.X)/Radians);
    // Trace the final tangent backwards from the inner target to the
    // sphere. A fixed entry distance misses the surface at oblique angles.
    const Vec Gravity=Local(R,0.0,FieldZ);
    const Vec B=Sub(Result.Entry,Gravity);
    const Vec Forward=OnAxis({},Result.AimYaw,DivePitch,1.).Position;
    const double Projected=B.X*Forward.X+B.Y*Forward.Y+B.Z*Forward.Z;
    Result.Depth=Projected+std::sqrt(Projected*Projected+FieldRadius*FieldRadius-
                                    (B.X*B.X+B.Y*B.Y+B.Z*B.Z));
    Result.Shell=Sub(Result.Entry,Scale(Forward,Result.Depth));
    Result.EntrySpeed=3.0*Result.Depth/BlendTime;
    Result.LastStraight=R.Length-R.Nose+150.0;
    const double BaseSlope = 0.44 + 0.18*Unit((Span-20000.0)/15000.0);
    const double Cruise = LimitPitch(std::atan(BaseSlope + 3.0*(std::max)(0.0,R.End.Z-R.Start.Z)/Span)/Radians);
    // For a short hop, leave the longer straight tunnel near the receiving
    // height instead of forcing a tight bend back down immediately.
    const double ShortHeight=Result.Shell.Z-R.Start.Z-MaxLift-(Result.LastStraight+R.Nose)*DiveZ;
    const double Short = LimitPitch(std::asin(Unit((ShortHeight-200.0)/(StraightEndX-HingeX)))/Radians);
    const double First = Cruise-(std::max)(0.0,Cruise-Short)*(1.0-Unit((Span-25000.0)/14000.0));
    Result.Error = Failure::NoClearance;
    bool HadArc = false;
    // On short hops the lifted deck narrows the valid pitch interval.
    // Refine only the cheap analytic search, not the terrain sweeps.
    for (double Angle = R.FixedPitch != 0.0 ? R.FixedPitch : First; ;
         Angle = LimitPitch(Angle+(!HadArc && Direct<34000. ? 1. : 4.)))
    {
        Result.AimPitch = Angle;
        if (SolveArc(Result,Span,Direct))
        {
            HadArc = true;
            if (ClearStart(Result,Environment))
            {
                if (ClearTurn(Result,Environment))
                    for (int Slot=0; Slot<SlotCount; ++Slot)
                        if (ClearBerth(Result,Slot,Environment))
                            Result.SlotMask |= 1 << Slot;
                // A centre-line obstacle can forbid a shortcut without
                // making an otherwise valid side berth unusable.
                for(int Lane=0;Lane<2;++Lane){
                    if(!(Result.SlotMask & ((1<<Lane)|(1<<(Lane+2))))) continue;
                    for(int K=0;K<=40;++K){
                        if(Lane==1 && (Result.DirectMask&1) && WheelsDown*K/40.>=CenterTime){
                            Result.DirectMask|=2;
                            break;
                        }
                        if(!ClearCapture(Result,Environment,DescentStart+WheelsDown*K/40.,Lane,true)) break;
                        if(K==40) Result.DirectMask|=1<<Lane;
                    }
                }
                Result.Error = Result.SlotMask ? Failure::None : Failure::NoBerth;
                return Result.SlotMask != 0;
            }
        }
        if (R.FixedPitch != 0.0 || Angle >= 75.0) break;
    }
    if (!HadArc && Direct < 34000.0) Result.Error = Failure::TooClose;
    return false;
}

Motion Flight::Mechanism(double Alpha) const
{
    using namespace Detail;
    const double FirstLift = (std::min)(AimPitch, 15.0);
    // Lift, then turn, then open the field. Reverse to reset. No extended
    // hoop ever sweeps the surrounding factory during a turn.
    // The ram takes the load before the girder rotates. Overlap the two
    // cylinders so the beam does not come to rest halfway through its pitch.
    // Stay on the same surveyed path through the gantry, but spend the
    // extra time loading and rotating the deck. The slide retains its pace.
    const double A=Unit(Alpha/LockedAt)*.495;
    const double Load=.018*Stroke(A/.064)+.982*Slew((A-.054)/.25);
    return {(AimYaw-Path.StartYaw)*Slew((A-.135)/.36),
            FirstLift*Slew((A-.065)/.245)+(AimPitch-FirstLift)*Slew((A-.15)/.345),
            Unit((Alpha-UnfoldAt)/(FullOpen-UnfoldAt)),MaxLift*Load};
}
Vec RailSlide(double Extension)
{
    return {ExtensionLength*Detail::Stroke(Extension/.65),0.,80.*Detail::Stroke((Extension-.65)/.16)};
}
Underframe FrameAt(double Extension,double Lift)
{
    const double Drop=32.+227.*Detail::Stroke((Extension-.65)/.31);
    const double Lock=Detail::Stroke(Lift/(.016*MaxLift))*(1.-Detail::Stroke((Extension-.66)/.29));
    return {Drop,std::asin(Drop/356.)/Detail::Radians,442.6-69.*Lock};
}
Vec RingLocal(int Index,double Extension)
{
    const int I=std::clamp(Index,0,RingCount-1);
    const double Rest=-3500.+1400.*I;
    const double Open=RingFirstX+(RingLastX-RingFirstX)*I/(RingCount-1);
    const double J=Detail::JoinAt(I), XStart=RingStart(I), ZStart=.06+.05*I;
    return {Rest+(Open-Rest)*Detail::Stroke((Extension-XStart)/(J-XStart)),
            1040.-990.*Detail::Stroke((Extension-J)/.28),
            1140.+(RingZ-1140.)*Detail::Stroke((Extension-ZStart)/(J-ZStart))};
}
double RingX(int Index,double Extension) { return RingLocal(Index,Extension).X; }
Pose Flight::Ring(double Alpha,int Index) const
{
    const Motion M=Mechanism(Alpha);
    const Vec P=RingLocal(Index,M.Extension);
    return Detail::Tilted(*this,M,P.X,P.Z);
}
double Flight::RingTime(int Index,double BehindHead) const
{
    return TimeAt(RingX(Index)-Path.HeadX+BehindHead);
}
Motion Reset(const Flight& F, double SinceTailClear)
{
    return F.Mechanism(1.0-SinceTailClear/ResetTime);
}
Pose Flight::Aim(double Alpha, double BehindHead) const
{
    return Detail::Tilted(*this,Mechanism(Alpha),Path.HeadX-BehindHead);
}
double Flight::RailTravel() const { return StraightEndX-Path.HeadX; }
double Flight::Travel(double Seconds) const
{
    using namespace Detail;
    if (Seconds <= 0.0) return 0.0;
    if (Seconds >= Duration) return ArcLength;
    if (Seconds < Accel) return PeakSpeed*Accel*RampDistance(Seconds/Accel);
    if (Seconds > Duration-BrakeTime)
    {
        const double Left=Duration-Seconds;
        return ArcLength-EntrySpeed*Left-(PeakSpeed-EntrySpeed)*BrakeTime*RampDistance(Left/BrakeTime);
    }
    return PeakSpeed*(Seconds-Accel*0.5);
}
double Flight::TimeAt(double Distance) const
{
    double Lo = 0.0, Hi = Duration;
    if (Distance <= 0.0) return Lo;
    if (Distance >= ArcLength) return Hi;
    for (int I=0; I<33; ++I)
    {
        const double Mid = (Hi+Lo)*0.5;
        if (Travel(Mid) < Distance) Lo = Mid;
        else Hi = Mid;
    }
    return (Lo+Hi)*0.5;
}
Pose Flight::Sample(double Seconds, double BehindHead) const
{
    return Detail::Along(*this,Travel(Seconds)-BehindHead);
}
double Penetration(double Seconds)
{
    // Match the exterior tangent, speed and acceleration at entry. Keep
    // some forward travel in reserve while the consist starts its turn.
    const double U=Detail::Unit(Seconds/BlendTime),V=1.-U;
    return 1.-V*V*V*(1.-3.*U*U*V*V*V*V);
}
Pose Flight::Capture(double Seconds, int Slot, double BehindHead, bool Direct) const
{
    using namespace Detail;
    const double TurnT=Unit(Seconds/TurnEnd);
    const double Turn=TurnT+.32*TurnT*(1.-TurnT);
    const double Azimuth=ExitYaw(*this)-AimYaw;
    const double Steering=.35*Ease(Turn)+.65*Stroke(Turn);
    const double Yaw=AimYaw+Azimuth*Steering;
    const double U=Unit(Seconds/LevelEnd), S=U+.38*U*(1.-U);
    // Let the nose keep travelling as the rear swings into line. Recover
    // pitch early, then spend the last part of the stroke braking the tail.
    const double Levelled=.40*Ease(S)+.60*Stroke(S);
    const double Pitch=DivePitch*(1.-Levelled);
    // Start at the exact crossing speed, easing the inbound component to
    // zero while already turning and levelling. No stop or frozen pose.
    Vec Front=Blend(Shell,Entry,Penetration(Seconds));
    Front=Blend(Front,Local(Path,Side(Slot)*LaneY,ImpactZ),Stroke((Seconds-LaneStart)/(2.19-LaneStart)));
    // As the heading settles, keep the rear of the full consist above its
    // final longitudinal position and within the ring of articulated arms.
    const double Shift=(std::cos(Pitch*Radians)-DiveX)/(1.0-DiveX);
    Front=Add(Front,Scale(Horizontal(Path.EndYaw),(Path.HeadX+Path.Nose)*Shift));
    if(Direct){
        // Share the dive, levelling and couplers with the normal capture.
        // Drift only inwards while lowering, without a stop at berth height.
        const double T=Seconds-DescentStart;
        Front.Z-=ImpactZ*Stroke(T/WheelsDown);
        Front=Add(Front,Scale(Right(Path.EndYaw),-Side(Slot)*LaneY*Stroke(T/CenterTime)));
    }else{
        Front.Z+=(Level(Slot)-ImpactZ)*Stroke((Seconds-DescentStart)/(DescentEnd-DescentStart));
        // Peel off into the bay on a diagonal after clearing any occupied
        // upper train, while the vertical stroke still has speed.
        const double Slide=(Seconds-BerthStart)/(CaptureTime-BerthStart);
        Front=Add(Front,Scale(Right(Path.EndYaw),Side(Slot)*(BerthY-LaneY)*(.4*Ease(Slide)+.6*Stroke(Slide))));
    }
    if(Seconds<=0. || Seconds>=LevelEnd || Path.Cars<=1)
        return OnAxis(Front,Yaw,Pitch,-Path.Nose-BehindHead);

    // Bend at couplers. The leading vehicle responds first and the last car
    // keeps diving briefly. The fan falls to zero at both ends of each turn.
    const double YawFan=std::clamp(.20*Azimuth,-15.,15.)*4.*Steering*(1.-Steering);
    const double PitchFan=13.5*4.*Levelled*(1.-Levelled);
    const double Distance=Path.Nose+BehindHead;
    Vec Pin=Front;
    Pose Car{};
    double Start=0.,Correction=0.;
    for(int I=0;I<Path.Cars;++I)
    {
        const double Lead=.25*(Path.Cars-1-2*I);
        const double Y=Yaw+Lead*YawFan, P=Pitch+Lead*PitchFan;
        const double Length=Path.Ends[I]-Start;
        const Vec Axis=OnAxis({},Y,P,1.).Position;
        if((Distance>=Start && Distance<Path.Ends[I]) || (I==0&&Distance<0.) ||
           (I==Path.Cars-1&&Distance>=Start))
            Car={Sub(Pin,Scale(Axis,Distance-Start)),Y,P};
        Pin=Sub(Pin,Scale(Axis,Length));
        // Match the projection of the shortened bend to its final berth.
        Correction+=Length*(std::cos(P*Radians)-std::cos(Pitch*Radians));
        Start=Path.Ends[I];
    }
    Car.Position=Add(Car.Position,Scale(Horizontal(Path.EndYaw),Correction));
    return Car;
}
Pose Flight::Release(double Seconds, int Slot, double BehindHead) const
{
    using namespace Detail;
    const double Yaw=ExitYaw(*this);
    if(Seconds>=WheelsDown || Path.Cars==0)
        return Aligned(Path.End,Yaw,Path.HeadX-BehindHead);

    // Guide the pins, not the car meshes. The front tips down first, and
    // the last pin reaches the rail just before the existing handoff lock.
    // Higher bays clear the train below before the steep part of the drop.
    const double Start=Slot<2 ? .12 : .30;
    const double Lag=(Slot<2 ? .54 : .37)/8000.;
    const double Span=WheelsDown-Start-Lag*Path.Length;
    const auto Pin=[&](double D){
        const double Across=Stroke((Seconds-.20*D/8000.)/2.12);
        const double Down=Stroke((Seconds-Start-Lag*D)/Span);
        return Vec{0.,Side(Slot)*BerthY*(1.-Across),Level(Slot)*(1.-Down)};
    };
    const double D=Path.Nose+BehindHead;
    double X=Path.HeadX+Path.Nose, From=0.;
    Vec A=Pin(From);
    for(int I=0;I<Path.Cars;++I){
        const double To=Path.Ends[I], Length=To-From;
        const Vec B=Pin(To);
        const double DY=A.Y-B.Y,DZ=A.Z-B.Z;
        const double DX=std::sqrt((std::max)(0.,Length*Length-DY*DY-DZ*DZ));
        if(D<To || I==Path.Cars-1){
            const double U=(D-From)/Length;
            const Vec Pivot=Local(Path,A.Y-U*DY,A.Z-U*DZ);
            return {Add(Pivot,Scale(Horizontal(Yaw),X-U*DX)),
                    Yaw+std::atan2(DY,DX)/Radians,std::atan2(DZ,std::hypot(DX,DY))/Radians};
        }
        X-=DX;
        A=B;
        From=To;
    }
    return Aligned(Path.End,Yaw,Path.HeadX-BehindHead);
}
} // namespace SkyRailPlan

