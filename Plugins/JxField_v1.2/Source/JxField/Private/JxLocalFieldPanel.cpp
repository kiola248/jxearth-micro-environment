#include "JxLocalPollutantVolumeActor.h"
#include "JxEnvironmentPanel.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Components/WidgetSwitcher.h"
#include "Components/ScrollBox.h"
#include "EngineUtils.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/ScaleBox.h"
#include "Components/ScaleBoxSlot.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"

void UJxLocalFieldPanel::NativeConstruct()
{
    Super::NativeConstruct();
    SetAlignmentInViewport(FVector2D::ZeroVector);
    SetPositionInViewport(FVector2D(16, 64), true);
    SetDesiredSizeInViewport(FVector2D(360, 700));
}

void UJxLocalFieldPanel::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    PanelSizing = WidgetTree->ConstructWidget<USizeBox>();
    PanelSizing->SetWidthOverride(360.f);
    PanelSizing->SetHeightOverride(700.f);
    WidgetTree->RootWidget = PanelSizing;
    UBorder* Border = WidgetTree->ConstructWidget<UBorder>();
    Border->SetBrushColor(FLinearColor(.012f, .02f, .035f, .94f));
    Border->SetPadding(FMargin(14.f));
    PanelScale = WidgetTree->ConstructWidget<UScaleBox>();
    PanelScale->SetStretch(EStretch::UserSpecified);
    PanelSizing->AddChild(PanelScale);
    auto* ScaleSlot = Cast<UScaleBoxSlot>(PanelScale->AddChild(Border));
    ScaleSlot->SetHorizontalAlignment(HAlign_Fill);
    ScaleSlot->SetVerticalAlignment(VAlign_Fill);
    UVerticalBox* Layout = WidgetTree->ConstructWidget<UVerticalBox>();
    Border->AddChild(Layout);
    auto* Heading = WidgetTree->ConstructWidget<UTextBlock>();
    Heading->SetText(FText::FromString(TEXT("Beijing01 · 演示控制")));
    Heading->SetColorAndOpacity(FSlateColor(FLinearColor::White));
    auto HeadingFont = Heading->GetFont(); HeadingFont.Size = 17; Heading->SetFont(HeadingFont);
    Layout->AddChildToVerticalBox(Heading)->SetPadding(FMargin(0, 0, 0, 10));
    auto* TabRow = WidgetTree->ConstructWidget<UHorizontalBox>();
    Layout->AddChildToVerticalBox(TabRow)->SetPadding(FMargin(0, 0, 0, 8));
    Pages = WidgetTree->ConstructWidget<UWidgetSwitcher>(UWidgetSwitcher::StaticClass(), TEXT("ControlPages"));
    Layout->AddChildToVerticalBox(Pages)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* DataScroll = WidgetTree->ConstructWidget<UScrollBox>();
    Pages->AddChild(DataScroll);
    UVerticalBox* Contents = WidgetTree->ConstructWidget<UVerticalBox>();
    DataScroll->AddChild(Contents);

    const auto AddText = [&](const FString& Text, int32 Size, FLinearColor Colour)
    {
        UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(FText::FromString(Text));
        Label->SetColorAndOpacity(FSlateColor(Colour));
        Label->SetAutoWrapText(true);
        FSlateFontInfo Font = Label->GetFont();
        Font.Size = Size;
        Label->SetFont(Font);
        Contents->AddChildToVerticalBox(Label)->SetPadding(FMargin(0, 0, 0, 8));
        return Label;
    };
    AddText(TEXT("Beijing01 | OpenFOAM PM2.5"), 18, FLinearColor::White);
    Readout = AddText(TEXT("正在加载本地浓度场……"), 13, FLinearColor(.88f, .94f, 1.f));
    Timeline = WidgetTree->ConstructWidget<USlider>();
    Timeline->SetMinValue(0);
    Timeline->SetMaxValue(1);
    Timeline->SetStepSize(.001f);
    Timeline->OnValueChanged.AddDynamic(this, &UJxLocalFieldPanel::TimelineChanged);
    Contents->AddChildToVerticalBox(Timeline)->SetPadding(FMargin(0, 2, 0, 12));

    UHorizontalBox* RowA = WidgetTree->ConstructWidget<UHorizontalBox>();
    UHorizontalBox* RowB = WidgetTree->ConstructWidget<UHorizontalBox>();
    Contents->AddChildToVerticalBox(RowA)->SetPadding(FMargin(0, 0, 0, 6));
    Contents->AddChildToVerticalBox(RowB)->SetPadding(FMargin(0, 0, 0, 10));
    const auto AddButton = [&](UHorizontalBox* Row, const TCHAR* Text)
    {
        UButton* Button = WidgetTree->ConstructWidget<UButton>();
        Button->SetBackgroundColor(FLinearColor(.1f, .18f, .24f, 1.f));
        UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(FText::FromString(Text));
        Label->SetColorAndOpacity(FSlateColor(FLinearColor::White));
        FSlateFontInfo Font = Label->GetFont();
        Font.Size = 12;
        Label->SetFont(Font);
        Button->AddChild(Label);
        UHorizontalBoxSlot* Slot = Row->AddChildToHorizontalBox(Button);
        Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Slot->SetPadding(FMargin(2.f));
        return Button;
    };
    EnvironmentTab = AddButton(TabRow, TEXT("天气与环境"));
    DataTab = AddButton(TabRow, TEXT("数据与播放"));
    EnvironmentTab->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::ShowEnvironment);
    DataTab->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::ShowData);
    AddButton(RowA, TEXT("播放 / 暂停"))->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::PlayClicked);
    AddButton(RowA, TEXT("烟雾 / 浓度配色"))->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::StyleClicked);
    AddButton(RowB, TEXT("风场开关"))->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::WindClicked);
    AddButton(RowB, TEXT("烟雾开关"))->OnClicked.AddDynamic(this, &UJxLocalFieldPanel::SmokeClicked);
    ModeReadout = AddText(TEXT(""), 12, FLinearColor(.8f, .9f, .95f));
    UHorizontalBox* Swatches = WidgetTree->ConstructWidget<UHorizontalBox>();
    Contents->AddChildToVerticalBox(Swatches)->SetPadding(FMargin(0, 0, 0, 6));
    const FLinearColor Colours[] = {FLinearColor::FromSRGBColor(FColor(57,189,221)), FLinearColor::FromSRGBColor(FColor(255,204,85)), FLinearColor::FromSRGBColor(FColor(239,75,53))};
    for (const FLinearColor& Colour : Colours)
    {
        UBorder* Swatch = WidgetTree->ConstructWidget<UBorder>();
        Swatch->SetBrushColor(Colour);
        Swatch->SetPadding(FMargin(0, 3));
        Swatches->AddChildToHorizontalBox(Swatch)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    }
    AddText(TEXT("浓度配色：低浓度  →  高浓度"), 11, FLinearColor(.75f, .82f, .88f));
    AddText(TEXT("高度按 UE 地面贴合展示。浓度与风速使用原始 NC 计算结果。"), 11, FLinearColor(.65f, .75f, .82f));
    if (auto* EnvironmentPanel = CreateWidget<UJxEnvironmentPanel>(GetWorld(), UJxEnvironmentPanel::StaticClass()))
        Pages->AddChild(EnvironmentPanel);
    ShowEnvironment();
}

