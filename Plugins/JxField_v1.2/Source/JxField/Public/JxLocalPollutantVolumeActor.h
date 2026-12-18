#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Blueprint/UserWidget.h"
#include "JxLocalFieldData.h"
#include "JxLocalPollutantVolumeActor.generated.h"

class UProceduralMeshComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UTexture2D;
class UVolumeTexture;
class UTextBlock;
class USlider;
class USizeBox;
class UScaleBox;
class UWidgetSwitcher;
class UButton;

UENUM(BlueprintType)
enum class EJxLocalSmokeStyle : uint8 { Smoke, Concentration };

USTRUCT(BlueprintType)
struct FJxLocalFieldSample
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) bool Valid = false;
    UPROPERTY(BlueprintReadOnly) FVector DataPositionMeters = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) float HeightAboveGroundMeters = 0;
    UPROPERTY(BlueprintReadOnly) float ConcentrationUgM3 = 0;
    UPROPERTY(BlueprintReadOnly) FVector VelocityMetersPerSecond = FVector::ZeroVector;
};

/** Local-metre NC visualization. Terrain conformity is a DISPLAY transform, not a new CFD solution. */
UCLASS(BlueprintType, Blueprintable)
class JXFIELD_API AJxLocalPollutantVolumeActor : public AActor
{
    GENERATED_BODY()
public:
    AJxLocalPollutantVolumeActor();
    virtual void Tick(float DeltaSeconds) override;
    virtual bool ShouldTickIfViewportsOnly() const override { return true; }
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
#if WITH_EDITOR
    virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Data", meta=(FilePathFilter="nc"))
    FString NcFilePath = TEXT("E:/FoolDemo/public/data/beijing/beijing_pm25_openfoam.nc");
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Data")
    FString GroundCachePath = TEXT("Saved/BeijingLocalVolume/terrain.jxground");
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Data", meta=(ClampMin="0"))
    float BackgroundConcentration = 28;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Ground", meta=(ClampMin="5",ClampMax="500"))
    float GroundSpacingMeters = 10;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Ground")
    TArray<FString> TerrainAssetPrefixes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display")
    EJxLocalSmokeStyle DisplayStyle = EJxLocalSmokeStyle::Smoke;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display") bool ShowSmoke = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display") bool ShowWind = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display", meta=(ClampMin="0.01",ClampMax="0.99"))
    float PeakOpacityPerKilometre = .55f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display", meta=(ClampMin="5",ClampMax="200"))
    float RayStepMeters = 25;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display", meta=(ClampMin="128",ClampMax="4096"))
    int32 MaximumRaySteps = 2048;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display") TObjectPtr<UMaterialInterface> VolumeMaterial;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Display") TObjectPtr<UMaterialInterface> WindMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Playback") float SimulationTimeSeconds = 4500;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Playback", meta=(ClampMin="0.1",ClampMax="600"))
    float PlaybackRate = 180;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Playback") bool Playing = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Playback") bool ShowRuntimePanel = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Wind", meta=(ClampMin="0",ClampMax="20000"))
    int32 WindParticleCount = 8000;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Wind", meta=(ClampMin="0.2",ClampMax="10"))
    float WindStrokeWidthMeters = 2;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Wind", meta=(ClampMin="1",ClampMax="40"))
    float WindTrailSeconds = 8;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Local Field|Probe")
    FVector ProbePositionXYAndAGLMeters = FVector(10000,0,300);
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Local Field|Status") FString Status;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Local Field|Status") FString ProbeResult;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Local Field|Status") float GroundCoveragePercent = 0;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Local Field|Status") float MaximumConcentration = 0;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Local Field|Status") float DurationSeconds = 0;

    UFUNCTION(BlueprintCallable, CallInEditor, Category="Local Field") bool LoadNc();
    UFUNCTION(BlueprintCallable, CallInEditor, Category="Local Field") bool BakeTerrain();
    UFUNCTION(BlueprintCallable, CallInEditor, Category="Local Field") void RefreshVisualization();
    UFUNCTION(BlueprintCallable, CallInEditor, Category="Local Field") void TogglePlayback();
    UFUNCTION(BlueprintCallable, Category="Local Field") void SetSimulationTime(float Seconds);
    UFUNCTION(BlueprintCallable, Category="Local Field") FJxLocalFieldSample SampleWorldPosition(FVector WorldPosition) const;
    UFUNCTION(BlueprintCallable, CallInEditor, Category="Local Field") void ProbeConcentration();
    UFUNCTION(BlueprintCallable, Category="Local Field") FString GetDiagnostics() const;

private:
    UPROPERTY(VisibleAnywhere) TObjectPtr<UProceduralMeshComponent> VolumeProxy;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UInstancedStaticMeshComponent> WindStrokes;
    UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> VolumeMID;
    UPROPERTY(Transient) TArray<TObjectPtr<UVolumeTexture>> Frames;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> GroundTexture;
    UPROPERTY(Transient) TObjectPtr<UTexture2D> GroundMaskTexture;
    UPROPERTY(Transient) TObjectPtr<UUserWidget> RuntimePanel;
    FJxLocalFieldData Field;
    TArray<float> GroundHeights, GroundMask;
    int32 GroundNx = 0, GroundNy = 0;
    float GroundMinCm = 0, GroundMaxCm = 0;
    FVector CachedOrigin = FVector::ZeroVector;
    bool AttemptedLoad = false, Ready = false;
    float LastPresentedTime = -1;
    double WindUpdateAccumulator = 0;
    struct FParticle { FVector Position; FVector Previous; float Age = 0; bool Valid = false; };
    TArray<FParticle> Particles;
    TArray<FTransform> StrokeTransforms;
    FRandomStream Random = FRandomStream(20261015);
    bool ReadGroundCache();
    bool WriteGroundCache();
    bool GroundAt(double X, double Y, float& WorldZ) const;
    FVector DisplayPosition(const FVector& DataPosition, bool& Valid) const;
    void CreateGroundTextures();
    void CreateProxy();
    void UpdateMaterial();
    void ResetWind();
    void Respawn(FParticle& Particle, int32 Index);
    void AdvanceWind(double FromTime, double ToTime);
    void UpdateWindInstances();
    FString CacheFullPath() const;
};

UCLASS()
class JXFIELD_API UJxLocalFieldPanel : public UUserWidget
{
    GENERATED_BODY()
public:
    TWeakObjectPtr<AJxLocalPollutantVolumeActor> FieldActor;
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;
private:
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Readout;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ModeReadout;
    UPROPERTY(Transient) TObjectPtr<USizeBox> PanelSizing;
    UPROPERTY(Transient) TObjectPtr<UScaleBox> PanelScale;
    float LastViewportScale = -1;
    UPROPERTY(Transient) TObjectPtr<UWidgetSwitcher> Pages;
    UPROPERTY(Transient) TObjectPtr<UButton> EnvironmentTab;
    UPROPERTY(Transient) TObjectPtr<UButton> DataTab;
    FVector2D LastPanelSize = FVector2D::ZeroVector;
    UPROPERTY(Transient) TObjectPtr<USlider> Timeline;
    bool Updating = false;
    UFUNCTION() void PlayClicked();
    UFUNCTION() void StyleClicked();
    UFUNCTION() void WindClicked();
    UFUNCTION() void SmokeClicked();
    UFUNCTION() void TimelineChanged(float Value);
    UFUNCTION() void ShowEnvironment();
    UFUNCTION() void ShowData();
};
