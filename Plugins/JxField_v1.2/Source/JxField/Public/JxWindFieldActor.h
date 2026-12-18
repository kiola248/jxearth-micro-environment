#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "JxWindFieldDefinitions.h"
#include "JxSimulationControlPanel.h"
#include "ProceduralMeshComponent.h"
#include "Engine/VolumeTexture.h"
#include "TextureResource.h"
#include "IWebSocket.h"
#include "JxWindFieldActor.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnWindFieldTimeChanged, FString, CurrentTimeStr);

class UNiagaraComponent;
class USlider;

UENUM(BlueprintType)
enum class EJxFieldApiDataMode : uint8
{
	/** Niagara 粒子风场：5 通道 U/V/W/Geo/T */
	Wind UMETA(DisplayName = "Wind"),
	/** 体渲污染物：单通道标量 */
	Pollutant UMETA(DisplayName = "Pollutant"),
};

UCLASS(Blueprintable, BlueprintType, Category = "JxField", meta = (PrioritizeCategories = "仿真体控制面板"))
class JXFIELD_API AJxWindFieldActor : public AActor
{
	GENERATED_BODY()

public:
	AJxWindFieldActor();

	// ==========================================
	// 仿真体控制面板（细节面板，对应《仿真体控制面板-3》）
	// ==========================================

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "仿真体控制面板", meta = (ShowOnlyInnerProperties))
	FJxSimulationControlPanel SimControlPanel;

	/** 按当前污染物写入国标色标阈值（GB 3095 / AQI 日均值二级） */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "仿真体控制面板", meta = (DisplayName = "自动匹配国标"))
	void ApplyNationalStandardColorScale();

	/** 把仿真体控制面板里已对接的项写回体渲 / Niagara */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "仿真体控制面板", meta = (DisplayName = "应用仿真体控制面板"))
	void ApplySimControlPanel();

	// ==========================================
	// 细节面板 (Details Panel) 暴露的 API 参数
	// ==========================================

	/** Wind 或 Pollutant（二选一） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|API Settings")
	EJxFieldApiDataMode DataMode = EJxFieldApiDataMode::Wind;

	/** VSP UE Bridge WebSocket，协议 vsp_ue_nc_v1（消费 kind=wind 风场与 kind=pollutant 污染物） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|UE Bridge")
	FString UeWsUrl = TEXT("ws://211.87.224.231:8002/api/v1/ue/ws");

	/** BeginPlay 时自动连接 UE Bridge */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|UE Bridge")
	bool bConnectUeBridgeOnBeginPlay = true;

	/** 心跳间隔（秒），发 ping / {"type":"ping"} */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|UE Bridge", meta = (ClampMin = "5.0"))
	float UeBridgePingIntervalSec = 20.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|UE Bridge")
	bool bUeBridgeConnected = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|UE Bridge")
	FString LastUeBridgeRequestId;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|UE Bridge")
	FString LastUeBridgePollutantLabel;

	/** 最近一次 WS 推送的风场 kind 标签 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|UE Bridge")
	FString LastUeBridgeWindLabel;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "JxField|UE Bridge")
	void ConnectUeBridge();

	UFUNCTION(BlueprintCallable, Category = "JxField|UE Bridge")
	void DisconnectUeBridge();

	/** 落盘后的污染物 NC：切 Pollutant 模式并体渲 */
	UFUNCTION(BlueprintCallable, Category = "JxField|UE Bridge")
	bool ApplyPollutantNc(const FString& NcPath, const FString& Label);

	/** 落盘后的风场 NC：切 Wind 模式并绑定 Niagara */
	UFUNCTION(BlueprintCallable, Category = "JxField|UE Bridge")
	bool ApplyWindNc(const FString& NcPath, const FString& Label);

	/**
	 * 本地 NC 缓存目录，相对工程根：./Saved/VspCache → <Project>/Saved/VspCache。
	 * 与 UE Bridge 落盘、风场/污染物默认路径相同。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Local NC")
	FString LocalNcCacheDir = TEXT("./Saved/VspCache");

	/** Play 时按当前 DataMode 自动加载本地 NC，不依赖网页推送 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Local NC")
	bool bLoadLocalNcOnBeginPlay = true;

	/** 按当前 DataMode 加载本地 NC（路径为空或 *.nc 时取 ./Saved/VspCache 最新文件） */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "JxField|Local NC", meta = (DisplayName = "加载本地 NC"))
	void LoadLocalNc();

	/** 切到风场模式，加载 ./Saved/VspCache 最新的 wind_*.nc */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "JxField|Local NC", meta = (DisplayName = "加载本地风场 NC"))
	void LoadLocalWindNc();

	/** 切到污染物模式，加载 ./Saved/VspCache 最新的 pollutant_*.nc */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "JxField|Local NC", meta = (DisplayName = "加载本地污染物 NC"))
	void LoadLocalPollutantNc();

	// 数据播放倍率：每个现实秒推进多少仿真秒（不是帧数）
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|API Settings")
	float TimeSpeed = 3600.0f;

	UFUNCTION(CallInEditor, BlueprintCallable, Category = "JxField|API Settings")
	void StartFetchingDataNew();

	UFUNCTION(CallInEditor, BlueprintCallable, Category = "JxField|API Settings")
	void ToggleWindFieldVisibility();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|API Settings")
	FString CurrentTime;

    /** Simulation seconds per real second. TimeSpeed no longer means frames/second. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="JxField|NC Time")
    bool bDataPlaying = true;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="JxField|NC Time")
    bool bLoopData = true;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|NC Time")
    double CurrentUnixSeconds = 0;
    UFUNCTION(BlueprintCallable, Category="JxField|NC Time")
    void SetMacroTimeUnixSeconds(double Seconds);
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    FString NcLoadStatus;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    FString LoadedVariableUnits;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    TArray<FString> AvailableNcVariables;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    float LoadedMinimum = 0;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    float LoadedMaximum = 0;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="JxField|Info")
    bool bLayerIndexCoordinates = true;
    /** Visual layout only: never a measured layer altitude or thickness. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="JxField|Layer Display", meta=(ClampMin="0.001",DisplayName="层间显示间距（km，仅排版，无物理高度）"))
    float LayerDisplaySpacingKm = 1.f;

	// 3. 事件分发器，别的蓝图或C++组件可以绑定这个事件
	UPROPERTY(BlueprintAssignable, Category = "JxField|API Settings")
	FOnWindFieldTimeChanged OnTimeChanged;

	// 提供一个供其他组件主动获取时间的方法（备用）
	UFUNCTION(BlueprintPure, Category = "JxField|API Settings")
	FString GetCurrentTime() const { return CurrentTime; }

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField")
	UProceduralMeshComponent* ProcMesh;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField")
	UNiagaraComponent* NiagaraComponent;

	/** 污染物 NC。空或 ./Saved/VspCache/*.nc 则自动取该目录最新的 pollutant_*.nc */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Local NC")
	FString NetCDFPollutantFilePath = TEXT("./Saved/VspCache/*.nc");

	/** 风场 NC。空或 ./Saved/VspCache/*.nc 则自动取该目录最新的 wind_*.nc */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Local NC")
	FString NetCDFWindFilePath = TEXT("./Saved/VspCache/*.nc");

	// 风场模式变量名（WS 落盘 wind NC 的结构不匹配时自动探测，可用这些覆盖）。
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_U = TEXT("U");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_V = TEXT("V");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_W = TEXT("W");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_Temp = TEXT("T");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_Latitude = TEXT("lat");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_Longitude = TEXT("lon");
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Wind", EditConditionHides))
	FString VarName_Time = TEXT("time");

	// 污染物模式变量名（WS 落盘 NC 的结构不匹配时 LoadPollutantNcData 会打 Error 列出可用变量）。
	UPROPERTY(EditAnywhere, Category = "JxField", meta = (EditCondition = "DataMode==EJxFieldApiDataMode::Pollutant", EditConditionHides))
	FString VarName_Pollutant = TEXT("PM25");

	/** 高度坐标变量名（Pollutant 与 Wind 模式共用；NC 中缺省时用维名或自动探测） */
	UPROPERTY(EditAnywhere, Category = "JxField")
	FString VarName_Height = TEXT("height");

	// --- 系统参数 ---
	// 由蓝图每帧更新的世界原点 (ECEF) —— 给 Niagara 粒子用，可能跟着 Cesium 原点走。
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField")
	FVector WorldCenterEcefKm{ -1581.3665238391028, 5322.26861142365, 3128.5034177369047 };

	/** 污染物体西南角 ECEF km。材质按 Actor 局部 ENU 采样，必须钉在这份数据上，不要用上面那个会被蓝图改掉的原点。 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Volume")
	FVector VolumeWorldCenterEcefKm = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField")
	float Scale{ 100000.0 };

	//UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField")
	//float TimeSpeed{ 1 };

	/** PseudoAge 衰减：越小拖尾越长（参考图长尾建议 0.008~0.015） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "0.001", ClampMax = "2.0"))
	float DecaySpeed{ 0.01f };

	/** 沿风平流倍率；越大轨迹越长。过大易冲出边界挤成一条带，建议 1500~2500 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "1.0"))
	float FlowSpeed{ 2000.0f };

	/** Niagara 粒子数（User.NumPoint），细节面板/蓝图可调；不再从 NC 网格尺寸推导 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "100", ClampMax = "200000"))
	int32 NumPoint{ 2000 };

	/** 粒子硬上限；NumPoint 写入 Niagara 前会被钳到此值（默认等于上限，一般只调 NumPoint 即可） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "100", ClampMax = "200000"))
	int32 MaxNiagaraParticles{ 200000 };

	/**
	 * 高度层间距夸张（显示用）。真实只有几 km 高，建议 40~80。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "1.0", ClampMax = "200.0"))
	float VerticalExaggeration = 60.0f;

	/**
	 * 风向差异夸张：相对域平均风向放大偏离（1=真实，1.5~2.5 轻微增强）。
	 * 超过 2.5 会在弱风区制造近 180° 翻转（星状乱转），shader 内也会硬封顶到 2.5。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "1.0", ClampMax = "2.5"))
	float DirectionExaggeration = 1.5f;

	/**
	 * 垂直风速 W 夸张：W 通常很小，放大后拖尾才有明显爬升/下沉（shader 内会再钳制）。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Streamline", meta = (ClampMin = "1.0", ClampMax = "50.0"))
	float VerticalWindExaggeration = 2.0f;

	/** 本帧水平风速峰值（自动统计），供颜色归一 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Streamline")
	float WindSpeedMaxMs = 15.0f;

	/** 域平均 U/V/W（自动统计），供风向差异夸张 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Streamline")
	FVector WindMeanUVW = FVector::ZeroVector;

	// 位置缩放，使用倒数。相对Unreal坐标系原点进行缩放的。
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField")
	float UnrealPositionScaleInv{ 1 };

	/** 用 DrawDebug 按真实 U/V 画稀疏箭头（不经过 Niagara），用来分辨是数据齐还是粒子显示坏了 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Debug")
	bool bDebugDrawWindVectors = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Debug", meta = (EditCondition = "bDebugDrawWindVectors", ClampMin = "4", ClampMax = "32"))
	int32 DebugWindGridStep = 12;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Debug", meta = (EditCondition = "bDebugDrawWindVectors", ClampMin = "1000.0"))
	float DebugWindArrowLengthCm = 80000.0f;

	/** 是否驱动污染物体渲 Tick（Pollutant 为 true） */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField")
	bool bVolumeMode = false;

	// 仅适用于体渲
	// 网格细分度 (越高越圆润)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume")
	FIntPoint GridResolution = FIntPoint(32, 32);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume")
	float DensityScale{ 5.0f };
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume")
	int NumStep{ 64 };

	/**
	 * 经度剖切 0~1。材质：U>SliceValue 则丢弃。
	 * UMG 滑条默认最左(=0)会裁光全体；本 Actor 内 0 = 关闭剖切、显示全部。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float VolumeLonSlice = 0.0f;

	/** 纬度剖切 0~1；同样 0 = 关闭剖切 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float VolumeLatSlice = 0.0f;

	/**
	 * 高度分层切片。勾选后体渲只保留 SliceValue 附近一层。
	 * 先在本 Actor 细节面板测试；接入 UMG 后再把滑条绑到 SetVolumeAltSlice*。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume")
	bool bVolumeAltSliceEnabled = false;

	/** 高度切片 0~1（0=数据最低层，1=最高层）。细节面板拖这个即可预览 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume", meta = (ClampMin = "0.0", ClampMax = "1.0", EditCondition = "bVolumeAltSliceEnabled"))
	float VolumeAltSliceNormalized = 0.5f;

	/** 切片层索引（0 起）；保留旧名称以兼容现有蓝图，不代表米 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume", meta = (EditCondition = "bVolumeAltSliceEnabled", DisplayName="切片层索引（0 起，无物理高度）",ClampMin="0",ClampMax="11"))
	float VolumeAltSliceMeters = 0.0f;

	/**
	 * 体渲整体不透明度 0~1（1=完全可见）。写入材质 TotalOpecity。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float VolumeOpacity = 1.0f;

	/**
	 * 为 true 时运行时自动把 UMG_New 滑条绑到本 Actor。
	 * 细节面板测试阶段请保持 false，避免 UI 默认值冲掉面板参数。
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Volume")
	bool bAutoBindUmgVolumeControls = false;

	/** NC 最小层索引（不是米） */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Info", meta=(DisplayName="最小层索引（无物理高度）"))
	float VolumeHeightDataMin = 0.0f;

	/** NC 最大层索引（不是米） */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Info", meta=(DisplayName="最大层索引（无物理高度）"))
	float VolumeHeightDataMax = 1.0f;

	/** UMG 经度切片滑条请绑这个（不要直接 SetMaterial SliceValue） */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume")
	void SetVolumeLonSlice(float Normalized01);

	/** UMG 纬度切片滑条请绑这个 */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume")
	void SetVolumeLatSlice(float Normalized01);

	/** UMG_New「水平分层切片」开关 */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume")
	void SetVolumeAltSliceEnabled(bool bEnabled);

	/** 切片层滑条：0~1 归一化。大于 1 时按层索引解释。 */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume")
	void SetVolumeAltSliceNormalized(float Normalized01);

	/** 旧蓝图接口：参数现在为层索引，不代表米。 */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume", meta=(DisplayName="设置切片层索引（旧接口）"))
	void SetVolumeAltSliceMeters(float HeightMeters);

	/** 体渲整体不透明度 0~1（1=完全可见）；>1 则按 0~100 再除以 100 */
	UFUNCTION(BlueprintCallable, Category = "JxField|Volume")
	void SetVolumeOpacity(float Opacity01);

	UFUNCTION(BlueprintPure, Category = "JxField|Volume")
	void GetVolumeHeightSliceRange(float& OutMinMeters, float& OutMaxMeters) const;

	/** 旧蓝图接口：滑条 0~1 → 层索引。 */
	UFUNCTION(BlueprintPure, Category = "JxField|Volume")
	float ConvertVolumeAltNormalizedToMeters(float Normalized01) const;

	/** 给 UMG「地形透明度的值_1」用：滑条 0~1 → 如 1415 */
	UFUNCTION(BlueprintPure, Category = "JxField|Volume")
	FText MakeVolumeAltSliceHeightText(float Normalized01) const;

	// X=Lat, Y=Lon, Z=Alt(km)
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Info")
	FVector DataBoundsMin;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Info")
	FVector DataBoundsMax;
	// 维度数量 (Lev, Lat, Lon, Time)；体渲尺寸见 VolumeDimensionCounts
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "JxField|Info")
	FIntVector4 DimensionCounts{ 1 };


	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "JxField|Material")
	UMaterialInterface* RaymarchingBaseMaterial;

	UPROPERTY(Transient)
	TArray<UVolumeTexture*> TimeSequenceTextures;

	UPROPERTY(Transient, BlueprintReadOnly, Category = "JxField|Material")
	UMaterialInstanceDynamic* WindMaterialInstance;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaTime) override;

	/** Pollutant 模式 NC 加载（WS 落盘后调用）：读取单通道标量体，填 TimeSequenceTextures。返回帧数。 */
	int LoadPollutantNcData();

	/** Wind 模式 NC 加载（WS 落盘后调用）：读取 U/V/W/Temp + 坐标，上传 GPU 并绑定 Niagara。成功返回 1，失败返回 0。 */
	int LoadWindNcData();

	TArray<FString> TimeQueries;
	int32 LastBroadcastFrameIndex = -1;

	void BindWindFieldToNiagara();
	void ApplyDataModeSettings();
	void ApplySimControlPanelProperty(FName ChangedProperty);
	void ApplyAtmosphereSliceFromPanel();
	void PushAtmosphereRenderToMaterial();
	void ApplyWindParticlePanelToNiagara(bool bReinitialize);
	void EnsureVolumeMaterialInstance();
	void PushHeightBoundsToNiagara(bool bReinitialize);
	void PushVolumeMaterialParams();
	void ApplyVolumeSliceAndMaskToMaterial();
	void TryBindUmgVolumeSliceControls();
	bool WantsWindDisplay() const;
	bool WantsPollutantDisplay() const;

	UFUNCTION()
	void HandleUmgAltSliceSlider(float Value);

	UFUNCTION()
	void HandleUmgVolumeOpacitySlider(float Value);

	void HandleUeBridgeTextMessage(const FString& Message);
	void HandleUeBridgeBinaryChunk(const TArray<uint8>& Chunk);
	void ResetUeBridgePendingNc();
	void FinalizeUeBridgeNcFile();
	void SendUeBridgePing();

