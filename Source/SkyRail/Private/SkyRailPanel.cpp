#include "SkyRailPanel.h"

#include "Brushes/SlateRoundedBoxBrush.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Internationalization/Internationalization.h"
#include "Internationalization/Culture.h"
#include "Misc/ConfigCacheIni.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Text/STextBlock.h"

namespace SkyRailUI
{
using View = TSharedRef<SWidget>;
using StringFn = TFunction<FString()>;
using BoolFn = TFunction<bool()>;
using ExecFn = TFunction<void()>;
using Weak = TWeakObjectPtr<AActor>;
using Cmd = ESkyRailCommand;
using Option = FSkyRailOption;

bool Preference(const TCHAR* Key)
{
    bool bValue = false;
    if (GConfig && !GGameUserSettingsIni.IsEmpty())
        GConfig->GetBool(TEXT("SkyRail"), Key, bValue, GGameUserSettingsIni);
    return bValue;
}
void Flip(const TCHAR* Key)
{
    if (!GConfig || GGameUserSettingsIni.IsEmpty()) return;
    GConfig->SetBool(TEXT("SkyRail"), Key, !Preference(Key), GGameUserSettingsIni);
    GConfig->Flush(false, GGameUserSettingsIni);
}
FString T(const TCHAR* Chinese, const TCHAR* English)
{
    return FInternationalization::Get().GetCurrentLanguage()->GetTwoLetterISOLanguageName()==TEXT("zh")
        ? Chinese : English;
}
FText Txt(const FString& S) { return FText::FromString(S); }
FLinearColor RGB(uint8 R, uint8 G, uint8 B) { return FLinearColor::FromSRGBColor(FColor(R,G,B)); }
FLinearColor Gray(uint8 N, float A=1.f)
{
    FLinearColor C=RGB(N,N,N);
    C.A=A;
    return C;
}
const FLinearColor Ink=Gray(26), Paper=Gray(245), Light=Gray(201), Orange=RGB(246,160,68);
const FLinearColor Online=RGB(122,217,164), Blue=RGB(111,202,245), Violet=RGB(204,156,250);
FSlateFontInfo Face(int32 Size, bool Bold=false)
{
    return FCoreStyle::GetDefaultFontStyle(Bold?"Bold":"Regular",Size);
}
View Text(const FString& Label, int32 Size=13, FLinearColor Tone=Paper, bool Bold=false)
{
    return SNew(STextBlock).Text(Txt(Label)).Font(Face(Size,Bold)).ColorAndOpacity(Tone)
        .OverflowPolicy(ETextOverflowPolicy::Ellipsis);
}
View Live(StringFn Read, int32 Size=13, FLinearColor Tone=Paper, bool Bold=false)
{
    return SNew(STextBlock).Text_Lambda([Read]{return Txt(Read());})
        .Font(Face(Size,Bold)).ColorAndOpacity(Tone).OverflowPolicy(ETextOverflowPolicy::Ellipsis);
}
View Fill(FLinearColor Tone, View Child, FMargin Margin=FMargin(0), bool Rounded=false)
{
    static const FSlateRoundedBoxBrush Edge(FLinearColor::White,4.f);
    return SNew(SBorder).BorderImage(Rounded ? &Edge : FCoreStyle::Get().GetBrush("WhiteBrush"))
        .BorderBackgroundColor(Tone).Padding(Margin)[Child];
}
View H(float Height, View Child) { return SNew(SBox).HeightOverride(Height)[Child]; }
View W(float Width, View Child) { return SNew(SBox).WidthOverride(Width)[Child]; }
View Center(View Child) { return SNew(SBox).HAlign(HAlign_Center).VAlign(VAlign_Center)[Child]; }
View Strip(FLinearColor C) { return Fill(C,SNullWidget::NullWidget); }
View Divider() { return H(1.f,Strip(Gray(89))); }
View Dot(BoolFn On, FLinearColor Color=Online)
{
    static const FSlateRoundedBoxBrush Lamp(FLinearColor::White,6.f);
    return W(11,H(11,SNew(SBorder).Padding(0).BorderImage(&Lamp)
        .BorderBackgroundColor_Lambda([On,Color]()->FSlateColor{return On()?Color:Gray(105);})
        [SNullWidget::NullWidget]));
}
const FButtonStyle* ActionStyle(bool Primary)
{
    static const auto Normal=FButtonStyle()
        .SetNormal(FSlateRoundedBoxBrush(Gray(91),3.f))
        .SetHovered(FSlateRoundedBoxBrush(Gray(111),3.f,Orange,1.5f))
        .SetPressed(FSlateRoundedBoxBrush(Gray(45),3.f))
        .SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0,1,0,0));
    static const auto Active=FButtonStyle()
        .SetNormal(FSlateRoundedBoxBrush(Orange,3.f))
        .SetHovered(FSlateRoundedBoxBrush(RGB(255,187,112),3.f))
        .SetPressed(FSlateRoundedBoxBrush(RGB(222,137,47),3.f))
        .SetNormalPadding(FMargin(0)).SetPressedPadding(FMargin(0,1,0,0));
    return Primary?&Active:&Normal;
}
View Action(View Child, ExecFn Run, BoolFn Enabled={}, bool Primary=false)
{
    return SNew(SButton).ButtonStyle(ActionStyle(Primary)).ContentPadding(FMargin(10,2))
        .HAlign(HAlign_Fill).VAlign(VAlign_Center)
        .IsEnabled_Lambda([Enabled]{return !Enabled || Enabled();})
        .OnClicked_Lambda([Run]{ Run();return FReply::Handled(); })[Child];
}
View Button(const FString& Label, ExecFn Run, BoolFn Enabled={}, bool Primary=false)
{
    return Action(Center(Text(Label,13,Primary?Ink:Paper,Primary)),Run,Enabled,Primary);
}
const FEditableTextBoxStyle* EditStyle()
{
    static const auto Edit=FEditableTextBoxStyle(FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox"))
        .SetFont(Face(15)).SetForegroundColor(Orange)
        .SetBackgroundImageNormal(FSlateRoundedBoxBrush(Gray(23),3.f))
        .SetBackgroundImageHovered(FSlateRoundedBoxBrush(Gray(25),3.f,Gray(150),1.f))
        .SetBackgroundImageFocused(FSlateRoundedBoxBrush(Gray(24),3.f,Orange,1.f))
        .SetPadding(FMargin(9,3));
    return &Edit;
}

// Instrument etched into the station bezel. No game textures or fonts to cook.
class SStationDiagram final : public SLeafWidget
{
public:
    SLATE_BEGIN_ARGS(SStationDiagram) : _Launcher(true) {}
        SLATE_ARGUMENT(bool, Launcher)
    SLATE_END_ARGS()
    void Construct(const FArguments& Args)
    {
        bLaunch=Args._Launcher;
        SetVisibility(EVisibility::HitTestInvisible);
    }
    virtual FVector2D ComputeDesiredSize(float) const override {return {270,94};}
    virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
        FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool) const override
    {
        const auto Size=Geometry.GetLocalSize();
        const float K=float(FMath::Min(Size.X/270.0,Size.Y/94.0));
        const FVector2f Origin(float(Size.X-270*K)*.5f,float(Size.Y-94*K)*.5f);
        auto Line=[&](std::initializer_list<FVector2f> Data,FLinearColor Tint,float Width=1.5f)
        {
            TArray<FVector2f> Points;
            for(const auto& P : Data) Points.Add(Origin+P*K);
            FSlateDrawElement::MakeLines(Out,Layer,Geometry.ToPaintGeometry(),MoveTemp(Points),
                ESlateDrawEffect::None,Tint*Style.GetColorAndOpacityTint(),true,FMath::Max(1.f,Width*K));
        };
        auto Loop=[&](FVector2f CenterPoint,FVector2f U,FVector2f V,FLinearColor Tint,float Width,bool Half=false)
        {
            TArray<FVector2f> Points;
            const int Segments=Half?12:24;
            Points.Reserve(Segments+1);
            for(int I=0;I<=Segments;++I)
            {
                const float Angle=2.f*UE_PI*I/24.f;
                Points.Add(Origin+(CenterPoint+U*FMath::Cos(Angle)+V*FMath::Sin(Angle))*K);
            }
            FSlateDrawElement::MakeLines(Out,Layer,Geometry.ToPaintGeometry(),MoveTemp(Points),
                ESlateDrawEffect::None,Tint*Style.GetColorAndOpacityTint(),true,FMath::Max(1.f,Width*K));
        };
        for(float I=15;I<=255;I+=20) Line({{I,7},{I,87}},Gray(46),.7f);
        for(float I=7;I<=87;I+=20) Line({{15,I},{255,I}},Gray(46),.7f);
        if(bLaunch)
        {
            // Six paired coils span the whole deck. The rail slides out
            // from under the train and terminates at the last pair.
            Loop({70,80},{55,0},{0,6},Gray(122),1.7f);
            Line({{16,82},{124,82}},Light,1.8f);
            Line({{25,79},{25,66},{33,66},{33,79}},Gray(153),2.8f);
            Line({{55,79},{97,53},{80,79}},Gray(153),2.8f);
            const FVector2f Upright(2.8f,12.5f),Wide(6.5f,-1.46f),Split(1.85f,-.41f);
            auto Coil=[](float I){return FVector2f(28+I*39.4f,61.2f-I*8.85f);};
            for(float I=0;I<6;++I)
                Loop(Coil(I)-Split,Upright,-Wide,RGB(69,138,176),2.1f,true);
            Line({{20,66},{123,43}},Paper,3.2f);
            Line({{21,70},{124,47}},Gray(157),2.f);
            Line({{123,43},{225,20}},Light,2.6f);
            Line({{124,46.5f},{226,23.5f}},Gray(143),1.5f);
            Line({{32,60},{30,52},{35,48},{97,34},{108,36},{114,41},{32,60}},Light,1.8f);
            Line({{39,50},{84,40}},Orange,2.5f);
            Line({{95,37},{100,36},{106,38},{97,40},{95,37}},Paper);
            for(float I=0;I<6;++I)
            {
                const FVector2f P=Coil(I);
                Loop(P+Split,Upright,Wide,Blue,2.2f,true);
                Line({P-Upright-Split,P-Upright+Split},Paper,1.1f);
                Line({P+Upright-Split,P+Upright+Split},Paper,1.1f);
            }
            Line({{237,14},{257,9.5f}},Orange,2.3f);
            Line({{248,5},{257,9.5f},{251,17}},Orange,2.3f);
        }
        else
        {
            // Axonometric view of the ten radial arms. Leave the central
            // ground track open between the two petals either side of +X.
            Loop({126,64},{90,0},{0,20},Gray(141),2.f);
            Loop({126,68},{90,0},{0,20},Gray(101),1.5f);
            auto Arms=[&](int First,FLinearColor Metal)
            {
                for(int I=First;I<First+5;++I)
                {
                    const float Angle=UE_PI*(18.f+I*36.f)/180.f;
                    const float C=FMath::Cos(Angle),S=FMath::Sin(Angle);
                    const FVector2f Root(126+79*C,64+17*S),Elbow(126+97*C,49+21*S);
                    const FVector2f Wrist(126+76*C,33+26*S),Tip(126+48*C,32+33*S);
                    Line({Root,Elbow,Wrist,Tip},Metal,2.8f);
                    Line({Wrist+(Tip-Wrist)*.67f,Tip},Violet,3.f);
                    Line({{Tip.X-2,Tip.Y},{Tip.X+2,Tip.Y}},Paper,2.5f);
                }
            };
            Arms(5,Gray(130));
            Line({{66,62},{239,62}},Gray(165),1.5f);
            Line({{66,66},{239,66}},Gray(165),1.5f);
            // The field is a single suspended sphere. Keep the incoming
            // vector visible as it passes under the bright rim.
            Loop({126,35},{14,0},{0,14},RGB(81,53,121),29.f);
            Loop({126,35},{27,0},{0,27},RGB(134,84,188),5.f);
            Loop({126,35},{30,0},{0,30},Violet,1.8f);
            Line({{129,10},{137,12},{144,17},{148,24}},Paper,2.4f);
            Line({{71,5},{119,34}},Blue,2.4f);
            Line({{108,34},{119,34},{114,24}},Blue,2.4f);
            Arms(0,Light);
            Line({{222,64},{255,64}},Orange,2.3f);
            Line({{247,58},{255,64},{247,70}},Orange,2.3f);
        }
        return Layer;
    }
private:
    bool bLaunch=true;
};

