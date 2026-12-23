#include "SkyRailEffects.h"
#include "SkyRailPlan.h"
#include "SkyRailTerminal.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "FGGameUserSettings.h"
#include "GameFramework/Actor.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWaveProcedural.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace SkyRailFX
{
    using SkyRailPlan::Phase;
    constexpr float Range = 26000.f;
    constexpr float CorridorRange = 43000.f;
    constexpr float Earshot = 16500.f;
    constexpr float CaptionRange = 10500.f;
    const FLinearColor Blue(.020f, .521f, 1.f);
    const FLinearColor Ice(.407f, .947f, 1.f);
    const FLinearColor Steam(.72f, .89f, .98f);
    constexpr const TCHAR* RingPath = TEXT("/SkyRail/SM_SR_Ripple.SM_SR_Ripple");
    constexpr const TCHAR* BeamPath = TEXT("/Engine/BasicShapes/Cylinder.Cylinder");
    constexpr const TCHAR* MistPath = TEXT("/Engine/BasicShapes/Sphere.Sphere");
    constexpr const TCHAR* HaloMesh = TEXT("/SkyRail/SM_SR_Halo.SM_SR_Halo");
    constexpr const TCHAR* HaloPath = TEXT("/SkyRail/M_SR_Halo.M_SR_Halo");
    constexpr const TCHAR* FieldPath = TEXT("/SkyRail/M_SR_Field.M_SR_Field");

    float Sat(double V) { return static_cast<float>(FMath::Clamp(V, 0., 1.)); }

    AActor* SpawnVisual(AActor* Anchor)
    {
        FActorSpawnParameters Args;
        Args.Owner = Anchor;
        Args.ObjectFlags |= RF_Transient;
        Args.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        auto* Result = Anchor->GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Args);
        if (IsValid(Result)) Result->SetActorEnableCollision(false);
        return Result;
    }

    FTransform Frame(const SkyRailPlan::Pose& P)
    {
        return FTransform(FRotator(P.Pitch, P.Yaw, 0.),
            FVector(P.Position.X, P.Position.Y, P.Position.Z));
    }

    // A few instanced primitives per visible flight. Create lazily and reuse
    // the same instance buffer while an effect is active.
    struct FBatch
    {
        TWeakObjectPtr<UInstancedStaticMeshComponent> Mesh;
        TWeakObjectPtr<UMaterialInstanceDynamic> Material;
        TArray<FTransform> Poses;
        bool bMissing = false;

        void Segment(const FVector& A, const FVector& B, double Radius)
        {
            const FVector Axis = B - A;
            const double Length = Axis.Size();
            if (Length < 1. || Radius < .1) return;
            // Engine cylinder is 100 cm across and 100 cm along local Z.
            Poses.Emplace(FQuat::FindBetweenNormals(FVector::UpVector, Axis / Length),
                (A+B)*.5, FVector(Radius/50., Radius/50., (Length+Radius)/100.));
        }

        void Draw(AActor* Owner, const TCHAR* Shape, const TCHAR* Surface,
                  FLinearColor Tint, float Energy, float Opacity = 1.f)
        {
            if (Poses.IsEmpty() || !Owner || bMissing)
            {
                if (Mesh.IsValid() && Mesh->IsVisible()) Mesh->SetVisibility(false);
                Poses.Reset();
                return;
            }
            if (!Mesh.IsValid() || !Material.IsValid())
            {
                auto* Geometry = LoadObject<UStaticMesh>(nullptr, Shape, nullptr, LOAD_NoWarn);
                auto* Parent = LoadObject<UMaterialInterface>(nullptr, Surface, nullptr, LOAD_NoWarn);
                if (!Geometry || !Parent)
                {
                    UE_LOG(LogTemp, Warning, TEXT("[SkyRail] Missing local effect %s / %s"), Shape, Surface);
                    bMissing = true;
                    Poses.Reset();
                    return;
                }
                auto* C = NewObject<UInstancedStaticMeshComponent>(Owner, NAME_None, RF_Transient);
                C->SetMobility(EComponentMobility::Movable);
                C->SetGenerateOverlapEvents(false);
                C->SetCanEverAffectNavigation(false);
                C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                C->SetCastShadow(false);
                C->SetStaticMesh(Geometry);
                auto* M = UMaterialInstanceDynamic::Create(Parent, C);
                C->SetMaterial(0, M);
                C->RegisterComponent();
                Mesh = C;
                Material = M;
            }
            Material->SetVectorParameterValue(TEXT("Tint"), Tint);
            Material->SetScalarParameterValue(TEXT("Pulse"), Energy);
            if (Surface == FieldPath){
                Material->SetScalarParameterValue(TEXT("Opacity"), Opacity);
                Material->SetScalarParameterValue(TEXT("Feather"), Shape==MistPath && Tint==Steam ? 1.f : 0.f);
            }
            if (Mesh->GetInstanceCount() == Poses.Num())
                Mesh->BatchUpdateInstancesTransforms(0, Poses, true, true, true);
            else
            {
                Mesh->ClearInstances();
                Mesh->AddInstances(Poses, false, true, false);
            }
            if (!Mesh->IsVisible()) Mesh->SetVisibility(true);
            Poses.Reset();
        }

        void Hide()
        {
            Poses.Reset();
            if (Mesh.IsValid() && Mesh->IsVisible()) Mesh->SetVisibility(false);
        }
    };

    // A short burst from a pressure relief valve. Ages are derived from
    // the job clock so a hitch never accumulates late particles.
    void Vent(FBatch& Fog,const FVector& Valve,const FVector& Away,double Age,double PhaseOffset)
    {
        if(Age<=0.||Age>=1.)return;
        for(int N=0;N<6;++N){
            const double T=(Age-N*.073)/.635;
            if(T<=0.||T>=1.)continue;
            const double R=FMath::Sin(UE_DOUBLE_PI*T)*(.72+T*2.05);
            const FVector P=Valve+Away*(39.+(445.+N*13.)*(T-.43*T*T))
                +FVector::UpVector*(175.*T*T+41.*T*FMath::Sin(N*4.7+PhaseOffset));
            Fog.Poses.Emplace(Away.Rotation(),P,FVector(R*1.63,R,R*(.65+T*.56)));
        }
    }

    // One tiny discharge across each insulating gap. Both ends follow the
    // physical pole shoes. Never connect the halves through the train aisle.
    void Arc(FBatch& Batch, const FTransform& Root, double HalfGap, double Age,
             int32 Pair, int32 Pole, double Radius)
    {
        const double Seed = FMath::FloorToDouble(Age*34.)+5.7*Pair+8.*Pole;
        const FVector A(0.,-HalfGap,820.*Pole), B(0.,HalfGap,820.*Pole);
        FVector Last = Root.TransformPosition(A);
        for (int32 I=1; I<=6; ++I)
        {
            FVector V = FMath::Lerp(A, B, I/6.);
            if (I < 6)
                V += FVector(11.*FMath::Sin(I*2.46+Seed), 3.*FMath::Sin(I*5.8+Seed),
                             15.*FMath::Cos(I*2.72-Seed));
            const FVector Next = Root.TransformPosition(V);
            Batch.Segment(Last, Next, Radius);
            Last = Next;
        }
    }

    enum class Cue : uint8 { Charge, Depart, Capture, Settle, Silent };
    constexpr int32 SampleRate = 22050;
    constexpr float CaptureLength = static_cast<float>(SkyRailPlan::CaptureTime);
    constexpr float SettleLength = static_cast<float>(SkyRailPlan::ReleaseTime);
    constexpr float Lengths[] = { static_cast<float>(SkyRailPlan::PrepTime), 1.1f, CaptureLength, SettleLength };

    // Both rendering and the pre-mixed charge clip use the same point on the
    // closing mechanism. Locate a 170 cm gap once, without duplicating easing
    // curves or hard-coding a time that would break with another prep length.
    const std::array<double,SkyRailPlan::RingCount>& Ignitions()
    {
        static const auto Times = [] {
            std::array<double,SkyRailPlan::RingCount> Result{};
            for (int32 I=0; I<SkyRailPlan::RingCount; ++I)
            {
                double Lo=0., Hi=1.;
                for (int32 J=0; J<16; ++J)
                {
                    const double Mid = (Lo+Hi)*.5;
                    if (SkyRailPlan::RingLocal(I,Mid).Y>85.) Lo=Mid;
                    else Hi=Mid;
                }
                Result[I]=SkyRailPlan::PrepTime*(SkyRailPlan::UnfoldAt+(SkyRailPlan::FullOpen-SkyRailPlan::UnfoldAt)*Hi);
            }
            return Result;
        }();
        return Times;
    }

    // Local excerpts of recorded machinery. Each sample is a mono signed
    // 16-bit stream in the client pak, edited offline and read once.
    TArray<int16> Recording(const TCHAR* Name)
    {
        const FString Path=FPaths::ProjectDir()/TEXT("Mods/SkyRail/Resources/Audio")/Name;
        TArray<uint8> Bytes;
        TArray<int16> Samples;
        if(FFileHelper::LoadFileToArray(Bytes,*Path) && Bytes.Num() && Bytes.Num()%2==0)
        {
            Samples.SetNumUninitialized(Bytes.Num()/2);
            FMemory::Memcpy(Samples.GetData(),Bytes.GetData(),Bytes.Num());
        }
        else UE_LOG(LogTemp,Warning,TEXT("SkyRail missing audio %s"),Name);
        return Samples;
    }

    void MixAt(TArray<int16>& Bus,const TArray<int16>& Sample,double Seconds,float Gain)
    {
        const int32 Start=FMath::Max(0,FMath::RoundToInt(Seconds*SampleRate));
        const int32 Count=FMath::Min(Sample.Num(),Bus.Num()-Start);
        for(int32 J=0;J<Count;++J)
        {
            auto& Out=Bus[Start+J];
            Out=static_cast<int16>(FMath::Clamp(Out+Gain*Sample[J],-31700.f,31700.f));
        }
    }

    const TArray<int16>& Waveform(Cue Which)
    {
        static constexpr const TCHAR* Names[]={
            TEXT("charge.s16le"),TEXT("depart.s16le"),TEXT("capture.s16le"),TEXT("settle.s16le")};
        static TArray<int16> Cached[4];
        const int32 Index=static_cast<int32>(Which);
        auto& Samples=Cached[Index];
        if(!Samples.IsEmpty()) return Samples;
        Samples=Recording(Names[Index]);
        Samples.SetNumZeroed(FMath::RoundToInt(SampleRate*Lengths[Index]));
        if(Which==Cue::Charge)
        {
            const auto Latch=Recording(TEXT("latch.s16le"));
            for(int32 I=0;I<SkyRailPlan::RingCount;++I)
                MixAt(Samples,Latch,Ignitions()[I],.65f+.05f*I);
            for(int32 I=0;I<384;++I)
                Samples[Samples.Num()-1-I]=int16(Samples[Samples.Num()-1-I]*(I/384.f));
        }
        return Samples;
    }

    // The three pairs behind the nose have already locked during closing.
    // Only the pairs actually crossed by the nose fire again on departure.
    struct FCorridor
    {
        static constexpr int32 Count = SkyRailPlan::RingCount;
        std::array<double, Count> Pass{};
        TArray<int16> PulseTrain;
        FTransform First, Last;
        FBatch Flash, Lines, Streaks;
        bool bReady = false;

        void Prime(const SkyRailPlan::Flight& Flight)
        {
            if (bReady) return;
            for (int32 I=0; I<Count; ++I) Pass[I] = Flight.RingTime(I, -Flight.Path.Nose);
            First = Frame(Flight.Ring(1., 0));
            Last = Frame(Flight.Ring(1., Count-1));
            bReady = true;
        }

        const TArray<int16>& Salvo()
        {
            if (!PulseTrain.IsEmpty()) return PulseTrain;
            const auto& Rush = Waveform(Cue::Depart);
            const int32 Exit = FMath::RoundToInt(static_cast<float>(Pass.back()) * SampleRate);
            PulseTrain.SetNumZeroed(Exit + Rush.Num());
            FMemory::Memcpy(PulseTrain.GetData()+Exit, Rush.GetData(), Rush.Num()*sizeof(int16));
            static const auto Passing=Recording(TEXT("passing.s16le"));
            MixAt(PulseTrain,Passing,0.,.66f);
            for(int32 I=0;I<Count;++I)
                if(Pass[I]>0.) MixAt(PulseTrain,Passing,Pass[I],.63f+.04f*I);
            return PulseTrain;
        }

        void Hide()
        {
            Flash.Hide(); Lines.Hide(); Streaks.Hide();
        }

        void Draw(AActor* Owner, const SkyRailPlan::Flight& Flight,
                  const SkyRailPlan::Job& Job, double Now, double ViewDistance)
        {
            const bool bAiming = Job.State==Phase::Reserved;
            const double T = bAiming ? Now-Job.GrantedAt-SkyRailPlan::PrepTime : Now-Job.LaunchedAt;
            // Do not replay contacts backwards when the mechanism retracts.
            const float Power=Sat((Flight.TailClear-T)/.055)*Sat((CorridorRange-ViewDistance)/5800.);
            if (Power<.001f || !Owner || T+SkyRailPlan::PrepTime<Ignitions().front()) { Hide(); return; }
            const double Alpha=Job.Alpha(Now);
            const double Extension=Flight.Mechanism(Alpha).Extension;
            const float Far = Sat((ViewDistance-12500.)/16500.);
            const double Width = 1.+.82*Far;
            FTransform Prev=FTransform::Identity;
            bool bPrevLocked=false;
            for (int32 I=0; I<Count; ++I)
            {
                const double Age=T+SkyRailPlan::PrepTime-Ignitions()[I];
                if (Age<0.) break;
                const auto Coil=Frame(Flight.Ring(Alpha,I));
                const double HalfGap=SkyRailPlan::RingLocal(I,Extension).Y;
                if (HalfGap<=85.1 && Age<.132)
                {
                    const double Spark=(4.8+1.1*FMath::Sin(Age*191.))*Width*Sat((.132-Age)/.055);
                    Arc(Streaks,Coil,HalfGap,Age,I,1,Spark);
                    Arc(Streaks,Coil,HalfGap,Age,I,-1,Spark);
                }

                // A continuous optical pulse is possible only after BOTH
                // sides have reached their final mechanical seating position.
                const bool bLocked=HalfGap<=50.01;
                const double Hit=T-Pass[I];
                if (bLocked && Age<.154)
                    Flash.Poses.Emplace(Coil.GetRotation(),Coil.GetLocation(),FVector(7.04));
                else if (bLocked && !bAiming && Pass[I]>0. && Hit>-.035 && Hit<.125)
                {
                    const double Wave=Sat((Hit+.035)/.16);
                    Flash.Poses.Emplace(Coil.GetRotation(),
                        Coil.TransformPosition(FVector(Wave*209.-62.,0.,0.)),FVector(7.04-.21*FMath::Sin(UE_DOUBLE_PI*Wave)));
                    // Restrike only the pair being crossed, at lower current
                    // than the closing pulse. Never stack two pairs in the cab.
                    if (Hit>=-.025 && Hit<.083 && (I==Count-1 || T<Pass[I+1]-.025))
                    {
                        const double Spark=(2.9+.45*FMath::Cos(Hit*197.))*Width*Sat((.083-Hit)/.043);
                        Arc(Streaks,Coil,HalfGap,Hit+.025,I,1,Spark);
                        Arc(Streaks,Coil,HalfGap,Hit+.025,I,-1,Spark);
                    }
                }

                // Four tangent guides per span. The two ends of a guide
                // share a fixed side and height, so none can cross the bore.
                if (bLocked && bPrevLocked)
                {
                    for (int32 K=0; K<4; ++K)
                    {
                        const FVector Offset(0.,(K&1)?552.:-552.,(K&2)?502.:-502.);
                        const FVector A=Prev.TransformPosition(Offset);
                        const FVector B=Coil.TransformPosition(Offset);
                        Lines.Segment(A,B,4.8*Width);
                        const double Flow=FMath::Frac(5.+T*1.91-.164*I+.47*K);
                        const double Length=.10+.055*FMath::Sin(Flow*UE_DOUBLE_PI);
                        Streaks.Segment(FMath::Lerp(A,B,Flow*(1.-Length)),
                            FMath::Lerp(A,B,Length+Flow*(1.-Length)),6.5*Width);
                    }
                }
                Prev=Coil;
                bPrevLocked=bLocked;
            }
            Flash.Draw(Owner,RingPath,FieldPath,Ice,4.7f,.76f*Power);
            Lines.Draw(Owner,BeamPath,FieldPath,Blue,2.45f+.9f*Far,(.36f+.18f*Far)*Power);
            Streaks.Draw(Owner,BeamPath,FieldPath,Ice,4.f,.8f*Power);
        }
    };

    struct FSpeaker
    {
        TWeakObjectPtr<UAudioComponent> Sound;
        Cue Active = Cue::Silent;

        void Stop()
        {
            if (Sound.IsValid()) Sound->FadeOut(.045f, 0.f);
            Sound.Reset();
            Active = Cue::Silent;
        }

        void Play(UWorld* World, Cue Which, double Age, const FVector& Where, const FVector& Eye,
                  FCorridor& Tunnel)
        {
            if (Which == Cue::Silent || !World->AllowAudioPlayback() ||
                FVector::DistSquared(Eye, Where) > FMath::Square(Earshot))
            {
                Stop();
                return;
            }
            if (Active == Which)
            {
                if (Sound.IsValid()) Sound->SetWorldLocation(Where);
                return;
            }
            Stop();
            Active = Which;
            const double FinalHit = Which == Cue::Depart ? Tunnel.Pass.back() : 0.;
            const float Duration = Lengths[static_cast<int32>(Which)] + static_cast<float>(FinalHit-Age);
            if (Duration <= .04f || (Which == Cue::Depart && Age > FinalHit+.25)) return;

            float Volume = .56f;
            if (const UFGGameUserSettings* Settings = UFGGameUserSettings::GetFGGameUserSettings();
                Settings && Settings->HasInitialized())
            {
                const FVariant Level = Settings->GetOptionValue(TEXT("RTPC.Menu_Volume_Master"), FVariant(1.f));
                if (Level.GetType() == EVariantTypes::Float)
                    Volume *= Sat(Level.GetValue<float>());
            }
            if (Volume < .001f) return;
            const auto& PCM = Which == Cue::Depart ? Tunnel.Salvo() : Waveform(Which);
            const int32 First = FMath::Clamp(FMath::RoundToInt(static_cast<float>(Age)*SampleRate), 0, PCM.Num()-1);
            auto* Wave = NewObject<USoundWaveProcedural>();
            Wave->SetSampleRate(static_cast<uint32>(SampleRate));
            Wave->NumChannels = 1;
            Wave->Duration = Duration;
            Wave->bLooping = false;
            Wave->QueueAudio(reinterpret_cast<const uint8*>(PCM.GetData()+First),
                (PCM.Num()-First) * sizeof(int16));

            auto* Falloff = NewObject<USoundAttenuation>(Wave);
            auto& Attenuation = Falloff->Attenuation;
            Attenuation.bAttenuate = true;
            Attenuation.bSpatialize = true;
            Attenuation.AttenuationShapeExtents = FVector(2600.,0.,0.);
            Attenuation.FalloffDistance = Earshot - 2600.f;
            Sound = UGameplayStatics::SpawnSoundAtLocation(World, Wave, Where,
                FRotator::ZeroRotator, Volume, 1.f, 0.f, Falloff);
        }
    };

    enum class Notice : uint8 { Launch, Received, Held, Landed };
    struct FNotice
    {
        TWeakObjectPtr<UGameViewportClient> Viewport;
        TSharedPtr<SWidget> Text;
        double Began = 0.;
        int32 Seen = 0;

        void Clear()
        {
            if (Text.IsValid() && Viewport.IsValid())
                Viewport->RemoveViewportWidgetContent(Text.ToSharedRef());
            Text.Reset();
        }

        void Tick(double Now)
        {
            if (!Text.IsValid()) return;
            const double Age = Now - Began;
            if (Age < 0. || Age > 3.6) { Clear(); return; }
            Text->SetRenderOpacity(Sat(Age/.17)*Sat((3.6-Age)/.36));
        }

        void Say(UWorld* World, double Now, Notice Event)
        {
            const int32 Id = static_cast<int32>(Event);
            const int32 Bit = 1 << Id;
            if (Seen & Bit) return;
            Seen |= Bit;
            auto* VP = World->GetGameViewport();
            if (!VP || Text.IsValid()) return;
            // Only a single nearby flight can address this local player.
            static TWeakObjectPtr<UGameViewportClient> LastVP;
            static TWeakPtr<SWidget> Current;
            static double LastTime = -100.;
            const double Clock = FPlatformTime::Seconds();
            if (LastVP.Get() == VP && (Current.IsValid() || Clock - LastTime < 10.)) return;

            static const TCHAR* const Chinese[] = {
                TEXT("我们已将部分拥堵转移至空中。"),
                TEXT("您已抵达目的地。抵达地面属于另一项服务。"),
                TEXT("降落许可正在排队。感谢您保持悬浮。"),
                TEXT("重力服务正在恢复。请做好工作的准备。")
            };
            static const TCHAR* const English[] = {
                TEXT("Some congestion has been moved to the sky."),
                TEXT("You have arrived. Ground access is a separate service."),
                TEXT("Landing clearance is queued. Thank you for staying airborne."),
                TEXT("Gravity is returning. Prepare to resume work.")
            };
            const bool ZH = FInternationalization::Get().GetCurrentLanguage()->GetTwoLetterISOLanguageName() == TEXT("zh");
            const FString Line = FString(TEXT("FICSIT   /   ")) + (ZH ? Chinese[Id] : English[Id]);
            Text = SNew(SOverlay).Visibility(EVisibility::HitTestInvisible)
                + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Bottom).Padding(28.f,0.f,28.f,132.f)
                [
                    SNew(SScaleBox).Stretch(EStretch::ScaleToFitX).StretchDirection(EStretchDirection::DownOnly)
                    [
                        SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush(TEXT("WhiteBrush")))
                        .BorderBackgroundColor(FLinearColor(.009f,.011f,.013f,.82f)).Padding(FMargin(18.f,7.f))
                        [
                            SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"),17))
                            .ColorAndOpacity(FLinearColor(.99f,.96f,.88f)).Text(FText::FromString(Line))
                        ]
                    ]
                ];
            Began = Now;
            Viewport = VP;
            LastVP = VP;
            LastTime = Clock;
            Current = Text;
            Text->SetRenderOpacity(.06f);
            VP->AddViewportWidgetContent(Text.ToSharedRef(), 9);
        }
    };
}

