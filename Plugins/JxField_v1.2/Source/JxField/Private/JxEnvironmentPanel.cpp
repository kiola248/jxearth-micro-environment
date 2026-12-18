#include "JxEnvironmentPanel.h"
#include "JxMicroEnvironmentActor.h"
#include "EngineUtils.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CheckBox.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/ExpandableArea.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/SpinBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"

namespace
{
const FLinearColor TextColour(.87f, .93f, .98f);
const FLinearColor MutedColour(.6f, .73f, .82f);
const FLinearColor ButtonColour(.08f, .16f, .23f);
const FLinearColor SelectedColour(.025f, .38f, .48f);
FString LocalDate(const FDateTime& Value)
{
    return Value.ToString(TEXT("%Y-%m-%d %H:%M:%S"));
}
}

void UJxEnvironmentPanel::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("EnvironmentScroll"));
    Scroll->SetScrollBarVisibility(ESlateVisibility::Visible);
    Scroll->SetConsumeMouseWheel(EConsumeMouseWheel::WhenScrollingPossible);
    WidgetTree->RootWidget = Scroll;
    Controls = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Controls);

    auto Text = [&](const FString& Value, int32 Size = 12)
    {
        UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(FText::FromString(Value));
        Label->SetAutoWrapText(true);
        Label->SetColorAndOpacity(FSlateColor(TextColour));
        auto Font = Label->GetFont(); Font.Size = Size; Label->SetFont(Font);
        return Label;
    };
    auto Section = [&](const TCHAR* Value)
    {
        auto* Label = Text(Value, 14);
        Controls->AddChildToVerticalBox(Label)->SetPadding(FMargin(0, 10, 0, 6));
    };
    auto Button = [&](UHorizontalBox* Row, const TCHAR* Value, const FName Name)
    {
        auto* Result = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
        Result->SetBackgroundColor(ButtonColour);
        auto* Label = Text(Value); Label->SetAutoWrapText(false);
        Result->AddChild(Label);
        auto* Slot = Row->AddChildToHorizontalBox(Result);
        Slot->SetPadding(FMargin(2, 0)); Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Result->SetToolTipText(FText::FromString(Value));
        return Result;
    };
    auto Check = [&](const TCHAR* Value, const FName Name)
    {
        auto* Result = WidgetTree->ConstructWidget<UCheckBox>(UCheckBox::StaticClass(), Name);
        auto* Label = Text(Value); Label->SetAutoWrapText(false);
        Result->AddChild(Label);
        Controls->AddChildToVerticalBox(Result)->SetPadding(FMargin(0, 3));
        return Result;
    };
    auto Number = [&](UVerticalBox* Parent, const TCHAR* Label, const FName Name, float Min, float Max, float Delta, int32 Digits)
    {
        auto* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
        Parent->AddChildToVerticalBox(Row)->SetPadding(FMargin(0, 3));
        auto* Caption = Text(Label);
        auto* CaptionSlot = Row->AddChildToHorizontalBox(Caption);
        CaptionSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        CaptionSlot->SetVerticalAlignment(VAlign_Center);
        auto* Size = WidgetTree->ConstructWidget<USizeBox>(); Size->SetWidthOverride(128);
        Row->AddChildToHorizontalBox(Size);
        auto* Result = WidgetTree->ConstructWidget<USpinBox>(USpinBox::StaticClass(), Name);
        Result->SetMinValue(Min); Result->SetMaxValue(Max);
        Result->SetMinSliderValue(Min); Result->SetMaxSliderValue(Max);
        Result->SetDelta(Delta);
        Result->SetMinFractionalDigits(Digits); Result->SetMaxFractionalDigits(Digits);
        Result->SetForegroundColor(FSlateColor(FLinearColor(.03f, .06f, .09f)));
        auto Font = Result->GetFont(); Font.Size = 12; Result->SetFont(Font);
        Result->SetToolTipText(FText::FromString(TEXT("左右拖动调整，或点击数字直接输入")));
        Size->AddChild(Result); Numbers.Add(Result);
        return Result;
    };
    StatusText = Text(TEXT("正在连接环境控制器……"), 11);
    Controls->AddChildToVerticalBox(StatusText)->SetPadding(FMargin(0, 0, 0, 6));
    Section(TEXT("天气预设"));
    auto* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
    Controls->AddChildToVerticalBox(Row);
    Presets = {Button(Row, TEXT("白天"), TEXT("DayPreset")), Button(Row, TEXT("夜晚"), TEXT("NightPreset")),
               Button(Row, TEXT("雨天"), TEXT("RainPreset")), Button(Row, TEXT("雪天"), TEXT("SnowPreset"))};
    Presets[0]->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::DayClicked);
    Presets[1]->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::NightClicked);
    Presets[2]->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::RainClicked);
    Presets[3]->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::SnowClicked);
    auto* Hint = Text(TEXT("白天 / 夜晚切换为手动时间；雨雪保留当前时间。"), 10);
    Hint->SetColorAndOpacity(FSlateColor(MutedColour));
    Controls->AddChildToVerticalBox(Hint)->SetPadding(FMargin(0, 5));

    Section(TEXT("云层"));
    CloudsCheck = Check(TEXT("开启体积云"), TEXT("CloudsEnabled"));
    CloudsCheck->OnCheckStateChanged.AddDynamic(this, &UJxEnvironmentPanel::CloudsChanged);
    auto* CloudTypeRow = WidgetTree->ConstructWidget<UHorizontalBox>();
    Controls->AddChildToVerticalBox(CloudTypeRow)->SetPadding(FMargin(0, 3));
    CloudTypeRow->AddChildToHorizontalBox(Text(TEXT("云型")))->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    CloudTypeChoice = WidgetTree->ConstructWidget<UComboBoxString>(UComboBoxString::StaticClass(), TEXT("CloudType"));
    CloudTypeChoice->AddOption(TEXT("积云")); CloudTypeChoice->AddOption(TEXT("层云")); CloudTypeChoice->AddOption(TEXT("层积云"));
    CloudTypeChoice->SetToolTipText(FText::FromString(TEXT("形态预设；云量和云底高度保持独立，天气预设保留所选云型")));
    CloudTypeChoice->OnSelectionChanged.AddDynamic(this, &UJxEnvironmentPanel::CloudTypeChanged);
    CloudTypeRow->AddChildToHorizontalBox(CloudTypeChoice)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Number(Controls, TEXT("云量（%）"), TEXT("CloudCoverage"), 0, 100, 1, 0)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::CoverageChanged);
    Number(Controls, TEXT("云底高度（米）"), TEXT("CloudHeight"), 100, 20000, 100, 0)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::HeightChanged);
    Section(TEXT("降水"));
    PrecipitationCheck = Check(TEXT("开启降水"), TEXT("PrecipitationEnabled"));
    PrecipitationCheck->OnCheckStateChanged.AddDynamic(this, &UJxEnvironmentPanel::PrecipitationChanged);
    auto* TypeRow = WidgetTree->ConstructWidget<UHorizontalBox>();
    Controls->AddChildToVerticalBox(TypeRow)->SetPadding(FMargin(0, 3));
    TypeRow->AddChildToHorizontalBox(Text(TEXT("降水类型")))->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    TypeChoice = WidgetTree->ConstructWidget<UComboBoxString>(UComboBoxString::StaticClass(), TEXT("PrecipitationType"));
    TypeChoice->AddOption(TEXT("雨")); TypeChoice->AddOption(TEXT("雪"));
    TypeChoice->OnSelectionChanged.AddDynamic(this, &UJxEnvironmentPanel::TypeChanged);
    TypeRow->AddChildToHorizontalBox(TypeChoice)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Number(Controls, TEXT("降水强度（%）"), TEXT("PrecipitationIntensity"), 0, 100, 1, 0)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::IntensityChanged);
    Section(TEXT("光照与雾"));
    Number(Controls, TEXT("环境光照（倍）"), TEXT("AmbientLight"), 0, 10, .1f, 2)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::LightChanged);
    Number(Controls, TEXT("近地雾浓度"), TEXT("GroundFog"), 0, 1, .001f, 3)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::FogChanged);

    auto* Advanced = WidgetTree->ConstructWidget<UExpandableArea>(UExpandableArea::StaticClass(), TEXT("AtmosphereAdvanced"));
    Advanced->SetContentForSlot(TEXT("Header"), Text(TEXT("大气散射与雾衰减"), 12));
    auto* AdvancedContents = WidgetTree->ConstructWidget<UVerticalBox>();
    Advanced->SetContentForSlot(TEXT("Body"), AdvancedContents);
    Controls->AddChildToVerticalBox(Advanced)->SetPadding(FMargin(0, 5));
    Number(AdvancedContents, TEXT("雾高度衰减"), TEXT("FogFalloff"), .001f, 2, .01f, 3)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::FalloffChanged);
    Number(AdvancedContents, TEXT("瑞利散射（倍）"), TEXT("Rayleigh"), 0, 10, .1f, 2)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::RayleighChanged);
    Number(AdvancedContents, TEXT("米氏散射（倍）"), TEXT("Mie"), 0, 10, .1f, 2)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::MieChanged);
    Number(AdvancedContents, TEXT("米氏各向异性"), TEXT("MieAnisotropy"), 0, .99f, .01f, 2)->OnValueChanged.AddDynamic(this, &UJxEnvironmentPanel::AnisotropyChanged);

    Section(TEXT("环境时间"));
    SyncCheck = Check(TEXT("与数据时间同步"), TEXT("TimeSync"));
    SyncCheck->OnCheckStateChanged.AddDynamic(this, &UJxEnvironmentPanel::SyncChanged);
    TimeSourceText = Text(TEXT(""), 11);
    Controls->AddChildToVerticalBox(TimeSourceText)->SetPadding(FMargin(0, 3));
    auto DateRow = [&](const TCHAR* Caption, const FName InputName, const FName ButtonName, UEditableTextBox*& Input, UButton*& Apply)
    {
        Controls->AddChildToVerticalBox(Text(Caption, 11))->SetPadding(FMargin(0, 5, 0, 3));
        auto* DateLine = WidgetTree->ConstructWidget<UHorizontalBox>();
        Controls->AddChildToVerticalBox(DateLine);
        Input = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), InputName);
        Input->SetHintText(FText::FromString(TEXT("2025-06-21 08:00:00")));
        Input->SetToolTipText(FText::FromString(TEXT("当地日期时间，格式：年-月-日 时:分:秒；点击应用生效")));
        Input->WidgetStyle.TextStyle.Font.Size = 11;
        Input->WidgetStyle.SetForegroundColor(FSlateColor(FLinearColor(.03f, .06f, .09f)));
        DateLine->AddChildToHorizontalBox(Input)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Apply = Button(DateLine, TEXT("应用"), ButtonName);
        auto* ApplySlot = Cast<UHorizontalBoxSlot>(Apply->Slot);
        ApplySlot->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
        ApplySlot->SetPadding(FMargin(5, 0, 0, 0));
    };
    UEditableTextBox* Ref; UEditableTextBox* Manual; UButton* RefApply; UButton* ManApply;
    DateRow(TEXT("参考日期与数据起始时间（当地）"), TEXT("ReferenceDateTime"), TEXT("ApplyReferenceTime"), Ref, RefApply);
    DateRow(TEXT("手动日期时间（关闭同步时生效）"), TEXT("ManualDateTime"), TEXT("ApplyManualTime"), Manual, ManApply);
    ReferenceInput = Ref; ReferenceApply = RefApply; ManualInput = Manual; ManualApply = ManApply;
    ReferenceApply->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::ReferenceClicked);
    ManualApply->OnClicked.AddDynamic(this, &UJxEnvironmentPanel::ManualClicked);
    ValidationText = Text(TEXT(""), 11); ValidationText->SetColorAndOpacity(FSlateColor(FLinearColor(1, .65f, .25f)));
    Controls->AddChildToVerticalBox(ValidationText)->SetPadding(FMargin(0, 5));
    Controls->AddChildToVerticalBox(Text(TEXT("天气仅影响环境展示，污染浓度和风场保持 NC 原始数据。"), 10))->SetPadding(FMargin(0, 6));
    Refresh();
}