enum class Pick : uint8 { Default, Train, Override, Out, Remote, Return, Home, Local };
class SSkyRailWindow;
TWeakPtr<SSkyRailWindow> Current;

class SSkyRailWindow final : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SSkyRailWindow) {}
        SLATE_ARGUMENT(APlayerController*, Player)
        SLATE_ARGUMENT(AActor*, Target)
        SLATE_ARGUMENT(FSkyRailPanel::FRead, Read)
        SLATE_ARGUMENT(FSkyRailPanel::FSend, Send)
        SLATE_ARGUMENT(FSkyRailPanel::FApply, Apply)
    SLATE_END_ARGS()

    void Construct(const FArguments& Args)
    {
        Player=Args._Player;Target=Args._Target;
        Reader=Args._Read;Sender=Args._Send;Apply=Args._Apply;
        bCursor=Player->bShowMouseCursor;
        Screen=Player->GetWorld()->GetGameViewport();
        if (const APawn* Pawn=Player->GetPawn())
        {
            StartedAt=Pawn->GetActorLocation();
            bCheckDistance=true;
        }
        Refresh();
        auto Frame=SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight()[H(48,Header())]
            +SVerticalBox::Slot().AutoHeight().Padding(6,5,6,0)[H(76,Identity())]
            +SVerticalBox::Slot().FillHeight(1).Padding(6,6)
                [SNew(SHorizontalBox)
                    +SHorizontalBox::Slot().AutoWidth()[W(321,Instruments())]
                    +SHorizontalBox::Slot().FillWidth(1).Padding(6,0,0,0)
                    [Fill(Gray(48),SAssignNew(Pages,SWidgetSwitcher)
                        +SWidgetSwitcher::Slot()[Data.bLauncher?Dispatch():Reception()]
                        +SWidgetSwitcher::Slot()[Routes()]
                        +SWidgetSwitcher::Slot()[Picker()],FMargin(16,14),true)]]
            +SVerticalBox::Slot().AutoHeight()[H(42,Footer())];
        ChildSlot
        [
            Fill(Gray(0,.23f),SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
                .HAlign(HAlign_Center).VAlign(VAlign_Center)
                [W(1110,H(702,Fill(Gray(18,.98f),Frame)))],FMargin(24))
        ];
    }
    virtual bool SupportsKeyboardFocus() const override {return true;}
    virtual FReply OnPreviewKeyDown(const FGeometry& Geometry,const FKeyEvent& Event) override
    {
        if(Event.GetKey()==EKeys::Escape)
        {
            if(Pages && Pages->GetActiveWidgetIndex()==2) Back();
            else FSkyRailPanel::Close();
            return FReply::Handled();
        }
        return SCompoundWidget::OnPreviewKeyDown(Geometry,Event);
    }
    virtual void Tick(const FGeometry& Geometry,const double Time,const float Delta) override
    {
        SCompoundWidget::Tick(Geometry,Time,Delta);
        if(bClosed) return;
        if(!Player.IsValid() || !Target.IsValid() || !Screen.IsValid() ||
           Player->GetWorld()!=Target->GetWorld() || (bCheckDistance &&
           (!Player->GetPawn() || FVector::DistSquared(StartedAt,Player->GetPawn()->GetActorLocation())>1440000.0)))
        {
            CloseWindow();
            return;
        }
        Countdown-=Delta;
        if(Countdown<=0.f)
        {
            Countdown=.25f;
            Refresh();
        }
    }
    void CloseWindow()
    {
        if(bClosed) return;
        bClosed=true;
        const auto Keep=SharedThis(this);
        if(Current.Pin().Get()==this) Current.Reset();
        if(Screen.IsValid()) Screen->RemoveViewportWidgetContent(Keep);
        if(Player.IsValid() && Player->IsLocalController())
        {
            Player->bShowMouseCursor=bCursor;
            if(bCursor) Player->SetInputMode(FInputModeGameAndUI());
            else Player->SetInputMode(FInputModeGameOnly());
        }
    }