struct FSkyRailEffectsState
{
    TWeakObjectPtr<AActor> Proxy;
    SkyRailFX::FBatch Rings, Trail, Mist, Sparks;
    SkyRailFX::FSpeaker Speaker;
    SkyRailFX::FNotice Caption;
    SkyRailFX::FCorridor Tunnel;

    ~FSkyRailEffectsState()
    {
        Caption.Clear();
        Speaker.Stop();
        if (Proxy.IsValid()) Proxy->Destroy();
    }

    void Hide()
    {
        Rings.Hide(); Trail.Hide(); Mist.Hide(); Sparks.Hide();
        Tunnel.Hide();
        Speaker.Stop();
    }

    AActor* EnsureProxy(AActor* Anchor)
    {
        if (!Proxy.IsValid()) Proxy = SkyRailFX::SpawnVisual(Anchor);
        return Proxy.Get();
    }
};

FSkyRailEffects::FSkyRailEffects() = default;
FSkyRailEffects::~FSkyRailEffects() = default;
FSkyRailEffects::FSkyRailEffects(FSkyRailEffects&&) noexcept = default;
FSkyRailEffects& FSkyRailEffects::operator=(FSkyRailEffects&&) noexcept = default;

void FSkyRailEffects::End()
{
    State.Reset();
}