#if WITH_EDITOR

	virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
    TArray<double> MacroTimeSeconds;
    int32 CurrentFrameA=0, CurrentFrameB=0;
    float CurrentFrameAlpha=0;
    void UpdateMacroTime(double DeltaSeconds);
	FWindFieldResources* GpuResources = nullptr;

	bool bIsShuttingDown = false;

	struct FWindDebugArrow
	{
		FVector Start = FVector::ZeroVector;
		FVector End = FVector::ZeroVector;
	};
	TArray<FWindDebugArrow> DebugWindArrows;

	void RebuildDebugWindArrows(
		const float* LatAxis, int32 LatCount,
		const float* LonAxis, int32 LonCount,
		const float* U, const float* V, const float* GeoM, int32 SpatialCount,
		int32 NumLevel, int32 NumLat, int32 NumLon);

	FVector WindBoundsMin = FVector::ZeroVector;
	FVector WindBoundsMax = FVector::ZeroVector;
	FIntVector4 WindDimensionCounts{ 1 };
	bool bHasWindGpuData = false;

	FVector VolumeBoundsMin = FVector::ZeroVector;
	FVector VolumeBoundsMax = FVector::ZeroVector;
	FIntVector4 VolumeDimensionCounts{ 1 };
	bool bHasVolumeData = false;
	bool bUmgSliceControlsBound = false;
	float UmgSliceBindRetrySec = 0.0f;
	TWeakObjectPtr<USlider> BoundUmgAltSliceSlider;
	TWeakObjectPtr<USlider> BoundUmgVolumeOpacitySlider;

	float AccumulateTime = 0.0f;

	// UE Bridge (vsp_ue_nc_v1)
	TSharedPtr<IWebSocket> UeBridgeSocket;
	float UeBridgePingAccum = 0.0f;
	bool bUeBridgePendingNc = false;
	bool bUeBridgeSkipNextBinary = false;
	int32 UeBridgePendingBytes = 0;
	FString UeBridgePendingKind;
	FString UeBridgePendingLabel;
	FString UeBridgePendingLayerId;
	FString UeBridgePendingFilename;
	FString UeBridgePendingProduct;
	FString UeBridgePendingRequestId;
	TArray<uint8> UeBridgePendingBuffer;


	UFUNCTION(BlueprintCallable, Category = "JxField")
	void GenerateProxyMesh();
	FVector GetPinnedVolumeWorldCenterEcefKm() const;
	FString GetLocalNcCacheDir() const;
	FString ResolveExistingNcFile(const FString& InPath, const TCHAR* KindPrefix) const;
};