private:
    TWeakObjectPtr<APlayerController> Player;
    TWeakObjectPtr<UGameViewportClient> Screen;
    Weak Target, Selected, PickerTrain, DraftTrain, Out, Remote, Return, Home, Local;
    FSkyRailPanel::FRead Reader;
    FSkyRailPanel::FSend Sender;
    FSkyRailPanel::FApply Apply;
    FSkyRailPanelData Data;
    TSharedPtr<SEditableTextBox> NameField, Search;
    TSharedPtr<SWidgetSwitcher> Pages;
    TSharedPtr<SScrollBox> List;
    FVector StartedAt=FVector::ZeroVector;
    FString Message, PreviousName;
    double MessageUntil=0.0;
    float Countdown=.25f;
    Pick PickerKind=Pick::Default;
    bool bCursor=false, bClosed=false, bCheckDistance=false, bRouting=false;
    bool bFollow=true, bEdited=false, bWritingName=false;
    void Refresh();
    void Rename();
    void Notice(const FString& S);
    void Command(Cmd What, AActor* Subject, AActor* Choice=nullptr, const FString& Name=FString());
    void StartRoute();
    void Submit();
    void ShowPicker(Pick Kind);
    void Filter();
    void Back();
    void Choose(AActor* Value);
    const TArray<Option>& Options(Pick Kind) const;
    bool Suitable(Pick Kind,const Option& Item) const;
    const Option* Row(Pick Kind,AActor* Actor) const;
    AActor* Override() const;
    AActor* Destination() const;
    bool ValidRoute() const;
    FString PickerTitle(Pick Kind) const;
    FString NameOf(Pick Kind,AActor* Actor) const;
    FString Display(Pick Kind) const;
    View Header();
    View Identity();
    View Instruments();
    View Footer();
    View Dispatch();
    View Reception();
    View Routes();
    View Picker();
    View PickRow(Pick Kind, bool Compact=false);
    View Metric(const FString& Name, StringFn Value, BoolFn Good={});
    View Berth(int32 Index);
};

