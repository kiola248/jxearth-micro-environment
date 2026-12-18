#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Types/SlateEnums.h"
#include "JxEnvironmentPanel.generated.h"

class AJxMicroEnvironmentActor;
class UButton;
class UCheckBox;
class UComboBoxString;
class UEditableTextBox;
class USpinBox;
class UTextBlock;
class UVerticalBox;

/** Runtime controls for presentation only; never writes the NC data actor. */
UCLASS()
class JXFIELD_API UJxEnvironmentPanel : public UUserWidget
{
    GENERATED_BODY()
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
private:
    TWeakObjectPtr<AJxMicroEnvironmentActor> Environment;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Controls;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> StatusText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> TimeSourceText;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ValidationText;
    UPROPERTY(Transient) TObjectPtr<UCheckBox> CloudsCheck;
    UPROPERTY(Transient) TObjectPtr<UCheckBox> PrecipitationCheck;
    UPROPERTY(Transient) TObjectPtr<UCheckBox> SyncCheck;
    UPROPERTY(Transient) TObjectPtr<UComboBoxString> TypeChoice;
    UPROPERTY(Transient) TObjectPtr<UComboBoxString> CloudTypeChoice;
    UPROPERTY(Transient) TArray<TObjectPtr<USpinBox>> Numbers;
    UPROPERTY(Transient) TArray<TObjectPtr<UButton>> Presets;
    UPROPERTY(Transient) TObjectPtr<UEditableTextBox> ReferenceInput;
    UPROPERTY(Transient) TObjectPtr<UEditableTextBox> ManualInput;
    UPROPERTY(Transient) TObjectPtr<UButton> ReferenceApply;
    UPROPERTY(Transient) TObjectPtr<UButton> ManualApply;
    FString LastReference, LastManual;
    bool Updating = false;
    AJxMicroEnvironmentActor* ResolveEnvironment();
    void Refresh();
    void Change(float AJxMicroEnvironmentActor::* Member, float Value);
    void ApplyDate(bool Reference);
    UFUNCTION() void DayClicked();
    UFUNCTION() void NightClicked();
    UFUNCTION() void RainClicked();
    UFUNCTION() void SnowClicked();
    UFUNCTION() void CloudsChanged(bool Checked);
    UFUNCTION() void PrecipitationChanged(bool Checked);
    UFUNCTION() void SyncChanged(bool Checked);
    UFUNCTION() void CloudTypeChanged(FString Value, ESelectInfo::Type Selection);
    UFUNCTION() void TypeChanged(FString Value, ESelectInfo::Type Selection);
    UFUNCTION() void CoverageChanged(float Value);
    UFUNCTION() void HeightChanged(float Value);
    UFUNCTION() void IntensityChanged(float Value);
    UFUNCTION() void LightChanged(float Value);
    UFUNCTION() void FogChanged(float Value);
    UFUNCTION() void FalloffChanged(float Value);
    UFUNCTION() void RayleighChanged(float Value);
    UFUNCTION() void MieChanged(float Value);
    UFUNCTION() void AnisotropyChanged(float Value);
    UFUNCTION() void ReferenceClicked();
    UFUNCTION() void ManualClicked();
};