void UJxLocalFieldPanel::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
    Super::NativeTick(Geometry, DeltaSeconds);
    const float Scale = FMath::Max(.01f, UWidgetLayoutLibrary::GetViewportScale(this));
    const FVector2D Viewport = UWidgetLayoutLibrary::GetViewportSize(this);
    if (Viewport.X > 0 && Viewport.Y > 0)
    {
        const FVector2D Size(FMath::Clamp(Viewport.X - 32.f, 240.f, 360.f), FMath::Clamp(Viewport.Y - 88.f, 160.f, 780.f));
        if (!Size.Equals(LastPanelSize, .5f) || !FMath::IsNearlyEqual(Scale, LastViewportScale))
        {
            // Keep demo controls readable even when the project's global DPI curve shrinks small viewports.
            PanelSizing->SetWidthOverride(Size.X / Scale); PanelSizing->SetHeightOverride(Size.Y / Scale);
            PanelScale->SetUserSpecifiedScale(1.f / Scale);
            SetDesiredSizeInViewport(Size / Scale);
            SetPositionInViewport(FVector2D(16, 64), true);
            LastPanelSize = Size; LastViewportScale = Scale;
        }
    }
    const AJxLocalPollutantVolumeActor* Actor = FieldActor.Get();
    if (!Actor || !Readout || !Timeline || !ModeReadout)
    {
        return;
    }
    Updating = true;
    Timeline->SetValue(Actor->DurationSeconds > 0 ? Actor->SimulationTimeSeconds / Actor->DurationSeconds : 0.f);
    Updating = false;
    Readout->SetText(FText::FromString(FString::Printf(
        TEXT("%s  |  %.1f / %.1f 分钟  |  %.0f 倍\nPM2.5：%.2f - %.5f μg/m³\n背景：%.2f μg/m³（透明）"),
        Actor->Playing ? TEXT("播放中") : TEXT("已暂停"), Actor->SimulationTimeSeconds / 60.f,
        Actor->DurationSeconds / 60.f, Actor->PlaybackRate, Actor->BackgroundConcentration,
        Actor->MaximumConcentration, Actor->BackgroundConcentration)));
    ModeReadout->SetText(FText::FromString(FString::Printf(
        TEXT("%s | 烟雾%s | 风场%s\n全部高度；地面覆盖率 %.1f%%"),
        Actor->DisplayStyle == EJxLocalSmokeStyle::Smoke ? TEXT("灰白烟雾") : TEXT("浓度配色"),
        Actor->ShowSmoke ? TEXT("开") : TEXT("关"), Actor->ShowWind ? TEXT("开") : TEXT("关"),
        Actor->GroundCoveragePercent)));
}