void SSkyRailWindow::Refresh()
{
    if(bClosed || !Target.IsValid() || !Player.IsValid() || !Reader) return;
    const auto OldFeedback=Data.Feedback;
    Data=Reader();
    if(!Data.Feedback.IsEmpty() && Data.Feedback!=OldFeedback) Notice(Data.Feedback);
    if(!Selected.IsValid() || (!Row(Pick::Train,Selected.Get()) && Selected.Get()!=Data.CurrentTrain))
        bFollow=true;
    if(bFollow)
    {
        Selected=Data.CurrentTrain;
        if(!Selected.IsValid() && !Data.Trains.IsEmpty()) Selected=Data.Trains[0].Actor;
    }
    if(NameField && !bEdited && !NameField->HasKeyboardFocus() && PreviousName!=Data.Name)
    {
        bWritingName=true;
        NameField->SetText(Txt(Data.Name));
        bWritingName=false;
        PreviousName=Data.Name;
    }
}
void SSkyRailWindow::Rename()
{
    if(!NameField) return;
    FString NewName=NameField->GetText().ToString().TrimStartAndEnd();
    if(NewName.IsEmpty() || NewName.Len()>64)
    {
        Notice(T(TEXT("站名长度应为 1 到 64 个字符"),TEXT("Use 1 to 64 characters for the station name.")));
        return;
    }
    bEdited=false;
    if(NewName!=Data.Name) Command(Cmd::Rename,Target.Get(),nullptr,NewName);
}
void SSkyRailWindow::Notice(const FString& S)
{
    Message=S;
    MessageUntil=FPlatformTime::Seconds()+4.0;
}
void SSkyRailWindow::Command(Cmd What,AActor* Subject,AActor* Choice,const FString& Name)
{
    if(bClosed || !Sender || !Target.IsValid() || !Subject) return;
    Notice(T(TEXT("已提交，请以站点状态为准"),TEXT("Request sent. Check station status for the result.")));
    Sender(What,Subject,Choice,Name);
    Countdown=0.f;
}
const TArray<Option>& SSkyRailWindow::Options(Pick Kind) const
{
    switch(Kind)
    {
        case Pick::Train: return Data.Trains;
        case Pick::Remote: return Data.RemoteStations;
        case Pick::Return: return Data.Launchers;
        case Pick::Home: return Data.HomeReceivers.IsEmpty()?Data.Receivers:Data.HomeReceivers;
        case Pick::Local: return Data.LocalStations.IsEmpty()?Data.RemoteStations:Data.LocalStations;
        default: return Data.Receivers;
    }
}
const Option* SSkyRailWindow::Row(Pick Kind,AActor* Actor) const
{
    if(!Actor) return nullptr;
    return Options(Kind).FindByPredicate([Actor](const Option& Item){ return Item.Actor==Actor; });
}
bool SSkyRailWindow::Suitable(Pick Kind,const Option& Item) const
{
    if(!Item.Actor || Item.Actor==Target.Get()) return false;
    int32 Graph=INDEX_NONE;
    if(Kind==Pick::Remote || Kind==Pick::Return)
    {
        const Option* OutRow=Row(Pick::Out,Out.Get());
        if(!OutRow) return false;
        Graph=OutRow->TrackGraph;
    }
    else if(Kind==Pick::Home || Kind==Pick::Local)
    {
        Graph=Data.TrackGraph;
        if(Kind==Pick::Home && Item.Actor==Out.Get()) return false;
        if(Kind==Pick::Local && Item.Actor==Remote.Get()) return false;
    }
    return Graph==INDEX_NONE || Item.TrackGraph==INDEX_NONE || Item.TrackGraph==Graph;
}
AActor* SSkyRailWindow::Override() const
{
    if(const Option* Train=Row(Pick::Train,Selected.Get()))
        return Train->Destination;
    return nullptr;
}
AActor* SSkyRailWindow::Destination() const
{
    if(auto* Receiver=Override()) return Receiver;
    return Data.DefaultReceiver;
}
FString SSkyRailWindow::NameOf(Pick Kind,AActor* Actor) const
{
    if(const Option* Item=Row(Kind,Actor)) return Item->Name;
    if(Kind==Pick::Train && Actor && Actor==Data.CurrentTrain)
        return T(TEXT("当前列车"),TEXT("Docked train"));
    if(Actor) return T(TEXT("目标不在列表中"),TEXT("Target unavailable"));
    if(Kind==Pick::Default) return T(TEXT("按时刻表自动选择"),TEXT("Auto from timetable"));
    return Kind==Pick::Train ? T(TEXT("暂无列车"),TEXT("No train")) : T(TEXT("请选择"),TEXT("Select"));
}
FString SSkyRailWindow::Display(Pick Kind) const
{
    switch(Kind)
    {
        case Pick::Train: return NameOf(Kind,Selected.Get());
        case Pick::Default: return NameOf(Kind,Data.DefaultReceiver);
        case Pick::Override:
            if(!Selected.IsValid()) return T(TEXT("等待列车到站"),TEXT("Waiting for a train"));
            if(Override()) return NameOf(Kind,Override());
            return T(TEXT("跟随默认站点"),TEXT("Use station default"));
        case Pick::Out: return NameOf(Kind,Out.Get());
        case Pick::Remote: return NameOf(Kind,Remote.Get());
        case Pick::Return: return NameOf(Kind,Return.Get());
        case Pick::Home: return NameOf(Kind,Home.Get());
        case Pick::Local: return NameOf(Kind,Local.Get());
    }
    return {};
}
FString SSkyRailWindow::PickerTitle(Pick Kind) const
{
    switch (Kind)
    {
        case Pick::Default: return T(TEXT("默认接收站"),TEXT("Default receiver"));
        case Pick::Train: return T(TEXT("站内及候车列车"),TEXT("Train at this station"));
        case Pick::Override: return T(TEXT("单车目的地"),TEXT("Train destination"));
        case Pick::Out: return T(TEXT("去程接收站"),TEXT("Outbound receiver"));
        case Pick::Remote: return T(TEXT("异地装卸站"),TEXT("Remote freight station"));
        case Pick::Return: return T(TEXT("回程弹射器"),TEXT("Return launcher"));
        case Pick::Home: return T(TEXT("回程接收站"),TEXT("Home receiver"));
        case Pick::Local: return T(TEXT("本地装卸站"),TEXT("Home freight station"));
    }
    return {};
}
void SSkyRailWindow::StartRoute()
{
    Refresh();
    if(!Data.CurrentTrain || !Apply) return;
    DraftTrain=Data.CurrentTrain;
    Selected=DraftTrain;
    bFollow=true;
    Out=Row(Pick::Out,Destination())?Destination():nullptr;
    Remote.Reset();Return.Reset();Home.Reset();Local.Reset();
    bRouting=true;
    Pages->SetActiveWidgetIndex(1);
}
bool SSkyRailWindow::ValidRoute() const
{
    if(!Apply || !DraftTrain.IsValid() || DraftTrain.Get()!=Data.CurrentTrain) return false;
    auto Valid=[this](Pick Kind,const Weak& Value)
    {
        const auto* Item=Row(Kind,Value.Get());
        return Item && Suitable(Kind,*Item);
    };
    return Valid(Pick::Out,Out) && Valid(Pick::Remote,Remote) && Valid(Pick::Return,Return)
        && Valid(Pick::Home,Home) && Valid(Pick::Local,Local);
}
void SSkyRailWindow::Submit()
{
    Refresh();
    if(!ValidRoute() || bClosed || !Target.IsValid())
    {
        Notice(T(TEXT("列车或站点已变更，请检查线路"),TEXT("Train or stations changed. Review the route.")));
        return;
    }
    bRouting=false;
    Pages->SetActiveWidgetIndex(0);
    Notice(T(TEXT("已提交往返线路"),TEXT("Round trip submitted.")));
    Apply(DraftTrain.Get(),Out.Get(),Remote.Get(),Return.Get(),Home.Get(),Local.Get());
    Countdown=0.f;
}
void SSkyRailWindow::ShowPicker(Pick Kind)
{
    Refresh();
    PickerTrain=Selected;
    PickerKind=Kind;
    Pages->SetActiveWidgetIndex(2);
    Search->SetText(FText::GetEmpty());
    List->ScrollToStart();
    Filter();
    if(FSlateApplication::IsInitialized())
        FSlateApplication::Get().SetKeyboardFocus(Search,EFocusCause::SetDirectly);
}
void SSkyRailWindow::Back()
{
    Pages->SetActiveWidgetIndex(bRouting?1:0);
    if(FSlateApplication::IsInitialized())
        FSlateApplication::Get().SetKeyboardFocus(SharedThis(this),EFocusCause::SetDirectly);
}
void SSkyRailWindow::Filter()
{
    if(!List || !Search) return;
    const FString Query=Search->GetText().ToString().TrimStartAndEnd();
    List->ClearChildren();
    List->ScrollToStart();
    int32 Count=0;
    for(const auto& Item:Options(PickerKind))
    {
        if(!Suitable(PickerKind,Item) ||
            (!Query.IsEmpty() && !Item.Name.Contains(Query) && !Item.Detail.Contains(Query))) continue;
        const Weak Handle=Item.Actor;
        if(!Handle.IsValid()) continue;
        ++Count;
        auto OptionButton=Action(SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Text(Item.Name,14)]
            +SHorizontalBox::Slot().FillWidth(Item.Detail.IsEmpty()?0.f:.68f).VAlign(VAlign_Center)
            [Text(Item.Detail,12,Light)],
            [this,Handle]{if(Handle.IsValid()) Choose(Handle.Get());else Filter();});
        OptionButton->SetToolTipText(Txt(Item.Name+(Item.Detail.IsEmpty()?FString():TEXT("  ")+Item.Detail)));
        List->AddSlot().Padding(0,0,4,4)[H(43,OptionButton)];
    }
    if(Count==0)
    {
        const FString Empty=Query.IsEmpty()
            ? T(TEXT("没有符合条件的列车或站点，请检查铁路连接"),TEXT("No eligible trains or stations. Check the track connections."))
            : T(TEXT("没有匹配项，试试其他名称"),TEXT("No matches. Try another name."));
        List->AddSlot().Padding(0,35)[Center(Text(Empty,14,Light))];
    }
}
void SSkyRailWindow::Choose(AActor* Value)
{
    Refresh();
    const auto* Item=Row(PickerKind,Value);
    if(!Item || !Suitable(PickerKind,*Item))
    {
        Notice(T(TEXT("列表已更新，请重新选择"),TEXT("The list changed. Please select again.")));
        Filter();
        return;
    }
    switch(PickerKind)
    {
        case Pick::Default: Command(Cmd::SetDefault,Target.Get(),Value);break;
        case Pick::Train: Selected=Value; bFollow=false;break;
        case Pick::Override:
            if(Selected.IsValid() && PickerTrain==Selected) Command(Cmd::SetOverride,Selected.Get(),Value);
            else Notice(T(TEXT("原列车已离开"),TEXT("The selected train has left.")));
            break;
        case Pick::Out:
            if(Value!=Out.Get()) {Remote.Reset();Return.Reset();Home.Reset();Local.Reset();}
            Out=Value;break;
        case Pick::Remote: Remote=Value;if(Local.Get()==Value) Local.Reset();break;
        case Pick::Return: Return=Value;break;
        case Pick::Home: Home=Value;break;
        case Pick::Local: Local=Value;break;
    }
    Back();
}