void FSkyRailEffects::Update(AActor* Anchor, const SkyRailPlan::Job& Job,
    const SkyRailPlan::Flight& Flight, double Now, const TArray<FTransform>& Poses)
{
    using namespace SkyRailFX;
    if (!IsValid(Anchor) || !Anchor->GetWorld() || Anchor->GetNetMode() == NM_DedicatedServer ||
        Job.State == Phase::Waiting || Job.State == Phase::Departing) { End(); return; }
    UWorld* World = Anchor->GetWorld();
    APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(World, 0);
    if (!IsValid(Camera)) { End(); return; }

    const FVector Eye = Camera->GetCameraLocation();
    const FTransform Head = Poses.IsEmpty() ? Frame(Job.At(Flight, Now)) : Poses[0];
    const FVector Centre = Head.TransformPosition(FVector(0.,0.,335.));
    const double Distance = FVector::Dist(Eye, Centre);
    if (State) State->Caption.Tick(Now);
    // A fast head may already be hundreds of metres away while an observer
    // beside the launcher is still seeing the pressure wave and vapour.
    const bool bLaunching = Job.State == Phase::Reserved ||
        (Job.State == Phase::Flying && Now-Job.LaunchedAt < Flight.TailClear+1.10);
    const double TunnelDistance = bLaunching ? FVector::Dist(Eye,
        Frame(Flight.Ring(Job.Alpha(Now), SkyRailPlan::RingCount/2)).GetLocation()) : CorridorRange;
    const bool bCorridor = TunnelDistance < CorridorRange;
    if ((Distance > Range && !bCorridor) ||
        (Job.State == Phase::Reserved && Now < Job.GrantedAt))
    {
        if (State) State->Hide();
        return;
    }
    if (!State) State = MakeUnique<FSkyRailEffectsState>();
    FSkyRailEffectsState& FX = *State;
    const bool bNear = Distance < CaptionRange;
    const double Rear = Flight.Path.Length - Flight.Path.Nose;
    if (bCorridor || Job.State==Phase::Flying) FX.Tunnel.Prime(Flight);
    Cue Sound = Cue::Silent;
    FVector SoundAt = Centre;
    double SoundAge = 0.;
    float RingAlpha = 0.f, WakeAlpha = 0.f, Vapour = 0.f;

    if (Job.State == Phase::Reserved)
    {
        const double T = Now-Job.GrantedAt;
        if (T < SkyRailPlan::PrepTime)
        {
            Sound = Cue::Charge;
            SoundAge = T;
            const double Relief=T-SkyRailPlan::PrepTime*SkyRailPlan::LockedAt+.17;
            if(Distance<Range && Relief>0. && Relief<1.1){
                const double Alpha=Job.Alpha(Now);
                const auto Pin=Frame(Flight.Aim(Alpha,Flight.Path.HeadX+900.));
                const FRotator Turn(0.,Pin.Rotator().Yaw,0.);
                const auto Start=Flight.Path.Start;
                const FVector RailZero(Start.X,Start.Y,Start.Z);
                for(int S : {-1,1}){
                    const FVector Base=RailZero+Turn.RotateVector(FVector(-3600,S*660,-200));
                    const FVector Top=Pin.TransformPosition(FVector(0,S*660,-85));
                    const FVector Out=Turn.RotateVector(FVector(0.,S,0.));
                    Vent(FX.Mist,Base+(Top-Base).GetSafeNormal()*2430.+Out*107.,Out,
                         Relief-(S>0?.09:0.),Alpha+S*1.24);
                }
                Vapour=.29f;
            }
            const auto& Times=Ignitions();
            if (bCorridor && T>Times.front()-.36)
            {
                const double Along=Sat((T-Times.front())/(Times.back()-Times.front()));
                const FVector Sweep=FMath::Lerp(FX.Tunnel.First.GetLocation(),FX.Tunnel.Last.GetLocation(),Along);
                SoundAt=FMath::Lerp(Centre,Sweep,FMath::SmoothStep(Times.front()-.36,Times.front(),T));
            }
        }
    }
    else if (Job.State == Phase::Flying)
    {
        const double T = FMath::Max(0., Now-Job.LaunchedAt);
        const double Edge = Flight.RailTravel();
        const double Blow = T-FX.Tunnel.Pass.back();
        if (Blow < 1.1)
        {
            Sound = Cue::Depart;
            SoundAge = T;
            const double Side = Flight.Path.HeadX+Flight.Travel(T)+Flight.Path.Nose;
            const float Through = Sat((Side-SkyRailPlan::RingFirstX)/(SkyRailPlan::RingLastX-SkyRailPlan::RingFirstX));
            SoundAt = FMath::Lerp(FX.Tunnel.First.GetLocation(),FX.Tunnel.Last.GetLocation(),double(Through));
        }
        if (Blow >= 0. && Blow < 1.1)
        {
            const FTransform& Muzzle = FX.Tunnel.Last;
            if (FVector::DistSquared(Eye,SoundAt) < FMath::Square(CaptionRange) && Blow < .48)
                FX.Caption.Say(World, Now, Notice::Launch);
            if (Blow < .52)
            {
                const float U = Sat(Blow/.52);
                RingAlpha = .62f*FMath::Square(1.f-U);
                const FVector Surface = Muzzle.TransformPosition(FVector(138.+450.*U,0.,0.));
                FX.Rings.Poses.Emplace(Muzzle.GetRotation(),Surface,FVector(7.+12.5*(2.*U-U*U)));
                if (Blow > .075)
                    FX.Rings.Poses.Emplace(Muzzle.GetRotation(),Surface,FVector(6.81+8.6*Sat((Blow-.075)/.445)));
            }
            if (Blow < .8)
            {
                const float U = Sat(Blow/.8);
                Vapour = .115f*Sat(Blow/.07)*(1.f-U);
                for (int Side : {-1,1})
                for (int J=0; J<4; ++J)
                {
                    const FVector Local(135.+J*42.+U*130., Side*(638.+U*(260.+J*25.)), -345.+U*(130.+J*31.));
                    const double R = .33+1.3*U+J*.066;
                    FX.Mist.Poses.Emplace(Muzzle.GetRotation(), Muzzle.TransformPosition(Local),
                        FVector(R*.7, R*1.7, R*.89));
                }
            }
        }
        // Trace the last few metres of the actual trajectory. The tail must
        // clear the moving rail before any wake can appear behind it.
        const double Travel = Flight.Travel(T);
        const double Free = Travel-Edge-Rear;
        WakeAlpha = .47f*Sat(Free/1800.)*Sat((Flight.ArcLength-Travel)/3600.);
        if (Distance < Range && WakeAlpha > .01f)
        {
            const double Span = FMath::Min(Free, 4100.);
            for (int Side : {-1,1})
            {
                const FVector EdgeOffset(0.,Side*148.,170.);
                FVector Last = Frame(Flight.Sample(T,Rear)).TransformPosition(EdgeOffset);
                for (int32 I=1; I<=6; ++I)
                {
                    const auto P = Frame(Flight.Sample(T, Rear + I*Span/6.));
                    const FVector Next = P.TransformPosition(EdgeOffset);
                    FX.Trail.Segment(Last, Next, 6.1-.84*I);
                    Last = Next;
                }
            }
        }
    }
    else if (Job.State == Phase::Capturing)
    {
        const double T = FMath::Max(0., Now-Job.Arrival);
        if (T < CaptureLength)
        {
            Sound = Cue::Capture;
            SoundAge = T;
            SoundAt = Head.TransformPosition(FVector(Flight.Path.Nose,0.,0.));
        }
        if (bNear && T < SkyRailPlan::BlendTime) FX.Caption.Say(World,Now,Notice::Received);
    }
    else if (Job.State == Phase::Hovering)
    {
        if (bNear && Now-Job.Arrival-SkyRailPlan::CaptureTime > 6.)
            FX.Caption.Say(World, Now, Notice::Held);
    }
    else if (Job.State == Phase::Releasing)
    {
        const double T = Now-Job.ReleaseAt;
        if (bNear && T < .35) FX.Caption.Say(World, Now, Notice::Landed);
        // A short contact flash at the induction pads. Never emit on a
        // hovering car, before the rear end is down, or on parked equipment.
        const double Lock=T-SkyRailPlan::WheelsDown;
        if(Lock>=0. && Lock<.12 && Distance<Range && !Poses.IsEmpty()){
            for(int C=0;C<Poses.Num();++C)for(int S : {-1,1}){
                const auto& Car=Poses[C];
                for(int N=0;N<4;++N){
                    const double U=(Lock-N*.009)/.09;
                    if(U<=0.||U>=1.)continue;
                    const double K=FMath::Sin(.64*S+13.89*N+C*2.76);
                    const FVector P(-221.,S*446.,-93.);
                    const FVector Aim(160.*K,S*(68.+44.*K),110.+86.*K*K);
                    const auto At=[&](double T0){return Car.TransformPosition(P+T0*Aim-FVector(0.,0.,134.*T0*T0));};
                    FX.Sparks.Segment(At(U),At(FMath::Max(0.,U-.25)),3.7-2.5*U);
                }
            }
        }
        const double Settle = T-SkyRailPlan::ReleaseTime+SettleLength;
        if (Settle >= 0. && Settle < SettleLength)
        {
            Sound = Cue::Settle;
            SoundAge = Settle;
        }
    }
    FX.Speaker.Play(World,Sound,SoundAge,SoundAt,Eye,FX.Tunnel);
    AActor* Draw = FX.Proxy.Get();
    if (!Draw && (bCorridor || RingAlpha > 0 || WakeAlpha > 0 || Vapour > 0 || !FX.Sparks.Poses.IsEmpty()))
        Draw = FX.EnsureProxy(Anchor);
    if (bCorridor) FX.Tunnel.Draw(Draw,Flight,Job,Now,TunnelDistance);
    else FX.Tunnel.Hide();
    FX.Rings.Draw(Draw, RingPath, FieldPath, Blue, 2.5f, RingAlpha);
    FX.Trail.Draw(Draw, BeamPath, FieldPath, Blue, 1.85f, WakeAlpha);
    FX.Mist.Draw(Draw, MistPath, FieldPath, Steam, .91f, Vapour);
    FX.Sparks.Draw(Draw,BeamPath,FieldPath,FLinearColor(1.f,.48f,.11f),7.f,.90f);
}