void UJxLocalFieldPanel::PlayClicked()
{
    if (AJxLocalPollutantVolumeActor* Actor = FieldActor.Get())
    {
        Actor->TogglePlayback();
    }
}

void UJxLocalFieldPanel::StyleClicked()
{
    if (AJxLocalPollutantVolumeActor* Actor = FieldActor.Get())
    {
        Actor->DisplayStyle = Actor->DisplayStyle == EJxLocalSmokeStyle::Smoke
            ? EJxLocalSmokeStyle::Concentration : EJxLocalSmokeStyle::Smoke;
    }
}

void UJxLocalFieldPanel::WindClicked()
{
    if (AJxLocalPollutantVolumeActor* Actor = FieldActor.Get())
    {
        Actor->ShowWind = !Actor->ShowWind;
    }
}

void UJxLocalFieldPanel::SmokeClicked()
{
    if (AJxLocalPollutantVolumeActor* Actor = FieldActor.Get())
    {
        Actor->ShowSmoke = !Actor->ShowSmoke;
    }
}

void UJxLocalFieldPanel::TimelineChanged(float Value)
{
    if (!Updating)
    {
        if (AJxLocalPollutantVolumeActor* Actor = FieldActor.Get())
        {
            Actor->SetSimulationTime(Value * Actor->DurationSeconds);
        }
    }
}

void UJxLocalFieldPanel::ShowEnvironment()
{
    Pages->SetActiveWidgetIndex(1);
    EnvironmentTab->SetBackgroundColor(FLinearColor(.025f, .38f, .48f));
    DataTab->SetBackgroundColor(FLinearColor(.1f, .18f, .24f));
}
void UJxLocalFieldPanel::ShowData()
{
    Pages->SetActiveWidgetIndex(0);
    DataTab->SetBackgroundColor(FLinearColor(.025f, .38f, .48f));
    EnvironmentTab->SetBackgroundColor(FLinearColor(.1f, .18f, .24f));
}