View SSkyRailWindow::Header()
{
    const FString Type=Data.bLauncher?T(TEXT("电磁列车弹射器"),TEXT("Electromagnetic Train Launcher")):
        T(TEXT("重力列车捕获站"),TEXT("Gravity Rail Receiver"));
    return Fill(Gray(63),SNew(SHorizontalBox)
        +SHorizontalBox::Slot().AutoWidth()[W(6,Strip(Orange))]
        +SHorizontalBox::Slot().AutoWidth().Padding(16,0).VAlign(VAlign_Center)[Text(Type,17,Paper,true)]
        +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Text(TEXT("FICSIT  /  EM LAUNCH"),12,Light,true)]
        +SHorizontalBox::Slot().AutoWidth().Padding(0,0,10,0).VAlign(VAlign_Center)
            [Dot([this]{return Data.bPowered && !Data.bPaused;})]
        +SHorizontalBox::Slot().AutoWidth().Padding(0,0,20,0).VAlign(VAlign_Center)
            [Live([this]
            {
                if(!Data.bPowered) return T(TEXT("无电力"),TEXT("No power"));
                return Data.bPaused?T(TEXT("已暂停"),TEXT("Paused")):T(TEXT("已供电"),TEXT("Powered"));
            },13)]
        +SHorizontalBox::Slot().AutoWidth()[W(78,Button(TEXT("×"),[]{FSkyRailPanel::Close();}))]);
}
View SSkyRailWindow::Identity()
{
    PreviousName=Data.Name;
    return Fill(Gray(48),SNew(SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
        [SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,3)[Text(T(TEXT("站点名称"),TEXT("Station name")),12,Light)]
            +SVerticalBox::Slot().AutoHeight()[H(34,SAssignNew(NameField,SEditableTextBox)
                .Style(EditStyle()).Text(Txt(Data.Name)).SelectAllTextWhenFocused(true)
                .OnTextChanged_Lambda([this](const FText&){if(!bWritingName)bEdited=true;})
                .OnTextCommitted_Lambda([this](const FText&,ETextCommit::Type Method)
                    {if(Method==ETextCommit::OnEnter) Rename();}))]]
        +SHorizontalBox::Slot().AutoWidth().Padding(8,0,0,0).VAlign(VAlign_Bottom)
            [W(124,H(34,Button(T(TEXT("保存站名"),TEXT("Save name")),[this]{Rename();},[this]{return bEdited;})))]
        +SHorizontalBox::Slot().AutoWidth().Padding(20,0,20,0)[W(1,Strip(Gray(93)))]
        +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
            [W(173,H(42,Action(Center(Live([this]{return Data.bPaused?T(TEXT("恢复调度"),TEXT("Resume dispatch")):
                T(TEXT("暂停调度"),TEXT("Pause dispatch"));},13,Paper,true)),
            [this]{Command(Data.bPaused?Cmd::Resume:Cmd::Pause,Target.Get());})))],FMargin(14,9),true);
}
View SSkyRailWindow::Metric(const FString& Name,StringFn Value,BoolFn Good)
{
    auto Line=SNew(SHorizontalBox);
    if(Good) Line->AddSlot().AutoWidth().Padding(0,0,8,0).VAlign(VAlign_Center)[Dot(Good)];
    Line->AddSlot().FillWidth(1).VAlign(VAlign_Center)[SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[Text(Name,11,Light)]
        +SVerticalBox::Slot().AutoHeight()[Live(Value,14,Orange)]];
    auto Panel=Fill(Gray(28),Line,FMargin(10,2),true);
    Panel->SetToolTipText(TAttribute<FText>::CreateLambda([Value]{return Txt(Value());}));
    return H(51,Panel);
}
View SSkyRailWindow::Instruments()
{
    auto State=Live([this]{return Data.Status;},14,Paper,true);
    State->SetToolTipText(TAttribute<FText>::CreateLambda([this]{return Txt(Data.Status);}));
    auto DisplayBox=Fill(Gray(20),SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(95,SNew(SStationDiagram).Launcher(Data.bLauncher))]
        +SVerticalBox::Slot().FillHeight(1).VAlign(VAlign_Center).HAlign(HAlign_Center)[State],FMargin(6,3),true);
    auto Meter=[](const FString& Title, StringFn Value)
    {
        return Fill(Gray(29),Center(SNew(SVerticalBox)
            +SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[Live(Value,20,Paper,true)]
            +SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[Text(Title,11,Light)]),FMargin(4,1),true);
    };
    auto Comfort=[](const FString& Title,const TCHAR* Key)
    {
        return Action(SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,7,0)
                [Dot([Key]{return Preference(Key);},Orange)]
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                [Text(Title,11)], [Key]{Flip(Key);});
    };
    auto Slits=SNew(SVerticalBox);
    for(int32 I=0; I<3; ++I)
        Slits->AddSlot().AutoHeight().Padding(13,1.5f)
            [H(4,Fill(Gray(77),Strip(Gray(9)),FMargin(0,0,0,1),true))];
    auto Body=SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(136,DisplayBox)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)
            [Metric(T(TEXT("电力消耗"),TEXT("Power demand")),[this]{return Data.Power;},[this]{return Data.bPowered;})]
        +SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
            [Data.bLauncher?Metric(T(TEXT("弹射净空"),TEXT("Flight clearance")),[this]{return Data.Clearance;},[this]{return !Destination()||Data.bClear;})
            :Metric(T(TEXT("出口区段"),TEXT("Exit block")),[this]{return Data.Exit;},[this]{return Data.bExitClear;})]
        +SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
            [Metric(Data.bLauncher?T(TEXT("预计飞行时间"),TEXT("Estimated flight time")):T(TEXT("下一列到达"),TEXT("Next arrival")),
                    [this]{return Data.ETA.IsEmpty()?FString(TEXT("—")):Data.ETA;})]
        +SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)
            [H(63,SNew(SHorizontalBox)
                +SHorizontalBox::Slot().FillWidth(1).Padding(0,0,3,0)
                [Meter(T(TEXT("排队列车"),TEXT("Queued")),[this]{return FString::FromInt(Data.Waiting);})]
                +SHorizontalBox::Slot().FillWidth(1).Padding(3,0,0,0)
                [Meter(T(TEXT("在途列车"),TEXT("In transit")),[this]{return FString::FromInt(Data.Inbound);})])]
        +SVerticalBox::Slot().FillHeight(1).VAlign(VAlign_Center)[Slits]
        +SVerticalBox::Slot().AutoHeight().Padding(0,0,0,4)[Text(T(TEXT("驾驶室视角 · 本机设置"),TEXT("Cab camera · local settings")),11,Ink,true)]
        +SVerticalBox::Slot().AutoHeight()[H(40,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).Padding(0,0,2,0)
                [Comfort(T(TEXT("减轻震动"),TEXT("Less shake")),TEXT("ReduceShake"))]
            +SHorizontalBox::Slot().FillWidth(1).Padding(2,0,0,0)
                [Comfort(T(TEXT("减弱视野变化"),TEXT("Less FOV shift")),TEXT("ReduceFOV"))])];
    return Fill(Gray(134),Body,FMargin(11,13),true);
}
View SSkyRailWindow::Footer()
{
    auto Copy=[this]
    {
        if(FPlatformTime::Seconds()<MessageUntil) return Message;
        if(!Data.Feedback.IsEmpty()) return Data.Feedback;
        if(bRouting) return T(TEXT("选择各站不会修改时刻表。点击应用后才提交这条线路。"),
                             TEXT("Selecting stops leaves your existing timetable untouched until you apply the route."));
        return Data.bLauncher?
            T(TEXT("自动驾驶只填普通车站。手动发射请选择接收站，单车设置优先。"),
              TEXT("Schedule ordinary stops for automatic routing. For manual launch, select a receiver.")):
            T(TEXT("列车进入球形重力场后，边减速边转向、放平。出口受阻时留在泊位。"),
              TEXT("Trains slow, turn and level out inside the sphere. They hover until the exit is clear."));
    };
    return Fill(Gray(39),SNew(SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Live(Copy,12,Light)]
        +SHorizontalBox::Slot().AutoWidth().Padding(14,0).VAlign(VAlign_Center)
            [Live([this]{return Pages->GetActiveWidgetIndex()==2?T(TEXT("Esc  返回"),TEXT("Esc  Back")):T(TEXT("Esc  关闭"),TEXT("Esc  Close"));},12,Paper,true)],FMargin(15,2));
}
View SSkyRailWindow::PickRow(Pick Kind,bool Compact)
{
    auto Allowed=[this,Kind]
    {
        if(Kind==Pick::Train) return !Data.Trains.IsEmpty();
        if(Kind==Pick::Override) return Selected.IsValid();
        if(Kind==Pick::Remote || Kind==Pick::Return) return Row(Pick::Out,Out.Get())!=nullptr;
        return true;
    };
    auto Selection=Action(SNew(SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Live([this,Kind]{return Display(Kind);},14)]
        +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Text(TEXT(">"),14,Orange,true)],
        [this,Kind]{ShowPicker(Kind);},Allowed);
    Selection->SetToolTipText(TAttribute<FText>::CreateLambda([this,Kind]{return Txt(Display(Kind));}));
    return H(Compact?42:46,SNew(SHorizontalBox)
        +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[W(214,Text(PickerTitle(Kind),13,Light))]
        +SHorizontalBox::Slot().FillWidth(1)[Selection]);
}
View SSkyRailWindow::Dispatch()
{
    auto ShowDestination=[this]
    {
        if(!Selected.IsValid())return T(TEXT("列车停靠后可指定单车目的地"),TEXT("Dock a train to set its destination."));
        return T(TEXT("本次目的地    "),TEXT("This trip    "))+NameOf(Pick::Default,Destination());
    };
    auto ClearTrain=Button(T(TEXT("跟随默认"),TEXT("Use default")),[this]
    {
        const Weak Train=Selected;
        Refresh();
        if(Train.IsValid() && Train==Selected && Override()) Command(Cmd::ClearOverride,Train.Get());
    },[this]{return Selected.IsValid() && Override()!=nullptr;});
    auto Manual=Button(T(TEXT("手动弹射"),TEXT("Launch train")),[this]
    {
        const Weak Train=Selected;
        AActor* Receiver=Destination();
        Refresh();
        if(!Train.IsValid() || Train!=Selected || Train.Get()!=Data.CurrentTrain || !Receiver ||
           Receiver!=Destination() || !Data.bCanLaunch || Data.bPaused || !Data.bPowered || !Data.bClear)
        {
            Notice(T(TEXT("状态已变化，请重新检查站点"),TEXT("Conditions changed. Check the station again.")));
            return;
        }
        Command(Cmd::Launch,Train.Get(),Receiver);
    },[this]{
        return Data.bCanLaunch && Data.bPowered && Data.bClear && !Data.bPaused &&
               Selected.IsValid() && Selected.Get()==Data.CurrentTrain && Destination()!=nullptr;
    },true);
    auto Preview=Action(Center(Live([this]{return Data.bPreviewing?T(TEXT("收起预览"),TEXT("Hide preview")):
                                               T(TEXT("全息预览"),TEXT("Preview path"));})),
        [this]{Refresh(); if(Destination() || Data.bPreviewing) Command(Cmd::Preview,Target.Get(),Destination());},
        [this]{return Destination()!=nullptr || Data.bPreviewing;});
    Preview->SetToolTipText(Txt(T(
        TEXT("按地形与已加载的碰撞体检查净空。\n远处尚未加载的建筑可能漏检。"),
        TEXT("Checks terrain and loaded collision geometry.\nDistant structures may be missing until their area loads."))));
    auto RoundTrip=Button(T(TEXT("固定往返"),TEXT("Fixed route")),[this]{StartRoute();},
                          [this]{return bool(Apply) && Data.CurrentTrain!=nullptr;});
    RoundTrip->SetToolTipText(Txt(T(TEXT("可选。固定发射器和接收站。自动选路只需在机车时间表填写普通车站。"),TEXT("Optional. Pin a route here, or schedule ordinary stops in the locomotive for automatic routing."))));
    auto TargetLine=Fill(Gray(27),SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[Live(ShowDestination,15,Orange,true)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,4,0,0)
            [Live([this]
            {
                if(const auto* Train=Row(Pick::Train,Selected.Get());Train && !Train->Detail.IsEmpty()) return Train->Detail;
                return Data.Status;
            },12,Light)],FMargin(14,10),true);
    return SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(42,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Text(T(TEXT("列车调度"),TEXT("Dispatch")),18,Paper,true)]
            +SHorizontalBox::Slot().AutoWidth()[W(174,RoundTrip)])]
        +SVerticalBox::Slot().AutoHeight().Padding(0,15,0,13)[Divider()]
        +SVerticalBox::Slot().AutoHeight()[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1)[PickRow(Pick::Default)]
            +SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)[W(135,Button(T(TEXT("清除"),TEXT("Clear")),
                [this]{Command(Cmd::SetDefault,Target.Get());},[this]{return Data.DefaultReceiver!=nullptr;}))]]
        +SVerticalBox::Slot().AutoHeight().Padding(0,20,0,10)[Text(T(TEXT("单车设置"),TEXT("Individual train")),15,Paper,true)]
        +SVerticalBox::Slot().AutoHeight()[PickRow(Pick::Train)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,8,0,0)[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1)[PickRow(Pick::Override)]
            +SHorizontalBox::Slot().AutoWidth().Padding(6,0,0,0)[W(135,ClearTrain)]]
        +SVerticalBox::Slot().AutoHeight().Padding(0,16,0,0)[TargetLine]
        +SVerticalBox::Slot().FillHeight(1).VAlign(VAlign_Center)
            [Live([this]{
                if(!Data.CurrentTrain)
                    return T(TEXT("从入口轨驶入，沿两排半环之间的轨道停车。"),
                             TEXT("Enter on the approach track and stop between the two rows of half rings."));
                if(Data.bCanLaunch)
                    return T(TEXT("列车已就位。转向后轨道伸出，六对半环依次合拢。"),
                             TEXT("Train ready. After aiming, the rail extends and six pairs of coils close."));
                return T(TEXT("单车头朝前，最多四节车厢。接收站留空即可自动选路。"),
                         TEXT("One forward engine, up to four wagons. Leave the receiver unset to route automatically."));
            },12,Light)]
        +SVerticalBox::Slot().AutoHeight()[H(50,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).Padding(0,0,4,0)[Preview]
            +SHorizontalBox::Slot().FillWidth(1.25f).Padding(4,0,0,0)[Manual])];
}