// One invisible back-facing volume proxy per receiver. All light in front of
// a solid surface is evaluated in the material, including the brief filaments.
struct FSkyRailFieldState
{
    SkyRailFX::FBatch Flux, Poles, Relief;
    TWeakObjectPtr<UStaticMeshComponent> Shell;
    TWeakObjectPtr<UMaterialInstanceDynamic> Halo;
    bool bMissing = false;

    ~FSkyRailFieldState()
    {
        if (Shell.IsValid()) Shell->DestroyComponent();
        if (Relief.Mesh.IsValid()) Relief.Mesh->DestroyComponent();
        if (Flux.Mesh.IsValid()) Flux.Mesh->DestroyComponent();
        if (Poles.Mesh.IsValid()) Poles.Mesh->DestroyComponent();
    }

    void Create(AActor* Anchor, const FVector& LocalCentre)
    {
        if (bMissing || !IsValid(Anchor->GetRootComponent())) return;
        auto* Mesh = LoadObject<UStaticMesh>(nullptr, SkyRailFX::HaloMesh, nullptr, LOAD_NoWarn);
        auto* Surface = LoadObject<UMaterialInterface>(nullptr, SkyRailFX::HaloPath, nullptr, LOAD_NoWarn);
        if (!Mesh || !Surface)
        {
            UE_LOG(LogTemp, Warning, TEXT("[SkyRail] Missing local receiver halo mesh or shader."));
            bMissing = true;
            return;
        }
        auto* Component = NewObject<UStaticMeshComponent>(Anchor, NAME_None, RF_Transient);
        Component->SetMobility(EComponentMobility::Movable);
        Component->SetGenerateOverlapEvents(false);
        Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Component->SetCanEverAffectNavigation(false);
        Component->SetCastShadow(false);
        Component->SetStaticMesh(Mesh);
        Component->SetupAttachment(Anchor->GetRootComponent());
        Component->SetRelativeLocation(LocalCentre);
        Component->SetRelativeScale3D(FVector(SkyRailPlan::FieldRadius / 100.));
        auto* Material = UMaterialInstanceDynamic::Create(Surface, Component);
        Material->SetScalarParameterValue(TEXT("Pulse"), 0.f);
        Component->SetMaterial(0, Material);
        Component->RegisterComponent();
        Shell = Component;
        Halo = Material;
    }
};