AJxMicroEnvironmentActor* UJxEnvironmentPanel::ResolveEnvironment()
{
    if (Environment.IsValid()) return Environment.Get();
    if (GetWorld()) for (TActorIterator<AJxMicroEnvironmentActor> It(GetWorld()); It; ++It)
    {
        Environment = *It; return *It;
    }
    return nullptr;
}

void UJxEnvironmentPanel::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
    Super::NativeTick(Geometry, DeltaSeconds);
    Refresh();
}

void UJxEnvironmentPanel::Refresh()
{
    if (!Controls) return;
    auto* E = ResolveEnvironment();
    Controls->SetIsEnabled(E != nullptr);
    if (!E) { StatusText->SetText(FText::FromString(TEXT("未找到微观环境控制器"))); return; }
    TGuardValue<bool> Guard(Updating, true);
    StatusText->SetText(FText::FromString(FString::Printf(TEXT("%s\n%s · 太阳高度 %.1f°"),
        *LocalDate(E->EffectiveLocalDateTime), E->SyncToDataTime ? TEXT("跟随数据时间") : TEXT("手动环境时间"),
        E->SolarElevationDegrees)));
    StatusText->SetToolTipText(FText::FromString(E->Status));
    CloudsCheck->SetIsChecked(E->VolumetricClouds);
    CloudTypeChoice->SetIsEnabled(E->VolumetricClouds);
    if (CloudTypeChoice->GetSelectedIndex() != static_cast<int32>(E->CloudType))
        CloudTypeChoice->SetSelectedIndex(static_cast<int32>(E->CloudType));
    PrecipitationCheck->SetIsChecked(E->Precipitation);
    SyncCheck->SetIsChecked(E->SyncToDataTime);
    const FString Type = E->PrecipitationType == EJxEnvironmentPrecipitation::Rain ? TEXT("雨") : TEXT("雪");
    if (TypeChoice->GetSelectedOption() != Type) TypeChoice->SetSelectedOption(Type);
    const float Values[] = {E->CloudCoverage * 100, E->CloudBaseMeters, E->PrecipitationIntensity * 100,
        E->AmbientLightScale, E->GroundFogDensity, E->FogHeightFalloff, E->RayleighScale, E->MieScale, E->MieAnisotropy};
    for (int32 I = 0; I < Numbers.Num(); ++I)
        if (!FMath::IsNearlyEqual(Numbers[I]->GetValue(), Values[I])) Numbers[I]->SetValue(Values[I]);
    Numbers[0]->SetIsEnabled(E->VolumetricClouds); Numbers[1]->SetIsEnabled(E->VolumetricClouds);
    Numbers[2]->SetIsEnabled(E->Precipitation); TypeChoice->SetIsEnabled(E->Precipitation);
    for (int32 I = 0; I < Presets.Num(); ++I)
        Presets[I]->SetBackgroundColor(static_cast<int32>(E->Preset) == I ? SelectedColour : ButtonColour);
    TimeSourceText->SetText(FText::FromString(FString::Printf(
        TEXT("UTC%+.1f · 纬度 %.4f / 经度 %.4f\n%s\n正北参考角：UE +X 顺时针 %.1f°\n%s"),
        E->UtcOffsetHours, E->Latitude, E->Longitude,
        E->LocationIsReference ? TEXT("定位：参考位置（尚未完成地理配准）") : TEXT("定位：场景设定（由用户确认）"),
        E->NorthYawDegrees,
        E->HasAbsoluteDataStart ? TEXT("使用已知数据 UTC 起点；参考时间不参与计算") : TEXT("原始时间无完整日期，使用下方参考起点"))));
    const FString Ref = LocalDate(E->ReferenceLocalStart), Manual = LocalDate(E->ManualLocalDateTime);
    if (LastReference != Ref) { ReferenceInput->SetText(FText::FromString(Ref)); LastReference = Ref; }
    if (LastManual != Manual) { ManualInput->SetText(FText::FromString(Manual)); LastManual = Manual; }
    ReferenceInput->SetIsEnabled(!E->HasAbsoluteDataStart); ReferenceApply->SetIsEnabled(!E->HasAbsoluteDataStart);
    ManualInput->SetIsEnabled(!E->SyncToDataTime); ManualApply->SetIsEnabled(!E->SyncToDataTime);
}