View SSkyRailWindow::Berth(int32 Index)
{
    auto Active=[this,Index]
    {
        return Data.Slots.IsValidIndex(Index) && (Data.Slots[Index].Actor || !Data.Slots[Index].Name.IsEmpty());
    };
    const FString Label=(Index&1)?T(TEXT("右"),TEXT("Right")):T(TEXT("左"),TEXT("Left"));
    const FString Level=Index>=2?T(TEXT("上层"),TEXT(" upper")):T(TEXT("下层"),TEXT(" lower"));
    return Fill(Gray(26),SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,9,0)[Dot(Active,Violet)]
            +SHorizontalBox::Slot().FillWidth(1)[Text(Label+Level,12,Light)]
            +SHorizontalBox::Slot().AutoWidth()[Text(FString::Printf(TEXT("%02d"),Index+1),12,Gray(166),true)]]
        +SVerticalBox::Slot().FillHeight(1).VAlign(VAlign_Center)
            [Live([this,Index,Active]
            {
                if(!Active()) return T(TEXT("空闲"),TEXT("Free"));
                return Data.Slots[Index].Name.IsEmpty()?T(TEXT("已预约"),TEXT("Reserved")):Data.Slots[Index].Name;
            },16,Paper,true)]
        +SVerticalBox::Slot().AutoHeight()
            [Live([this,Index,Active]
            {
                if(!Active()) return T(TEXT("可接收列车"),TEXT("Ready for arrival"));
                return Data.Slots[Index].Detail;
            },12,Violet)],FMargin(15,12),true);
}
View SSkyRailWindow::Reception()
{
    auto Pair=[this](int32 First)
    {
        return SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).Padding(0,0,4,0)[Berth(First)]
            +SHorizontalBox::Slot().FillWidth(1).Padding(4,0,0,0)[Berth(First+1)];
    };
    return SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(40,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                [Text(T(TEXT("悬浮泊位"),TEXT("Holding berths")),18,Paper,true)]
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                [Live([this]
                {
                    int32 Used=0;
                    for(int32 I=0;I<4 && I<Data.Slots.Num();++I)
                        if(Data.Slots[I].Actor || !Data.Slots[I].Name.IsEmpty()) ++Used;
                    return FString::FromInt(Used)+T(TEXT(" / 4  已占用"),TEXT(" / 4  allocated"));
                },14,Violet,true)] )]
        +SVerticalBox::Slot().AutoHeight().Padding(0,14,0,12)[Divider()]
        +SVerticalBox::Slot().FillHeight(1).Padding(0,0,0,4)[Pair(2)]
        +SVerticalBox::Slot().FillHeight(1).Padding(0,4,0,12)[Pair(0)]
        +SVerticalBox::Slot().AutoHeight()[H(65,Fill(Gray(31),SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,10,0)
                [Dot([this]{return Data.bExitClear;})]
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,18,0)
                [Text(T(TEXT("中央释放通道"),TEXT("Central descent")),14,Paper,true)]
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Live([this]{return Data.Exit;},14,Orange)],FMargin(16,6),true))]
        +SVerticalBox::Slot().AutoHeight().Padding(0,14,0,3)
            [Text(T(TEXT("按抵达顺序落轨。上一列车尾驶离出口后，下一列才能下降。"),
                    TEXT("First arrival lands first. The rear wagon must clear the exit before the next descent.")),12,Light)];
}
View SSkyRailWindow::Routes()
{
    auto ReturnButton=Button(T(TEXT("返回调度"),TEXT("Dispatch")),[this]{bRouting=false;Back();});
    auto ApplyButton=Button(T(TEXT("应用往返时刻表"),TEXT("Apply round trip")),[this]{Submit();},[this]{return ValidRoute();},true);
    return SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(41,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,15,0)
                [Text(T(TEXT("往返设置"),TEXT("Round trip")),18,Paper,true)]
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                [Live([this]{return NameOf(Pick::Train,DraftTrain.Get());},14,Orange)]
            +SHorizontalBox::Slot().AutoWidth()[W(130,ReturnButton)])]
        +SVerticalBox::Slot().AutoHeight().Padding(0,13,0,8)
            [Text(T(TEXT("去程    从本弹射器出发"),TEXT("Outbound    From this launcher")),13,Blue,true)]
        +SVerticalBox::Slot().AutoHeight()[PickRow(Pick::Out,true)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)[PickRow(Pick::Remote,true)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,15,0,8)
            [Text(T(TEXT("返程    从异地铁路网返回"),TEXT("Inbound    Return from the remote network")),13,Violet,true)]
        +SVerticalBox::Slot().AutoHeight()[PickRow(Pick::Return,true)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)[PickRow(Pick::Home,true)]
        +SVerticalBox::Slot().AutoHeight().Padding(0,5,0,0)[PickRow(Pick::Local,true)]
        +SVerticalBox::Slot().FillHeight(1).VAlign(VAlign_Center)
            [Live([this]
            {
                if(!DraftTrain.IsValid() || DraftTrain.Get()!=Data.CurrentTrain)
                    return T(TEXT("原列车已离开，请返回调度页重新选择"),TEXT("The train has left. Return to Dispatch and select again."));
                if(!Out.IsValid()) return T(TEXT("先选择去程接收站，系统将筛选同一铁路网的站点。"),
                                           TEXT("Select the outbound receiver to filter stops by track network."));
                if(!ValidRoute()) return T(TEXT("选齐两侧的装卸站和对应的弹射、接收站。"),
                                           TEXT("Choose the remaining freight stops, launcher and receiver."));
                return T(TEXT("请检查两地回环轨道方向。应用将改写当前列车的行车安排。"),
                         TEXT("Check the return loops. Apply changes this train's route."));
            },13,Light)]
        +SVerticalBox::Slot().AutoHeight()[H(48,ApplyButton)];
}
View SSkyRailWindow::Picker()
{
    return SNew(SVerticalBox)
        +SVerticalBox::Slot().AutoHeight()[H(40,SNew(SHorizontalBox)
            +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
                [Live([this]{return PickerTitle(PickerKind);},17,Paper,true)]
            +SHorizontalBox::Slot().AutoWidth()[W(135,Button(T(TEXT("返回"),TEXT("Back")),[this]{Back();}))])]
        +SVerticalBox::Slot().AutoHeight().Padding(0,12,0,10)
            [H(42,SAssignNew(Search,SEditableTextBox).Style(EditStyle())
            .HintText(Txt(T(TEXT("输入名称以筛选"),TEXT("Filter by name"))))
            .OnTextChanged_Lambda([this](const FText&){Filter();}))]
        +SVerticalBox::Slot().FillHeight(1)[SAssignNew(List,SScrollBox)];
}
} // namespace SkyRailUI

