#include "SkyRailTerminal.h"
#include "SkyRailPlan.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"

void ASkyRailTerminal::SetPart(int32 Index,const FVector& P,const FRotator& Rot)
{
    if(!Assemblies.IsEmpty()&&(bLauncher?(Index>=4&&Index<16):Index>=2)){
        const int Offset=Index-(bLauncher?4:2);
        Assemblies[Offset%Assemblies.Num()]->UpdateInstanceTransform(Offset/Assemblies.Num(),FTransform(Rot,P),false,false,true);
        return;
    }
    if(Parts.IsValidIndex(Index)&&Parts[Index]) Parts[Index]->SetRelativeLocationAndRotation(P,Rot,false,nullptr,ETeleportType::TeleportPhysics);
}
void ASkyRailTerminal::Animate(double Yaw,double Pitch,double Extension,double Pulse,double Lift,const SkyRailPlan::Grip* Grip)
{
    if(bLauncher&&bHasPose&&LastYaw==Yaw&&LastPitch==Pitch&&LastExtension==Extension&&LastPulse==Pulse&&LastLift==Lift)return;
    if(bLauncher){
        // Rigid links around the bearing and trunnion. All shifts are in the
        // local rail frame. The barrel follows the pin, never a scaled bone.
        const FRotator Az(0,Yaw,0), Aim(Pitch,Yaw,0);
        const FTransform Table(Az);
        const FTransform Girder(Aim,Table.TransformPosition(FVector(SkyRailPlan::HingeX,0,600+Lift)));
        SetPart(1,FVector::ZeroVector,Az);
        SetPart(2,Girder.GetLocation(),Aim);
        SetPart(3,Girder.GetLocation(),Aim);
        // A single rigid insert slides out of the girder, then rises through
        // the final 80 cm until its rail heads are flush with the launch bed.
        const auto Slide=SkyRailPlan::RailSlide(Extension);
        const FVector Rail=Girder.TransformPosition(FVector(Slide.X,Slide.Y,Slide.Z-80.));
        SetPart(20,Rail,Aim);
        if(Hardware.Num()==3){
            const auto Frame=SkyRailPlan::FrameAt(Extension,Lift);
            const FTransform Chords(Aim,Rail+Aim.RotateVector(FVector(0,0,-84.-Frame.Drop)));
            Hardware[0]->UpdateInstanceTransform(0,Chords,false,false,true);
            for(int32 Side=0;Side<2;++Side){
                const double Sign=Side?-1.:1.;
                const FTransform Jaw(FRotator(0,Side*180.,0),FVector(872.,Sign*Frame.JawY,0.));
                Hardware[2]->UpdateInstanceTransform(Side,Jaw*Girder,false,false,true);
                for(int32 End=0;End<2;++End){
                    FTransform Link(FRotator(Frame.BracePitch,End*180.,0),FVector(End?-23.:23.,176.*Sign,0.));
                    for(int32 Bay=0;Bay<12;++Bay){
                        Link.SetLocation(FVector(200.+800.*Bay+(End?-23.:23.),176.*Sign,0.));
                        Hardware[1]->UpdateInstanceTransform(4*Bay+2*Side+End,Link*Chords,false,false,true);
                    }
                }
            }
        }
        for(int Stage=1;Stage<=4;++Stage)
            SetPart(20+Stage,FVector(0.,0.,Lift*Stage*.25),Az);
        const FRotator Opposite(Pitch,Yaw,180.);
        for(int i=0;i<SkyRailPlan::RingCount;i++){
            const auto C=SkyRailPlan::RingLocal(i,Extension);
            const double X=C.X-SkyRailPlan::HingeX;
            SetPart(4+2*i,Girder.TransformPosition(FVector(X, C.Y,C.Z)),Aim);
            SetPart(5+2*i,Girder.TransformPosition(FVector(X,-C.Y,C.Z)),Opposite);
            if(!Assemblies.IsEmpty()){
                const double D=FMath::Abs(Pulse-double(i+1));
                const double Join=1.-FMath::SmoothStep(50.,192.,C.Y);
                const float Light=float(.82+Join*2.1+13.*Join*FMath::Max(0.,1.-D));
                // M_SR_Signal uses a shared 1.7 multiplier for all hardware.
                Assemblies[0]->SetCustomDataValue(i*2,0,Light/1.7f,false);
                Assemblies[0]->SetCustomDataValue(i*2+1,0,Light/1.7f,false);
            }
        }
        for(int i=0;i<2;i++){
            const double Y=i?660.:-660.;
            const auto A=Table.TransformPosition(FVector(-3600,Y,400));
            const auto B=Girder.TransformPosition(FVector(3700,Y,-85));
            const auto Direction=(B-A).Rotation();
            SetPart(16+2*i,A,Direction);SetPart(17+2*i,B,Direction);
        }
    }
    else{
        // Each link has a local +X long axis, with its pivot at the root pin.
        // Derive the next joint from the previous pin, including the field tip.
        for(int i=0;i<10;i++){
            const double A=18.+36.*i;
            const FVector Root=FRotator(0,A,0).RotateVector(FVector(5300,0,750));
            const auto P=Grip ? Grip->Arms[i] : SkyRailPlan::Petal{};
            const FRotator Upper(P.UpperAngle(),A,0);
            const FRotator Fore(P.ForeAngle(),A,0);
            const FRotator Claw(P.TipAngle(),A,0);
            const FVector Elbow=Root+Upper.Vector()*2400.;
            const FVector Wrist=Elbow+Fore.Vector()*3200.;
            SetPart(2+3*i,Root,Upper);
            SetPart(3+3*i,Elbow,Fore);
            SetPart(4+3*i,Wrist,Claw);
            GuideSockets[i]=Wrist+Claw.Vector()*1050.;
            if(Hardware.Num()==2){
                const FTransform Hub(FRotator(0,A,0),Root), Lower(Upper,Root), Top(Fore,Elbow);
                const auto Stroke=[this](int32 Index,const FVector& First,const FVector& End){
                    const FRotator Along=(End-First).Rotation();
                    Hardware[0]->UpdateInstanceTransform(Index,FTransform(Along,First),false,false,true);
                    Hardware[1]->UpdateInstanceTransform(Index,FTransform(Along,End),false,false,true);
                };
                for(int32 Side=0;Side<2;++Side){
                    const double Sign=Side?-1.:1.;
                    Stroke(i*4+Side*2,Hub.TransformPosition(FVector(477,583*Sign,-213)),
                           Lower.TransformPosition(FVector(1097,583*Sign,-123)));
                    Stroke(i*4+Side*2+1,Lower.TransformPosition(FVector(1600,542*Sign,110)),
                           Top.TransformPosition(FVector(850,542*Sign,116)));
                }
            }
        }
        if(Energy){
            const double Focus=Grip ? Grip->Focus : 0.;
            Energy->SetScalarParameterValue(TEXT("Opacity"),.35f+float(Focus)*.5f);
            Energy->SetScalarParameterValue(TEXT("Pulse"),.57f+float(Focus)*1.42f);
        }
    }
    for(const auto& Group:Assemblies)Group->MarkRenderInstancesDirty();
    for(const auto& Group:Hardware)Group->MarkRenderInstancesDirty();
    bHasPose=1;
    LastYaw=Yaw;LastPitch=Pitch;LastExtension=Extension;LastPulse=Pulse;LastLift=Lift;
}