void UJxEnvironmentPanel::Change(float AJxMicroEnvironmentActor::* Member, float Value)
{
    if (Updating) return;
    if (auto* E = ResolveEnvironment()) { E->*Member = Value; E->ApplyEnvironment(); }
}
void UJxEnvironmentPanel::DayClicked()
{
    if (auto* E = ResolveEnvironment()) { E->ManualLocalDateTime = E->EffectiveLocalDateTime; E->SyncToDataTime = false; E->DayPreset(); ValidationText->SetText(FText::GetEmpty()); Refresh(); }
}
void UJxEnvironmentPanel::NightClicked()
{
    if (auto* E = ResolveEnvironment()) { E->ManualLocalDateTime = E->EffectiveLocalDateTime; E->SyncToDataTime = false; E->NightPreset(); ValidationText->SetText(FText::GetEmpty()); Refresh(); }
}
void UJxEnvironmentPanel::RainClicked()
{
    if (auto* E = ResolveEnvironment())
    {
        const FDateTime Manual = E->ManualLocalDateTime;
        E->RainPreset(); E->ManualLocalDateTime = Manual; E->ApplyEnvironment(); Refresh();
    }
}
void UJxEnvironmentPanel::SnowClicked()
{
    if (auto* E = ResolveEnvironment())
    {
        const FDateTime Manual = E->ManualLocalDateTime;
        E->SnowPreset(); E->ManualLocalDateTime = Manual; E->ApplyEnvironment(); Refresh();
    }
}
void UJxEnvironmentPanel::CloudsChanged(bool Value)
{
    if (!Updating) if (auto* E = ResolveEnvironment()) { E->VolumetricClouds = Value; E->ApplyEnvironment(); Refresh(); }
}
void UJxEnvironmentPanel::PrecipitationChanged(bool Value)
{
    if (!Updating) if (auto* E = ResolveEnvironment()) { E->Precipitation = Value; E->ApplyEnvironment(); Refresh(); }
}
void UJxEnvironmentPanel::SyncChanged(bool Value)
{
    if (!Updating) if (auto* E = ResolveEnvironment())
    {
        if (!Value) E->ManualLocalDateTime = E->EffectiveLocalDateTime;
        E->SyncToDataTime = Value; E->ApplyEnvironment(); Refresh();
    }
}
void UJxEnvironmentPanel::TypeChanged(FString Value, ESelectInfo::Type Selection)
{
    if (!Updating) if (auto* E = ResolveEnvironment())
    {
        E->PrecipitationType = Value == TEXT("雪") ? EJxEnvironmentPrecipitation::Snow : EJxEnvironmentPrecipitation::Rain;
        E->ApplyEnvironment();
    }
}
void UJxEnvironmentPanel::CoverageChanged(float V) { Change(&AJxMicroEnvironmentActor::CloudCoverage, V / 100); }
void UJxEnvironmentPanel::HeightChanged(float V) { Change(&AJxMicroEnvironmentActor::CloudBaseMeters, V); }
void UJxEnvironmentPanel::IntensityChanged(float V) { Change(&AJxMicroEnvironmentActor::PrecipitationIntensity, V / 100); }
void UJxEnvironmentPanel::LightChanged(float V) { Change(&AJxMicroEnvironmentActor::AmbientLightScale, V); }
void UJxEnvironmentPanel::FogChanged(float V) { Change(&AJxMicroEnvironmentActor::GroundFogDensity, V); }
void UJxEnvironmentPanel::FalloffChanged(float V) { Change(&AJxMicroEnvironmentActor::FogHeightFalloff, V); }
void UJxEnvironmentPanel::RayleighChanged(float V) { Change(&AJxMicroEnvironmentActor::RayleighScale, V); }
void UJxEnvironmentPanel::MieChanged(float V) { Change(&AJxMicroEnvironmentActor::MieScale, V); }
void UJxEnvironmentPanel::AnisotropyChanged(float V) { Change(&AJxMicroEnvironmentActor::MieAnisotropy, V); }
void UJxEnvironmentPanel::ReferenceClicked() { ApplyDate(true); }
void UJxEnvironmentPanel::ManualClicked() { ApplyDate(false); }