bool FSkyRailPanel::ReduceShake() {return SkyRailUI::Preference(TEXT("ReduceShake"));}
bool FSkyRailPanel::ReduceFOV() {return SkyRailUI::Preference(TEXT("ReduceFOV"));}
bool FSkyRailPanel::IsOpen() {return SkyRailUI::Current.IsValid();}
void FSkyRailPanel::Close()
{
    if(const auto Panel=SkyRailUI::Current.Pin()) Panel->CloseWindow();
}
void FSkyRailPanel::Open(APlayerController* Player, AActor* Target, FRead Read, FSend Send, FApply ApplyRoute)
{
    if(!IsValid(Player) || !Player->IsLocalController() || !IsValid(Target) || !Player->GetWorld() ||
       Player->GetWorld()!=Target->GetWorld() || !Read || !Send) return;
    auto* Viewport=Player->GetWorld()->GetGameViewport();
    if(!Viewport) return;
    Close();
    auto Panel=SNew(SkyRailUI::SSkyRailWindow)
        .Player(Player).Target(Target).Read(MoveTemp(Read)).Send(MoveTemp(Send)).Apply(MoveTemp(ApplyRoute));
    SkyRailUI::Current=Panel;
    Viewport->AddViewportWidgetContent(Panel,9000);
    Player->bShowMouseCursor=true;
    FInputModeUIOnly Mode;
    Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
    Mode.SetWidgetToFocus(Panel);
    Player->SetInputMode(Mode);
}

