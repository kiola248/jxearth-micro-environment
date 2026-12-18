#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "JxMicroEnvironmentActor.generated.h"
class AJxLocalPollutantVolumeActor;

UENUM(BlueprintType)
enum class EJxEnvironmentPreset : uint8 { Day UMETA(DisplayName="白天"), Night UMETA(DisplayName="夜晚"), Rain UMETA(DisplayName="雨天"), Snow UMETA(DisplayName="雪天") };
UENUM(BlueprintType)
enum class EJxEnvironmentPrecipitation : uint8 { Rain UMETA(DisplayName="雨"), Snow UMETA(DisplayName="雪") };

UENUM(BlueprintType)
enum class EJxEnvironmentCloudType : uint8 { Cumulus UMETA(DisplayName="积云"), Stratus UMETA(DisplayName="层云"), Stratocumulus UMETA(DisplayName="层积云") };

/** Environment presentation only. The NC source is read exclusively for its clock. */
UCLASS(BlueprintType, Blueprintable, meta=(DisplayName="Beijing01 微观环境控制"))
class JXFIELD_API AJxMicroEnvironmentActor : public AActor
{
    GENERATED_BODY()
public:
    AJxMicroEnvironmentActor();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual bool ShouldTickIfViewportsOnly() const override { return true; }
#if WITH_EDITOR
    virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|1 天气",meta=(DisplayName="天气预设"))
    EJxEnvironmentPreset Preset=EJxEnvironmentPreset::Day;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|2 云层",meta=(DisplayName="云型（形态预设）")) EJxEnvironmentCloudType CloudType=EJxEnvironmentCloudType::Cumulus;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|2 云层",meta=(DisplayName="体积云总开关")) bool VolumetricClouds=true;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|2 云层",meta=(DisplayName="云量（0～1）",ClampMin="0",ClampMax="1")) float CloudCoverage=.35f;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|2 云层",meta=(DisplayName="云底高度（m，UDS 地面基准）",ClampMin="100",ClampMax="20000")) float CloudBaseMeters=1500;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|3 降水",meta=(DisplayName="降水总开关")) bool Precipitation=false;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|3 降水",meta=(DisplayName="降水强度（0～1）",ClampMin="0",ClampMax="1")) float PrecipitationIntensity=.7f;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|3 降水",meta=(DisplayName="降水类型")) EJxEnvironmentPrecipitation PrecipitationType=EJxEnvironmentPrecipitation::Rain;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="环境光照倍率",ClampMin="0",ClampMax="10")) float AmbientLightScale=1;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="近地雾密度（UE 高度雾系数）",ClampMin="0",ClampMax="1")) float GroundFogDensity=.015f;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="雾高度衰减",ClampMin="0.001",ClampMax="2")) float FogHeightFalloff=.2f;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="Rayleigh 散射倍率",ClampMin="0",ClampMax="10")) float RayleighScale=1;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="Mie 散射倍率",ClampMin="0",ClampMax="10")) float MieScale=1;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|4 光照与大气",meta=(DisplayName="Mie 各向异性",ClampMin="0",ClampMax="0.99")) float MieAnisotropy=.8f;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="环境时间与数据时间同步")) bool SyncToDataTime=false;
    UPROPERTY(EditInstanceOnly,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="微观 NC 数据时钟（只读）")) TObjectPtr<AJxLocalPollutantVolumeActor> DataClock;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="数据起点已有绝对 UTC 日期")) bool HasAbsoluteDataStart=false;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="已知数据起点 UTC",EditCondition="HasAbsoluteDataStart")) FDateTime AbsoluteDataStartUtc=FDateTime(2025,12,12,14);
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="参考日期与起始当地时间（非 NC 原始日期）",EditCondition="!HasAbsoluteDataStart")) FDateTime ReferenceLocalStart=FDateTime(2025,6,21,8);
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|5 时间同步",meta=(DisplayName="不同步时的当地日期时间",EditCondition="!SyncToDataTime")) FDateTime ManualLocalDateTime=FDateTime(2025,6,21,12);
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|6 场景位置",meta=(DisplayName="纬度（北纬为正）",ClampMin="-89",ClampMax="89")) double Latitude=39.9042;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|6 场景位置",meta=(DisplayName="经度（东经为正）",ClampMin="-180",ClampMax="180")) double Longitude=116.4074;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|6 场景位置",meta=(DisplayName="UTC 时区偏移（小时）",ClampMin="-12",ClampMax="14")) double UtcOffsetHours=8;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|6 场景位置",meta=(DisplayName="正北相对 UE +X 的顺时针角度（度）")) float NorthYawDegrees=0;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,Category="微观环境|6 场景位置",meta=(DisplayName="场景经纬度为参考定位")) bool LocationIsReference=true;
    UPROPERTY(EditInstanceOnly,BlueprintReadWrite,Category="微观环境|绑定") TObjectPtr<AActor> SkyActor;
    UPROPERTY(EditInstanceOnly,BlueprintReadWrite,Category="微观环境|绑定") TObjectPtr<AActor> WeatherActor;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="微观环境|状态") FString Status;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="微观环境|状态") FDateTime EffectiveLocalDateTime;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="微观环境|状态") float SolarElevationDegrees=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="微观环境|状态") float SolarAzimuthDegrees=0;

    UFUNCTION(BlueprintCallable,Category="微观环境") void SetPreset(EJxEnvironmentPreset NewPreset);
    UFUNCTION(BlueprintCallable,CallInEditor,Category="微观环境",meta=(DisplayName="应用环境参数")) bool ApplyEnvironment();
    UFUNCTION(BlueprintCallable,CallInEditor,Category="微观环境") void DayPreset();
    UFUNCTION(BlueprintCallable,CallInEditor,Category="微观环境") void NightPreset();
    UFUNCTION(BlueprintCallable,CallInEditor,Category="微观环境") void RainPreset();
    UFUNCTION(BlueprintCallable,CallInEditor,Category="微观环境") void SnowPreset();
    UFUNCTION(BlueprintCallable,Category="微观环境") FString GetEnvironmentDiagnostics() const;
    UFUNCTION(BlueprintCallable,Category="微观环境|调试") static FString DescribeWeatherObject(UObject* Object);
private:
    bool ResolveBindings();
    bool ResolveDateTime();
    bool ApplySkyAndWeather();
    void ApplyComponents();
    double UpdateAccumulator=0;
    int32 LastPreset=-1;
    int32 LastCloudMode=-1;
    FString LastWeatherSignature;
    FString LastCloudShapeSignature;
};