void UJxEnvironmentPanel::ApplyDate(bool Reference)
{
    auto* E = ResolveEnvironment();
    if (!E || (Reference && E->HasAbsoluteDataStart) || (!Reference && E->SyncToDataTime)) return;
    FString Value = (Reference ? ReferenceInput : ManualInput)->GetText().ToString().TrimStartAndEnd();
    Value.ReplaceInline(TEXT(" "), TEXT("T"));
    FDateTime Date;
    if (Value.Len() != 19 || !FDateTime::ParseIso8601(*Value, Date) || Date.GetYear() < 1900 || Date.GetYear() > 2100)
    {
        ValidationText->SetText(FText::FromString(TEXT("请输入有效当地时间，如 2025-06-21 08:00:00（1900～2100 年）。")));
        return;
    }
    if (Reference) E->ReferenceLocalStart = Date; else E->ManualLocalDateTime = Date;
    E->ApplyEnvironment();
    ValidationText->SetText(FText::FromString(TEXT("时间已应用")));
    Refresh();
}

void UJxEnvironmentPanel::CloudTypeChanged(FString Value, ESelectInfo::Type Selection)
{
    if (Updating) return;
    if (auto* E = ResolveEnvironment())
    {
        const int32 Index = CloudTypeChoice->FindOptionIndex(Value);
        if (Index < 0 || Index > 2) return;
        E->CloudType = static_cast<EJxEnvironmentCloudType>(Index);
        E->ApplyEnvironment();
    }
}