FSkyRailField::FSkyRailField() = default;
FSkyRailField::~FSkyRailField() = default;
FSkyRailField::FSkyRailField(FSkyRailField&&) noexcept = default;
FSkyRailField& FSkyRailField::operator=(FSkyRailField&&) noexcept = default;

void FSkyRailField::End()
{
    State.Reset();
    EntryAt = -1.e20;
    Incoming = FVector::ZeroVector;
}

void FSkyRailField::Follow(const FVector& Where, double Arrival, int32 Seed)
{
    // Arrival marks the first surface crossing. Keep accepting the nose as it
    // enters and turns. Repeating a frame never restarts the material animation.
    if (Arrival < EntryAt || (Arrival == EntryAt && EntrySeed != Seed) || Where.ContainsNaN()) return;
    if (Arrival > EntryAt)
    {
        Incoming = FVector::ZeroVector;
        Nose = Where;
        EntryAt = Arrival;
        EntrySeed = Seed;
        FRandomStream Pattern(Seed);
        Variation.R = Pattern.FRand();
        Variation.G = Pattern.FRand();
        Variation.B = Pattern.FRand();
    }
    PreviousNose = Nose;
    Nose = Where;
}

void FSkyRailField::Update(ASkyRailTerminal* Anchor, const SkyRailPlan::Grip& Grip, double Now)
{
    using namespace SkyRailFX;
    const double Focus=Grip.Focus;
    if (Focus <= .002 || !IsValid(Anchor) || !Anchor->GetWorld() ||
        Anchor->GetNetMode() == NM_DedicatedServer) { End(); return; }
    APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(Anchor, 0);
    if (!IsValid(Camera)) { End(); return; }
    const FVector LocalCentre(0.,0.,600.+SkyRailPlan::FieldZ+Grip.Rise);
    const FVector Centre = Anchor->GetActorTransform().TransformPosition(LocalCentre);
    const double Dist = FVector::Dist(Camera->GetCameraLocation(),Centre);
    if (Dist > CorridorRange + (State ? 2200. : 0.)) { End(); return; }

    if (!State) State = MakeUnique<FSkyRailFieldState>();
    if (!State->Shell.IsValid()) State->Create(Anchor,LocalCentre);
    else if(!State->Shell->GetRelativeLocation().Equals(LocalCentre,.01))
        State->Shell->SetRelativeLocation(LocalCentre);
    auto* Material = State->Halo.Get();
    if (!Material) return;

    const double Age = Now - EntryAt;
    // The receiver can be lit when no train is entering, for example while
    // waiting for a free exit. Only touch the surface locally during capture.
    const float Power = Sat(Focus)*Sat((CorridorRange-Dist)/4400.);
    const double Release = 1.-FMath::SmoothStep(.55*SkyRailPlan::BlendTime,SkyRailPlan::TurnEnd,Age);
    const float Contact = Sat(FMath::SmoothStep(-.33,.04,Age)*Release);
    // A short field line grows directly from the moving pole shoe. Its
    // endpoint follows the active vehicle and disappears before the next grip.
    for(int I=0;I<10;++I){
        const auto& P=Grip.Arms[I];
        if(P.Pull<.012) continue;
        const auto& TM=Anchor->GetActorTransform();
        const FVector Start=TM.TransformPosition(Anchor->GuideSockets[I]);
        const FVector End(P.Target.X,P.Target.Y,P.Target.Z);
        const FVector Inward=TM.TransformVectorNoScale(FRotator(P.TipAngle(),18.+36.*I,0.).Vector());
        const double Span=(End-Start).Size();
        const FVector Pin=Start+Inward*(.35*Span);
        const auto Curve=[&](double T){
            return FMath::Lerp(FMath::Lerp(Start,Pin,T),FMath::Lerp(Pin,End,T),T);
        };
        const double W=P.Pull;
        State->Poles.Poses.Emplace(FQuat::Identity, Start, FVector(1.48*W));
        FVector Prev=Start;
        for(int K=1;K<=9;++K){
            const double T=K/9.;
            const FVector At=Curve(T);
            State->Flux.Segment(Prev,At,(32.-16.*T)*W);
            Prev=At;
        }
        const double Phase=FMath::Frac(Now*1.7+.37*I);
        State->Poles.Poses.Emplace(FQuat::Identity,Curve(Phase),FVector(.92*W*4.*Phase*(1.-Phase)));
    }
    if(Age>.08 && Age<1.60 && Dist<Range){
        const FTransform& Hub=Anchor->GetActorTransform();
        for(int I=0;I<10;++I){
            const double Delay=.08+.046*((I*3)%10);
            const FRotator Yaw(0,18.+36.*I,0);
            const FVector Port=Hub.TransformPosition(Yaw.RotateVector(FVector(5777.,I%2?583.:-583.,537.)));
            Vent(State->Relief,Port,Hub.TransformVectorNoScale(Yaw.Vector()),Age-Delay,I);
        }
    }
    State->Relief.Draw(Anchor,MistPath,FieldPath,Steam,1.03f,.24f*Power);
    State->Flux.Draw(Anchor,BeamPath,FieldPath,Blue,2.9f,.70f*Power);
    State->Poles.Draw(Anchor,MistPath,FieldPath,Ice,3.8f,.83f*Power);
    const double Loaded=FMath::SmoothStep(-.35,.36,Age)*(1.-FMath::SmoothStep(3.3,4.5,Age));
    Material->SetScalarParameterValue(TEXT("Pulse"),Power*float(1.-.35*Loaded));
    Material->SetScalarParameterValue(TEXT("Contact"),Contact);
    Material->SetVectorParameterValue(TEXT("Variation"),Variation);
    Material->SetScalarParameterValue(TEXT("FieldAge"),float(FMath::Min(Age,9.)));
    if (Contact > 0.f)
    {
        // Keep the incoming direction through the turn. Use a radial fallback
        // if a remote player first sees the train after it has crossed.
        const FVector Point = (Nose-Centre)/SkyRailPlan::FieldRadius;
        if (Age<=0. || Incoming.IsNearlyZero())
        {
            const FVector Direction = (Nose-PreviousNose).GetSafeNormal();
            if (!Direction.IsNearlyZero()) Incoming=Direction;
        }
        const FVector Approach = Incoming.IsNearlyZero() ? -Point.GetSafeNormal() : Incoming;
        const float Depth = float(SkyRailPlan::Penetration(Age));
        Material->SetScalarParameterValue(TEXT("Sweep"),Depth);
        Material->SetVectorParameterValue(TEXT("Point"),FLinearColor(float(Point.X),float(Point.Y),float(Point.Z)));
        Material->SetVectorParameterValue(TEXT("Approach"),FLinearColor(float(Approach.X),float(Approach.Y),float(Approach.Z)));
    }
    else Material->SetScalarParameterValue(TEXT("Sweep"),0.f);
}
