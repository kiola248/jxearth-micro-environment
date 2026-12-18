#include "JxWindFieldActor.h"
#include "JxMacroNcReader.h"
#include <limits>
#include "NiagaraComponent.h"
#include "RHICommandList.h"
#include "RenderingThread.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Containers/ResourceArray.h"

#include "NiagaraDataInterface_WindField.h"
#include "Misc/Paths.h"
#include <netcdf>
#include <vector>
#include <algorithm>
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h" // 确保包含这个
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "JxField.h"
#include "JxFieldUtils.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystemInstance.h"
#include "DrawDebugHelpers.h"
#include "Engine/Texture2D.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/PanelWidget.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "Components/Widget.h"
#include "WebSocketsModule.h"
#include "IWebSocket.h"
#include "Misc/FileHelper.h"
#include "Async/Async.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/FileManager.h"
#include "Templates/Function.h"

using namespace netCDF;

/**
 * 把任意 label 转成仅含 ASCII 安全字符的文件名片段。
 * netcdf 的 C 库（nc_open）用 CRT fopen，无法打开 UTF-8 中文/非 ASCII 路径，
 * 所以落盘文件名必须只用 ASCII。非 ASCII 字符替换为 '_'，连续替换压缩为一个。
 */
static FString MakeAsciiSafeFileName(const FString& InLabel)
{
	FString Out;
	Out.Reserve(InLabel.Len());
	bool bPrevUnderscore = false;
	for (TCHAR Ch : InLabel)
	{
		const bool bAscii = Ch >= TEXT('a') && Ch <= TEXT('z')
			|| Ch >= TEXT('A') && Ch <= TEXT('Z')
			|| Ch >= TEXT('0') && Ch <= TEXT('9')
			|| Ch == TEXT('_') || Ch == TEXT('-') || Ch == TEXT('.');
		if (bAscii)
		{
			Out.AppendChar(Ch);
			bPrevUnderscore = false;
		}
		else if (!bPrevUnderscore)
		{
			Out.AppendChar(TEXT('_'));
			bPrevUnderscore = true;
		}
	}
	if (Out.IsEmpty())
	{
		Out = TEXT("field");
	}
	return Out;
}

AJxWindFieldActor::AJxWindFieldActor()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("RootComponent"));

	NiagaraComponent = CreateDefaultSubobject<UNiagaraComponent>(TEXT("NiagaraComponent"));
	NiagaraComponent->SetupAttachment(RootComponent);

	ProcMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ProcMesh"));
	ProcMesh->bUseAsyncCooking = true;
	ProcMesh->SetCastShadow(false);
	ProcMesh->SetupAttachment(RootComponent);
}

void AJxWindFieldActor::BeginPlay()
{
	GpuResources = new FWindFieldResources();
	ApplyDataModeSettings();

	if (bLoadLocalNcOnBeginPlay)
	{
		LoadLocalNc();
	}

	if (bConnectUeBridgeOnBeginPlay)
	{
		ConnectUeBridge();
	}

	Super::BeginPlay();
	if (bAutoBindUmgVolumeControls)
	{
		TryBindUmgVolumeSliceControls();
	}
}

bool AJxWindFieldActor::WantsWindDisplay() const
{
	return DataMode == EJxFieldApiDataMode::Wind;
}

bool AJxWindFieldActor::WantsPollutantDisplay() const
{
	return DataMode == EJxFieldApiDataMode::Pollutant;
}

void AJxWindFieldActor::ApplyDataModeSettings()
{
	bVolumeMode = WantsPollutantDisplay();

	if (NiagaraComponent)
	{
		NiagaraComponent->SetVisibility(WantsWindDisplay());
	}
	if (WantsPollutantDisplay())
	{
		EnsureVolumeMaterialInstance();
		if (ProcMesh)
		{
			ProcMesh->SetVisibility(true);
		}
	}
	else if (ProcMesh)
	{
		ProcMesh->ClearAllMeshSections();
		ProcMesh->SetVisibility(false);
		TimeSequenceTextures.Empty();
		bHasVolumeData = false;
	}

	if (!WantsWindDisplay())
	{
		// 纯污染物模式：丢弃风场占用，避免后续体渲 KeepWindCenter=1 用错原点
		bHasWindGpuData = false;
		if (NiagaraComponent)
		{
			NiagaraComponent->SetVisibility(false);
		}
	}
}

static FString JxStripNcGlob(FString Path)
{
	Path.TrimStartAndEndInline();
	Path.ReplaceInline(TEXT("\\"), TEXT("/"));
	while (Path.RemoveFromEnd(TEXT("/*.nc")) || Path.RemoveFromEnd(TEXT("*.nc"))
		|| Path.RemoveFromEnd(TEXT("/*")) || Path.RemoveFromEnd(TEXT("*")))
	{
	}
	Path.RemoveFromEnd(TEXT("/"));
	return Path;
}

/** ./Saved/VspCache 以及历史别名 ./VspCache、VspCache、Saved/VspCache 都指向工程 Saved/VspCache。 */
static bool JxIsSavedVspCacheAlias(FString Dir)
{
	Dir = JxStripNcGlob(MoveTemp(Dir));
	Dir.RemoveFromStart(TEXT("./"));
	return Dir.IsEmpty()
		|| Dir.Equals(TEXT("VspCache"), ESearchCase::IgnoreCase)
		|| Dir.Equals(TEXT("Saved/VspCache"), ESearchCase::IgnoreCase);
}

static FString JxProjectSavedVspCacheDir()
{
	return FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("Saved"), TEXT("VspCache")));
}

/** 相对路径一律相对工程根（./Saved/VspCache → <Project>/Saved/VspCache）。 */
static FString JxResolveUnderProject(FString Path)
{
	Path = JxStripNcGlob(MoveTemp(Path));
	if (Path.IsEmpty() || JxIsSavedVspCacheAlias(Path))
	{
		return JxProjectSavedVspCacheDir();
	}
	if (FPaths::IsRelative(Path))
	{
		Path.RemoveFromStart(TEXT("./"));
		return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Path));
	}
	return FPaths::ConvertRelativePathToFull(Path);
}

FString AJxWindFieldActor::GetLocalNcCacheDir() const
{
	return JxResolveUnderProject(LocalNcCacheDir);
}

static bool JxNcNameMatchesKind(const FString& FileName, const TCHAR* KindPrefix)
{
	if (!KindPrefix || !*KindPrefix)
	{
		return true;
	}

	const FString Prefix(KindPrefix);
	if (FileName.StartsWith(Prefix, ESearchCase::IgnoreCase))
	{
		return true;
	}

	// 反向排除：风场不要误吃 pollutant_*.nc，污染物不要误吃 wind_*.nc
	if (FCString::Stricmp(KindPrefix, TEXT("wind")) == 0)
	{
		return !FileName.StartsWith(TEXT("pollutant"), ESearchCase::IgnoreCase);
	}
	if (FCString::Stricmp(KindPrefix, TEXT("pollutant")) == 0)
	{
		return !FileName.StartsWith(TEXT("wind"), ESearchCase::IgnoreCase);
	}
	return true;
}

static FString JxFindLatestNcInDir(const FString& Dir, const TCHAR* KindPrefix, bool bRequirePrefix)
{
	TArray<FString> Names;
	IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*.nc")), true, false);

	FString Best;
	FDateTime BestTime = FDateTime::MinValue();
	for (const FString& Name : Names)
	{
		if (bRequirePrefix)
		{
			if (!Name.StartsWith(FString(KindPrefix), ESearchCase::IgnoreCase))
			{
				continue;
			}
		}
		else if (!JxNcNameMatchesKind(Name, KindPrefix))
		{
			continue;
		}

		const FString Full = FPaths::Combine(Dir, Name);
		const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Full);
		if (Stamp >= BestTime)
		{
			BestTime = Stamp;
			Best = Full;
		}
	}
	return Best;
}

FString AJxWindFieldActor::ResolveExistingNcFile(const FString& InPath, const TCHAR* KindPrefix) const
{
	FString Path = InPath;
	Path.TrimStartAndEndInline();
	Path.ReplaceInline(TEXT("\\"), TEXT("/"));

	const FString CacheDir = GetLocalNcCacheDir();
	const bool bGlobOrEmpty = Path.IsEmpty()
		|| Path.EndsWith(TEXT("*.nc"))
		|| Path.EndsWith(TEXT("*"))
		|| Path.EndsWith(TEXT("/"));

	auto FindInCache = [&]() -> FString
		{
			FString Found = JxFindLatestNcInDir(CacheDir, KindPrefix, true);
			if (Found.IsEmpty())
			{
				Found = JxFindLatestNcInDir(CacheDir, KindPrefix, false);
			}
			return Found;
		};

	if (bGlobOrEmpty)
	{
		FString Dir = JxStripNcGlob(Path);
		if (Dir.IsEmpty() || JxIsSavedVspCacheAlias(Dir))
		{
			return FindInCache();
		}

		const FString ResolvedDir = JxResolveUnderProject(Dir);
		FString Found = JxFindLatestNcInDir(ResolvedDir, KindPrefix, true);
		if (Found.IsEmpty())
		{
			Found = JxFindLatestNcInDir(ResolvedDir, KindPrefix, false);
		}
		return Found;
	}

	TArray<FString> Candidates;
	if (FPaths::IsRelative(Path))
	{
		FString Rel = Path;
		Rel.RemoveFromStart(TEXT("./"));
		Candidates.Add(FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Rel)));
		Candidates.Add(FPaths::ConvertRelativePathToFull(FPaths::Combine(CacheDir, FPaths::GetCleanFilename(Rel))));
	}
	Candidates.Add(FPaths::ConvertRelativePathToFull(Path));
	Candidates.Add(Path);

	for (const FString& Candidate : Candidates)
	{
		if (!Candidate.IsEmpty() && FPaths::FileExists(Candidate))
		{
			return FPaths::ConvertRelativePathToFull(Candidate);
		}
	}

	return FindInCache();
}

void AJxWindFieldActor::LoadLocalNc()
{
	if (bIsShuttingDown)
	{
		return;
	}

	if (!GpuResources)
	{
		GpuResources = new FWindFieldResources();
	}

	const bool bWind = WantsWindDisplay();
	const TCHAR* KindPrefix = bWind ? TEXT("wind") : TEXT("pollutant");
	const FString InPath = bWind ? NetCDFWindFilePath : NetCDFPollutantFilePath;
	const FString Resolved = ResolveExistingNcFile(InPath, KindPrefix);
	const FString CacheDir = GetLocalNcCacheDir();

	if (Resolved.IsEmpty() || !FPaths::FileExists(Resolved))
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *FPaths::Combine(CacheDir, TEXT("*.nc")), true, false);
		FString Listed;
		for (int32 i = 0; i < Names.Num(); ++i)
		{
			if (i > 0)
			{
				Listed += TEXT(", ");
			}
			Listed += Names[i];
		}
		UE_LOG(LogJxField, Warning,
			TEXT("LoadLocalNc: no %s .nc found. cache=%s requested=%s files=[%s]"),
			KindPrefix, *CacheDir, *InPath, *Listed);
		return;
	}

	if (bWind)
	{
		ApplyWindNc(Resolved, LastUeBridgeWindLabel);
	}
	else
	{
		ApplyPollutantNc(Resolved, FString());
	}
}

void AJxWindFieldActor::LoadLocalWindNc()
{
	DataMode = EJxFieldApiDataMode::Wind;
	ApplyDataModeSettings();
	LoadLocalNc();
}

void AJxWindFieldActor::LoadLocalPollutantNc()
{
	DataMode = EJxFieldApiDataMode::Pollutant;
	ApplyDataModeSettings();
	LoadLocalNc();
}

void AJxWindFieldActor::EnsureVolumeMaterialInstance()
{
	if (!RaymarchingBaseMaterial)
	{
		UE_LOG(LogJxField, Error, TEXT("RaymarchingBaseMaterial is missing! Assign it for Pollutant volume mode."));
		return;
	}
	if (!WindMaterialInstance)
	{
		WindMaterialInstance = UMaterialInstanceDynamic::Create(RaymarchingBaseMaterial, this);
	}
	if (ProcMesh && WindMaterialInstance)
	{
		ProcMesh->SetMaterial(0, WindMaterialInstance);
	}
}

void AJxWindFieldActor::PushHeightBoundsToNiagara(bool bReinitialize)
{
	if (!NiagaraComponent || !bHasWindGpuData)
	{
		return;
	}

	UNiagaraDataInterface* InternalDI = UNiagaraFunctionLibrary::GetDataInterface(
		UNiagaraDataInterface::StaticClass(), NiagaraComponent, "User.WindFieldDI");

	if (UNiagaraDataInterface_WindField* WindDI = Cast<UNiagaraDataInterface_WindField>(InternalDI))
	{
		WindDI->WorldCenterEcefKm = WorldCenterEcefKm;
		WindDI->UnrealPositionScaleInv = UnrealPositionScaleInv;
		WindDI->DimensionCounts = WindDimensionCounts;
		WindDI->BoundsMin = FVector3f(WindBoundsMin);
		WindDI->BoundsMax = FVector3f(WindBoundsMax);
		WindDI->VerticalExaggeration = bLayerIndexCoordinates ? 1.f : FMath::Max(1.0f, VerticalExaggeration);
		WindDI->WindSpeedMaxMs = FMath::Max(1.0f, WindSpeedMaxMs);
		WindDI->DirectionExaggeration = FMath::Clamp(DirectionExaggeration, 1.0f, 2.5f);
		WindDI->VerticalWindExaggeration = FMath::Max(1.0f, VerticalWindExaggeration);
		WindDI->WindMeanUVW = FVector3f(WindMeanUVW);
		WindDI->FrameA=CurrentFrameA;WindDI->FrameB=CurrentFrameB;WindDI->FrameAlpha=CurrentFrameAlpha;
		WindDI->LayerIndexMode=bLayerIndexCoordinates?1:0;

		const int32 ClampedPoints = FMath::Clamp(NumPoint, 1, FMath::Max(1, MaxNiagaraParticles));
		NiagaraComponent->SetVariableInt(FName("NumPoint"), ClampedPoints);
		NiagaraComponent->SetVariableFloat(FName("DecaySpeed"), DecaySpeed);
		NiagaraComponent->SetVariableFloat(FName("FlowSpeed"), FlowSpeed);
		NiagaraComponent->SetVariableFloat(FName("WindSpeedMax"), WindSpeedMaxMs);

		if (bReinitialize)
		{
			NiagaraComponent->ReinitializeSystem();
		}
	}
}

void AJxWindFieldActor::BindWindFieldToNiagara()
{
	if (!NiagaraComponent || !GpuResources || NumPoint <= 0)
	{
		return;
	}

	NiagaraComponent->SetVisibility(true);

	UNiagaraDataInterface* InternalDI = UNiagaraFunctionLibrary::GetDataInterface(
		UNiagaraDataInterface::StaticClass(), NiagaraComponent, "User.WindFieldDI");

	if (UNiagaraDataInterface_WindField* WindDI = Cast<UNiagaraDataInterface_WindField>(InternalDI))
	{
		// Update DI + user vars BEFORE reinit so InitWindField samples the new buffers/bounds.
		WindDI->GpuResources = GpuResources;
		WindDI->WorldCenterEcefKm = WorldCenterEcefKm;
		WindDI->UnrealPositionScaleInv = UnrealPositionScaleInv;
		WindDI->DimensionCounts = WindDimensionCounts;
		WindDI->BoundsMin = FVector3f(WindBoundsMin);
		WindDI->BoundsMax = FVector3f(WindBoundsMax);
		WindDI->VerticalExaggeration = bLayerIndexCoordinates ? 1.f : FMath::Max(1.0f, VerticalExaggeration);
		WindDI->WindSpeedMaxMs = FMath::Max(1.0f, WindSpeedMaxMs);
		// 旧关卡常残留 DirectionExaggeration=5 / VerticalWindExaggeration=8，会导致弱风区星状乱转。
		if (DirectionExaggeration > 2.5f)
		{
			UE_LOG(LogJxField, Warning, TEXT("DirectionExaggeration=%.1f too high (causes chaotic arrows); clamping to 1.5"), DirectionExaggeration);
			DirectionExaggeration = 1.5f;
		}
		if (VerticalWindExaggeration > 4.0f)
		{
			UE_LOG(LogJxField, Warning, TEXT("VerticalWindExaggeration=%.1f too high; clamping to 2.0"), VerticalWindExaggeration);
			VerticalWindExaggeration = 2.0f;
		}
		WindDI->DirectionExaggeration = FMath::Clamp(DirectionExaggeration, 1.0f, 2.5f);
		WindDI->VerticalWindExaggeration = FMath::Max(1.0f, VerticalWindExaggeration);
		WindDI->WindMeanUVW = FVector3f(WindMeanUVW);
		WindDI->FrameA=CurrentFrameA;WindDI->FrameB=CurrentFrameB;WindDI->FrameAlpha=CurrentFrameAlpha;
		WindDI->LayerIndexMode=bLayerIndexCoordinates?1:0;

		// 旧关卡/蓝图常残留短尾参数；自动迁到长拖尾友好值。
		if (FMath::IsNearlyEqual(FlowSpeed, 10000.0f, 1.0f))
		{
			FlowSpeed = 3000.0f;
		}
		if (FMath::IsNearlyEqual(DecaySpeed, 0.1f, 0.001f))
		{
			DecaySpeed = 0.01f;
		}

		const int32 ClampedPoints = FMath::Clamp(NumPoint, 1, FMath::Max(1, MaxNiagaraParticles));
		NiagaraComponent->SetVariableInt(FName("NumPoint"), ClampedPoints);
		NiagaraComponent->SetVariableFloat(FName("Scale"), Scale);
		NiagaraComponent->SetVariableFloat(FName("TimeSpeed"), TimeSpeed);
		NiagaraComponent->SetVariableFloat(FName("DecaySpeed"), DecaySpeed);
		NiagaraComponent->SetVariableFloat(FName("FlowSpeed"), FlowSpeed);
		NiagaraComponent->SetVariableFloat(FName("WindSpeedMax"), WindSpeedMaxMs);

		NiagaraComponent->ReinitializeSystem();

		UE_LOG(LogJxField, Log, TEXT("BindWindFieldToNiagara OK: NumPoint=%d (req=%d Max=%d) ZKm[%.3f,%.3f] Flow=%.1f Decay=%.3f DirEx=%.1f WEx=%.1f MeanUVW=(%.2f,%.2f,%.2f) DI=%p"),
			ClampedPoints, NumPoint, MaxNiagaraParticles, WindBoundsMin.Z, WindBoundsMax.Z, FlowSpeed, DecaySpeed,
			DirectionExaggeration, VerticalWindExaggeration,
			WindMeanUVW.X, WindMeanUVW.Y, WindMeanUVW.Z, WindDI);
	}
	else
	{
		UE_LOG(LogJxField, Error, TEXT("Failed to find 'User.WindFieldDI'. Check Variable Name in Niagara Editor!"));
	}
}

void AJxWindFieldActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	bIsShuttingDown = true;
	DisconnectUeBridge();
	if (GpuResources)
	{
		GpuResources->Release();
		delete GpuResources;
		GpuResources = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

void AJxWindFieldActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UpdateMacroTime(DeltaTime);

	if (bAutoBindUmgVolumeControls && (!bUmgSliceControlsBound || !BoundUmgAltSliceSlider.IsValid()))
	{
		UmgSliceBindRetrySec += DeltaTime;
		if (UmgSliceBindRetrySec >= 0.5f)
		{
			UmgSliceBindRetrySec = 0.0f;
			TryBindUmgVolumeSliceControls();
		}
	}

	if (bUeBridgeConnected && UeBridgeSocket.IsValid() && UeBridgePingIntervalSec > 0.0f)
	{
		UeBridgePingAccum += DeltaTime;
		if (UeBridgePingAccum >= UeBridgePingIntervalSec)
		{
			UeBridgePingAccum = 0.0f;
			SendUeBridgePing();
		}
	}

	if (bDebugDrawWindVectors && WantsWindDisplay() && DebugWindArrows.Num() > 0)
	{
		if (UWorld* World = GetWorld())
		{
			for (const FWindDebugArrow& Arrow : DebugWindArrows)
			{
				DrawDebugDirectionalArrow(
					World,
					Arrow.Start,
					Arrow.End,
					DebugWindArrowLengthCm * 0.15f,
					FColor::Yellow,
					false,
					-1.0f,
					0,
					80.0f);
			}
		}
	}

	if (WantsWindDisplay() && bHasWindGpuData && NiagaraComponent)
	{
		UNiagaraDataInterface* InternalDI = UNiagaraFunctionLibrary::GetDataInterface(
			UNiagaraDataInterface::StaticClass(), NiagaraComponent, "User.WindFieldDI");

		if (UNiagaraDataInterface_WindField* WindDI = Cast<UNiagaraDataInterface_WindField>(InternalDI))
		{
			WindDI->WorldCenterEcefKm = WorldCenterEcefKm;
			WindDI->UnrealPositionScaleInv = UnrealPositionScaleInv;
			WindDI->DimensionCounts = WindDimensionCounts;
			WindDI->BoundsMin = FVector3f(WindBoundsMin);
			WindDI->BoundsMax = FVector3f(WindBoundsMax);
			WindDI->VerticalExaggeration = bLayerIndexCoordinates ? 1.f : FMath::Max(1.0f, VerticalExaggeration);
			WindDI->WindSpeedMaxMs = FMath::Max(1.0f, WindSpeedMaxMs);
			WindDI->DirectionExaggeration = FMath::Clamp(DirectionExaggeration, 1.0f, 2.5f);
			WindDI->VerticalWindExaggeration = FMath::Max(1.0f, VerticalWindExaggeration);
			WindDI->WindMeanUVW = FVector3f(WindMeanUVW);
		WindDI->FrameA=CurrentFrameA;WindDI->FrameB=CurrentFrameB;WindDI->FrameAlpha=CurrentFrameAlpha;
		WindDI->LayerIndexMode=bLayerIndexCoordinates?1:0;

			NiagaraComponent->SetVariableFloat(FName(*FString("Scale")), Scale);
			NiagaraComponent->SetVariableFloat(FName("TimeSpeed"), TimeSpeed);
			NiagaraComponent->SetVariableFloat(FName("DecaySpeed"), DecaySpeed);
			NiagaraComponent->SetVariableFloat(FName("FlowSpeed"), FlowSpeed);
			NiagaraComponent->SetVariableFloat(FName("WindSpeedMax"), WindSpeedMaxMs);
		}
	}

	if (WantsPollutantDisplay() && WindMaterialInstance && TimeSequenceTextures.Num() > 0)
	{
		const FVector VolumeOrigin = GetPinnedVolumeWorldCenterEcefKm();
		WindMaterialInstance->SetVectorParameterValue(FName("WorldCenterEcef"), VolumeOrigin);
		WindMaterialInstance->SetVectorParameterValue(FName("WorldCenterEcefKm"), VolumeOrigin);
		WindMaterialInstance->SetVectorParameterValue(FName("BoundsMin"), VolumeBoundsMin);
		WindMaterialInstance->SetVectorParameterValue(FName("BoundsMax"), VolumeBoundsMax);
		WindMaterialInstance->SetScalarParameterValue(FName("UnrealPositionScaleInv"), UnrealPositionScaleInv);
		ApplyVolumeSliceAndMaskToMaterial();

	}
}

namespace JxSimPanel
{
	static FString PollutantToNcVar(EJxAtmospherePollutant Pollutant)
	{
		switch (Pollutant)
		{
		case EJxAtmospherePollutant::NO: return TEXT("NO");
		case EJxAtmospherePollutant::PM10: return TEXT("PM10");
		case EJxAtmospherePollutant::SO2:  return TEXT("SO2");
		case EJxAtmospherePollutant::NO2:  return TEXT("NO2");
		case EJxAtmospherePollutant::CO:   return TEXT("CO");
		case EJxAtmospherePollutant::O3:   return TEXT("O3");
		case EJxAtmospherePollutant::PM25:
		default: return TEXT("PM25");
		}
	}

	static EJxAtmospherePollutant NcVarToPollutant(const FString& VarName)
	{
		const FString Lower = VarName.ToLower();
        if (Lower == TEXT("no")) return EJxAtmospherePollutant::NO;
		if (Lower.Contains(TEXT("pm10"))) return EJxAtmospherePollutant::PM10;
		if (Lower.Contains(TEXT("so2")))  return EJxAtmospherePollutant::SO2;
		if (Lower.Contains(TEXT("no2")))  return EJxAtmospherePollutant::NO2;
		if (Lower.Contains(TEXT("o3")) || Lower.Contains(TEXT("ozone"))) return EJxAtmospherePollutant::O3;
		if (Lower == TEXT("co") || Lower.Contains(TEXT("co_")) || Lower.Contains(TEXT("carbon_monoxide")))
		{
			return EJxAtmospherePollutant::CO;
		}
		return EJxAtmospherePollutant::PM25;
	}

	/** GB 3095-2012 / HJ 633 日均值二级（AQI=100）上限 */
	static float NationalStandardMax(EJxAtmospherePollutant Pollutant)
	{
		switch (Pollutant)
		{
		case EJxAtmospherePollutant::PM10: return 150.0f;
		case EJxAtmospherePollutant::SO2:  return 150.0f;
		case EJxAtmospherePollutant::NO2:  return 80.0f;
		case EJxAtmospherePollutant::CO:   return 4.0f;
		case EJxAtmospherePollutant::O3:   return 160.0f;
		case EJxAtmospherePollutant::PM25:
		default: return 75.0f;
		}
	}

	static int32 QualityToNumStep(EJxRenderQuality Quality)
	{
		switch (Quality)
		{
		case EJxRenderQuality::High: return 128;
		case EJxRenderQuality::Low:  return 32;
		case EJxRenderQuality::Medium:
		default: return 64;
		}
	}
}

void AJxWindFieldActor::PushAtmosphereRenderToMaterial()
{
	EnsureVolumeMaterialInstance();
	if (!WindMaterialInstance)
	{
		return;
	}

	const FJxSimAtmosphereRender& Render = SimControlPanel.Atmosphere.Render;
	const FJxSimAtmosphereImmersion& Immersion = SimControlPanel.Atmosphere.Immersion;
	const FJxSimColorThreshold& Color = Render.ColorThreshold;

	WindMaterialInstance->SetScalarParameterValue(FName("ColorMin"), Color.ColorMin);
	WindMaterialInstance->SetScalarParameterValue(FName("ColorMax"), FMath::Max(Color.ColorMax, Color.ColorMin + 1.0e-3f));
	WindMaterialInstance->SetScalarParameterValue(FName("ColorScaleMin"), Color.ColorMin);
	WindMaterialInstance->SetScalarParameterValue(FName("ColorScaleMax"), FMath::Max(Color.ColorMax, Color.ColorMin + 1.0e-3f));
	WindMaterialInstance->SetScalarParameterValue(FName("ColorSchemeIndex"), static_cast<float>(static_cast<uint8>(Render.ColorScheme)));
	WindMaterialInstance->SetScalarParameterValue(FName("HighValueGlow"), Immersion.HighValueGlow);
	WindMaterialInstance->SetScalarParameterValue(FName("IsoSurfaceOpacity"), Immersion.IsoSurfaceOpacity);
	WindMaterialInstance->SetScalarParameterValue(FName("BoundarySmoothness"), Immersion.BoundarySmoothness);

	VolumeOpacity = FMath::Clamp(Immersion.HeatLayerOpacity, 0.0f, 1.0f);
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::ApplyWindParticlePanelToNiagara(bool bReinitialize)
{
	const FJxSimWindParticle& Particle = SimControlPanel.Wind.Particle;
	const FJxSimWindFlow& Flow = SimControlPanel.Wind.Flow;

	NumPoint = FMath::Clamp(Particle.ParticleDensity, 1, FMath::Max(1, MaxNiagaraParticles));
	FlowSpeed = FMath::Max(1.0f, Flow.FlowSpeedScale);
	if (Flow.bParticleTrail)
	{
		DecaySpeed = FMath::Lerp(0.05f, 0.008f, FMath::Clamp(Flow.StreamlineLength, 0.0f, 1.0f));
	}
	else
	{
		DecaySpeed = 1.0f;
	}

	if (!NiagaraComponent)
	{
		return;
	}

	NiagaraComponent->SetVariableFloat(FName("ParticleSize"), Particle.ParticleSize);
	NiagaraComponent->SetVariableFloat(FName("SizeScale"), Particle.ParticleSize);
	NiagaraComponent->SetVariableFloat(FName("SpriteSize"), Particle.ParticleSize);
	NiagaraComponent->SetVariableInt(FName("ColorMode"), static_cast<int32>(Particle.ColorMode));
	NiagaraComponent->SetVariableLinearColor(FName("ParticleColor"), Particle.SolidColor);

	if (SimControlPanel.Wind.Sync.bSyncWithGlobalTimeline)
	{
		NiagaraComponent->SetVariableFloat(FName("TimeSpeed"), TimeSpeed);
	}

	if (bHasWindGpuData)
	{
		PushHeightBoundsToNiagara(bReinitialize);
	}
}

void AJxWindFieldActor::ApplySimControlPanelProperty(FName ChangedProperty)
{
	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereFactor, Pollutant)
		|| ChangedProperty == NAME_None)
	{
		VarName_Pollutant = JxSimPanel::PollutantToNcVar(SimControlPanel.Atmosphere.Factor.Pollutant);
		if (ChangedProperty != NAME_None && bHasVolumeData && !NetCDFPollutantFilePath.IsEmpty())
		{
			LoadPollutantNcData();
			PushVolumeMaterialParams();
		}
	}

	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, VisualizationMode)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, SliceHeightMeters)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, SliceAxis)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, SliceValue)
		|| ChangedProperty == NAME_None)
	{
		FJxSimAtmosphereSpatial& Spatial = SimControlPanel.Atmosphere.Spatial;

		if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, VisualizationMode)
			|| ChangedProperty == NAME_None)
		{
			switch (Spatial.VisualizationMode)
			{
			case EJxVolumeVizMode::HorizontalSlice:
				Spatial.SliceAxis = EJxVolumeSliceAxis::Altitude;
				break;
			case EJxVolumeVizMode::VerticalSection:
				Spatial.SliceAxis = EJxVolumeSliceAxis::Longitude;
				if (Spatial.SliceValue <= 0.02f)
				{
					Spatial.SliceValue = 0.5f;
				}
				break;
			case EJxVolumeVizMode::IsoSurface:
				Spatial.SliceAxis = EJxVolumeSliceAxis::Off;
				break;
			}
		}

		if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, SliceHeightMeters)
			|| (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, VisualizationMode)
				&& Spatial.SliceAxis == EJxVolumeSliceAxis::Altitude)
			|| (ChangedProperty == NAME_None && Spatial.SliceAxis == EJxVolumeSliceAxis::Altitude))
		{
			SetVolumeAltSliceMeters(Spatial.SliceHeightMeters);
			Spatial.SliceValue = VolumeAltSliceNormalized;
			Spatial.SliceAxis = EJxVolumeSliceAxis::Altitude;
		}

		if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereSpatial, SliceValue)
			&& Spatial.SliceAxis == EJxVolumeSliceAxis::Altitude)
		{
			const float Span = FMath::Max(VolumeHeightDataMax - VolumeHeightDataMin, 0.0f);
			Spatial.SliceHeightMeters = VolumeHeightDataMin + FMath::Clamp(Spatial.SliceValue, 0.0f, 1.0f) * Span;
		}

		ApplyAtmosphereSliceFromPanel();
	}

	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereRender, Quality)
		|| ChangedProperty == NAME_None)
	{
		NumStep = JxSimPanel::QualityToNumStep(SimControlPanel.Atmosphere.Render.Quality);
		if (bHasVolumeData)
		{
			PushVolumeMaterialParams();
		}
	}

	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimColorThreshold, ColorMin)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimColorThreshold, ColorMax)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereRender, ColorScheme)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereImmersion, HeatLayerOpacity)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereImmersion, HighValueGlow)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereImmersion, IsoSurfaceOpacity)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereImmersion, BoundarySmoothness)
		|| ChangedProperty == NAME_None)
	{
		PushAtmosphereRenderToMaterial();
	}

	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimAtmosphereRender, bApplyNationalStandard)
		&& SimControlPanel.Atmosphere.Render.bApplyNationalStandard)
	{
		ApplyNationalStandardColorScale();
	}

	if (ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindParticle, ParticleDensity)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindParticle, ParticleSize)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindParticle, ColorMode)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindParticle, SolidColor)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindFlow, FlowSpeedScale)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindFlow, StreamlineLength)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindFlow, bParticleTrail)
		|| ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindSync, bSyncWithGlobalTimeline)
		|| ChangedProperty == NAME_None)
	{
		const bool bNeedReinit =
			ChangedProperty == GET_MEMBER_NAME_CHECKED(FJxSimWindParticle, ParticleDensity)
			|| ChangedProperty == NAME_None;
		ApplyWindParticlePanelToNiagara(bNeedReinit);
	}
}

void AJxWindFieldActor::ApplySimControlPanel()
{
	ApplySimControlPanelProperty(NAME_None);
}

void AJxWindFieldActor::ApplyAtmosphereSliceFromPanel()
{
	const FJxSimAtmosphereSpatial& Spatial = SimControlPanel.Atmosphere.Spatial;
	const float Value01 = FMath::Clamp(Spatial.SliceValue, 0.0f, 1.0f);

	switch (Spatial.SliceAxis)
	{
	case EJxVolumeSliceAxis::Longitude:
		bVolumeAltSliceEnabled = false;
		VolumeLonSlice = FMath::Max(Value01, 0.021f);
		VolumeLatSlice = 0.0f;
		ApplyVolumeSliceAndMaskToMaterial();
		break;
	case EJxVolumeSliceAxis::Latitude:
		bVolumeAltSliceEnabled = false;
		VolumeLonSlice = 0.0f;
		VolumeLatSlice = FMath::Max(Value01, 0.021f);
		ApplyVolumeSliceAndMaskToMaterial();
		break;
	case EJxVolumeSliceAxis::Altitude:
		SetVolumeAltSliceNormalized(Value01);
		break;
	case EJxVolumeSliceAxis::Off:
	default:
		bVolumeAltSliceEnabled = false;
		VolumeLonSlice = 0.0f;
		VolumeLatSlice = 0.0f;
		ApplyVolumeSliceAndMaskToMaterial();
		break;
	}
}

void AJxWindFieldActor::ApplyNationalStandardColorScale()
{
	FJxSimAtmosphereRender& Render = SimControlPanel.Atmosphere.Render;
	Render.ColorThreshold.ColorMin = 0.0f;
	Render.ColorThreshold.ColorMax = JxSimPanel::NationalStandardMax(SimControlPanel.Atmosphere.Factor.Pollutant);
	Render.ColorScheme = EJxColorScheme::NationalAQI;
	Render.bApplyNationalStandard = false;
	PushAtmosphereRenderToMaterial();
}

#if WITH_EDITOR
void AJxWindFieldActor::PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent)
{
	const FName PropName = PropertyChangedEvent.GetPropertyName();
	if (PropertyChangedEvent.MemberProperty
		&& PropertyChangedEvent.MemberProperty->GetFName() == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, SimControlPanel))
	{
		ApplySimControlPanelProperty(PropName);
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, DataMode)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, LocalNcCacheDir))
	{
		if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, DataMode))
		{
			ApplyDataModeSettings();
		}
		LoadLocalNc();
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, NetCDFPollutantFilePath))
	{
		const FString Resolved = ResolveExistingNcFile(NetCDFPollutantFilePath, TEXT("pollutant"));
		if (!Resolved.IsEmpty())
		{
			ApplyPollutantNc(Resolved, FString());
		}
		else
		{
			UE_LOG(LogJxField, Warning, TEXT("Pollutant NC path not found: %s"), *NetCDFPollutantFilePath);
		}
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, NetCDFWindFilePath))
	{
		const FString Resolved = ResolveExistingNcFile(NetCDFWindFilePath, TEXT("wind"));
		if (!Resolved.IsEmpty())
		{
			ApplyWindNc(Resolved, LastUeBridgeWindLabel);
		}
		else
		{
			UE_LOG(LogJxField, Warning, TEXT("Wind NC path not found: %s"), *NetCDFWindFilePath);
		}
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VerticalExaggeration)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, DirectionExaggeration)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VerticalWindExaggeration)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, DecaySpeed)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, FlowSpeed)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, NumPoint)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, MaxNiagaraParticles))
	{
		if (bHasWindGpuData)
		{
			PushHeightBoundsToNiagara(true);
		}
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_U)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_V)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_W)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_Temp)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_Latitude)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_Longitude)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_Height)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VarName_Time))
	{
		if (bHasWindGpuData && !NetCDFWindFilePath.IsEmpty())
		{
			LoadWindNcData();
		}
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeLonSlice)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeLatSlice)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, bVolumeAltSliceEnabled)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeAltSliceNormalized)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeAltSliceMeters)
		|| PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeOpacity))
	{
		if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeAltSliceMeters))
		{
			SetVolumeAltSliceMeters(VolumeAltSliceMeters);
		}
		else if (PropName == GET_MEMBER_NAME_CHECKED(AJxWindFieldActor, VolumeAltSliceNormalized))
		{
			SetVolumeAltSliceNormalized(VolumeAltSliceNormalized);
		}
		else
		{
			ApplyVolumeSliceAndMaskToMaterial();
		}
	}
	Super::PostEditChangeProperty(PropertyChangedEvent);
}
#endif

FVector AJxWindFieldActor::GetPinnedVolumeWorldCenterEcefKm() const
{
	if (!VolumeWorldCenterEcefKm.IsNearlyZero())
	{
		return VolumeWorldCenterEcefKm;
	}

	if (bHasVolumeData)
	{
		return FJxFieldUtils::GeodeticToEcef(
			static_cast<double>(VolumeBoundsMin.X),
			static_cast<double>(VolumeBoundsMin.Y),
			static_cast<double>(VolumeBoundsMin.Z) / 1000.0);
	}

	return WorldCenterEcefKm;
}

void AJxWindFieldActor::GenerateProxyMesh()
{
	ProcMesh->ClearAllMeshSections();

	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UV0;
	TArray<FColor> Colors;

	const FVector3d OriginEcef = FVector3d(GetPinnedVolumeWorldCenterEcefKm());

	const int32 ResLat = FMath::Max(2, GridResolution.X);
	const int32 ResLon = FMath::Max(2, GridResolution.Y);

	const FVector MeshMin = VolumeBoundsMin;
	const FVector MeshMax = VolumeBoundsMax;
	const double LatStep = (MeshMax.X - MeshMin.X) / static_cast<double>(ResLat - 1);
	const double LonStep = (MeshMax.Y - MeshMin.Y) / static_cast<double>(ResLon - 1);


	for (int32 Layer = 0; Layer < 2; Layer++)
	{
		const double CurrentAlt = (Layer == 0) ? MeshMin.Z : MeshMax.Z;

		const uint8 HeightAlpha = (Layer == 0) ? 0 : 255;

		for (int32 x = 0; x < ResLat; x++)
		{
			for (int32 y = 0; y < ResLon; y++)
			{
				// 计算经纬度
				const double Lat = MeshMin.X + x * LatStep;
				const double Lon = MeshMin.Y + y * LonStep;

				// 核心: 坐标转换 (WGS84 -> Unreal)
				FVector3d Ecef = FJxFieldUtils::GeodeticToEcef(Lat, Lon, CurrentAlt);
				FVector Unreal = FJxFieldUtils::EcefToUnreal(Ecef, OriginEcef);
				Unreal /= UnrealPositionScaleInv;
				// UE_LOG(LogJxField,Display,TEXT("ecef %s, unreal %s,  origin ecef %s   UnrealPositionScaleInv：%f"),*P_Ecef.ToString(),*P_Unreal.ToString(),*OriginEcef.ToString(),UnrealPositionScaleInv)
				Vertices.Add(Unreal);
				Normals.Add(Unreal.GetSafeNormal()); // 法线朝向外

				UV0.Add(FVector2D(static_cast<float>(y) / (ResLon - 1), static_cast<float>(x) / (ResLat - 1)));

				Colors.Add(FColor(HeightAlpha, 0, 0, 255));
			}
		}
	}


	const int32 NumPerLayer = ResLat * ResLon;

	auto GetVertIndex = [&](int32 Layer, int32 x, int32 y)
		{
			return Layer * NumPerLayer + x * ResLon + y;
		};

	auto AddQuad = [&](int32 A, int32 B, int32 C, int32 D, bool bFlipNormal)
		{
			if (bFlipNormal)
			{
				Triangles.Add(A);
				Triangles.Add(C);
				Triangles.Add(B);
				Triangles.Add(A);
				Triangles.Add(D);
				Triangles.Add(C);
			}
			else
			{
				Triangles.Add(A);
				Triangles.Add(B);
				Triangles.Add(C);
				Triangles.Add(A);
				Triangles.Add(C);
				Triangles.Add(D);
			}
		};

	// 遍历每一个网格格子
	for (int32 x = 0; x < ResLat - 1; x++)
	{
		for (int32 y = 0; y < ResLon - 1; y++)
		{
			const int32 B00 = GetVertIndex(0, x, y);
			const int32 B10 = GetVertIndex(0, x + 1, y);
			const int32 B01 = GetVertIndex(0, x, y + 1);
			const int32 B11 = GetVertIndex(0, x + 1, y + 1);
			AddQuad(B00, B01, B11, B10, true);

			const int32 T00 = GetVertIndex(1, x, y);
			const int32 T10 = GetVertIndex(1, x + 1, y);
			const int32 T01 = GetVertIndex(1, x, y + 1);
			const int32 T11 = GetVertIndex(1, x + 1, y + 1);
			AddQuad(T00, T01, T11, T10, false);
		}
	}

	for (int32 x = 0; x < ResLat - 1; x++)
	{
		// West
		{
			constexpr int32 y = 0;
			const int32 B0 = GetVertIndex(0, x, y);
			const int32 B1 = GetVertIndex(0, x + 1, y);
			const int32 T0 = GetVertIndex(1, x, y);
			const int32 T1 = GetVertIndex(1, x + 1, y);
			AddQuad(B0, B1, T1, T0, true);
		}

		// East
		{
			const int32 y = ResLon - 1;
			const int32 B0 = GetVertIndex(0, x, y);
			const int32 B1 = GetVertIndex(0, x + 1, y);
			const int32 T0 = GetVertIndex(1, x, y);
			const int32 T1 = GetVertIndex(1, x + 1, y);
			AddQuad(B0, B1, T1, T0, false);
		}
	}

	for (int32 y = 0; y < ResLon - 1; y++)
	{
		// South
		{
			constexpr int32 x = 0;
			const int32 B0 = GetVertIndex(0, x, y);
			const int32 B1 = GetVertIndex(0, x, y + 1);
			const int32 T0 = GetVertIndex(1, x, y);
			const int32 T1 = GetVertIndex(1, x, y + 1);
			AddQuad(B0, B1, T1, T0, false);
		}

		// North
		{
			const int32 x = ResLat - 1;
			const int32 B0 = GetVertIndex(0, x, y);
			const int32 B1 = GetVertIndex(0, x, y + 1);
			const int32 T0 = GetVertIndex(1, x, y);
			const int32 T1 = GetVertIndex(1, x, y + 1);
			AddQuad(B0, B1, T1, T0, true);
		}
	}

	ProcMesh->CreateMeshSection(0, Vertices, Triangles, Normals, UV0, Colors, TArray<FProcMeshTangent>(), false);
	ProcMesh->SetMaterial(0, WindMaterialInstance);
}

void AJxWindFieldActor::StartFetchingDataNew()
{
	ApplyDataModeSettings();
	LoadLocalNc();

	if (bConnectUeBridgeOnBeginPlay)
	{
		if (!bUeBridgeConnected)
		{
			ConnectUeBridge();
		}
		UE_LOG(LogJxField, Log,
			TEXT("StartFetchingDataNew: loaded local NC, UE Bridge WS (%s) %s"),
			bUeBridgeConnected ? TEXT("connected") : TEXT("connecting"),
			DataMode == EJxFieldApiDataMode::Wind ? TEXT("wind") : TEXT("pollutant"));
		return;
	}

	UE_LOG(LogJxField, Log, TEXT("StartFetchingDataNew: local NC only (WS auto-connect disabled)"));
}

void AJxWindFieldActor::PushVolumeMaterialParams()
{
	EnsureVolumeMaterialInstance();
	if (!WindMaterialInstance || !bHasVolumeData || TimeSequenceTextures.Num() <= 0)
	{
		UE_LOG(LogJxField, Warning, TEXT("PushVolumeMaterialParams skipped: MID=%d HasVol=%d TexNum=%d RayMat=%d"),
			WindMaterialInstance != nullptr,
			bHasVolumeData ? 1 : 0,
			TimeSequenceTextures.Num(),
			RaymarchingBaseMaterial != nullptr);
		return;
	}

	WindMaterialInstance->SetScalarParameterValue(FName("NumStep"), static_cast<float>(NumStep));
	WindMaterialInstance->SetScalarParameterValue(FName("StepNum"), static_cast<float>(NumStep));
	WindMaterialInstance->SetScalarParameterValue(FName("DensityScale"), DensityScale);
	WindMaterialInstance->SetScalarParameterValue(FName("Density"), DensityScale);
	const FVector VolumeOrigin = GetPinnedVolumeWorldCenterEcefKm();
	WindMaterialInstance->SetVectorParameterValue(FName("WorldCenterEcef"), VolumeOrigin);
	WindMaterialInstance->SetVectorParameterValue(FName("WorldCenterEcefKm"), VolumeOrigin);
	WindMaterialInstance->SetVectorParameterValue(FName("BoundsMin"), VolumeBoundsMin);
	WindMaterialInstance->SetVectorParameterValue(FName("BoundsMax"), VolumeBoundsMax);
	WindMaterialInstance->SetScalarParameterValue(FName("UnrealPositionScaleInv"), UnrealPositionScaleInv);
	WindMaterialInstance->SetTextureParameterValue(FName("TexA"), TimeSequenceTextures[0]);
	WindMaterialInstance->SetTextureParameterValue(FName("TexB"), TimeSequenceTextures[0]);
	WindMaterialInstance->SetScalarParameterValue(FName("LerpAlpha"), 0.0f);
	ApplyVolumeSliceAndMaskToMaterial();

	if (ProcMesh)
	{
		ProcMesh->SetMaterial(0, WindMaterialInstance);
		ProcMesh->SetVisibility(true);
		ProcMesh->SetHiddenInGame(false);
		ProcMesh->MarkRenderStateDirty();
	}

	UE_LOG(LogJxField, Log, TEXT("PushVolumeMaterialParams OK BoundsZ[%.2f,%.2f] HeightData[%.1f,%.1f] Density=%.3f StepNum=%d LonSlice=%.2f LatSlice=%.2f AltSlice=%d/%.2f VolumeOpacity=%.2f ProcVis=%d VolumeWorldCenter=(%.3f,%.3f,%.3f)"),
		VolumeBoundsMin.Z, VolumeBoundsMax.Z, VolumeHeightDataMin, VolumeHeightDataMax, DensityScale, NumStep, VolumeLonSlice, VolumeLatSlice,
		bVolumeAltSliceEnabled ? 1 : 0, VolumeAltSliceNormalized, VolumeOpacity,
		(ProcMesh && ProcMesh->IsVisible()) ? 1 : 0,
		VolumeOrigin.X, VolumeOrigin.Y, VolumeOrigin.Z);
}

void AJxWindFieldActor::SetVolumeLonSlice(float Normalized01)
{
	VolumeLonSlice = FMath::Clamp(Normalized01, 0.0f, 1.0f);
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::SetVolumeLatSlice(float Normalized01)
{
	VolumeLatSlice = FMath::Clamp(Normalized01, 0.0f, 1.0f);
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::SetVolumeAltSliceEnabled(bool bEnabled)
{
	bVolumeAltSliceEnabled = bEnabled;
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::SetVolumeAltSliceNormalized(float Normalized01)
{
	VolumeAltSliceNormalized = FMath::Clamp(Normalized01, 0.0f, 1.0f);
	const float Span = VolumeHeightDataMax - VolumeHeightDataMin;
	VolumeAltSliceMeters = VolumeHeightDataMin + VolumeAltSliceNormalized * FMath::Max(Span, 0.0f);
	bVolumeAltSliceEnabled = true;
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::SetVolumeAltSliceMeters(float HeightMeters)
{
	VolumeAltSliceMeters = HeightMeters;
	const float Span = VolumeHeightDataMax - VolumeHeightDataMin;
	if (Span > 1.0e-6f)
	{
		VolumeAltSliceNormalized = FMath::Clamp((HeightMeters - VolumeHeightDataMin) / Span, 0.0f, 1.0f);
	}
	else
	{
		VolumeAltSliceNormalized = 0.0f;
	}
	bVolumeAltSliceEnabled = true;
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::SetVolumeOpacity(float Opacity01)
{
	float V = Opacity01;
	if (V > 1.0f)
	{
		V *= 0.01f;
	}
	VolumeOpacity = FMath::Clamp(V, 0.0f, 1.0f);
	ApplyVolumeSliceAndMaskToMaterial();
}

void AJxWindFieldActor::GetVolumeHeightSliceRange(float& OutMinMeters, float& OutMaxMeters) const
{
	OutMinMeters = VolumeHeightDataMin;
	OutMaxMeters = VolumeHeightDataMax;
}

float AJxWindFieldActor::ConvertVolumeAltNormalizedToMeters(float Normalized01) const
{
	const float T = FMath::Clamp(Normalized01, 0.0f, 1.0f);
	return VolumeHeightDataMin + T * FMath::Max(VolumeHeightDataMax - VolumeHeightDataMin, 0.0f);
}

FText AJxWindFieldActor::MakeVolumeAltSliceHeightText(float Normalized01) const
{
	const int32 Layer=FMath::RoundToInt(ConvertVolumeAltNormalizedToMeters(Normalized01));
	return FText::FromString(FString::Printf(TEXT("层 %d（无物理高度）"),Layer));
}

void AJxWindFieldActor::HandleUmgAltSliceSlider(float Value)
{
	if (Value > 1.0001f)
	{
		SetVolumeAltSliceMeters(Value);
	}
	else
	{
		SetVolumeAltSliceNormalized(Value);
	}
}

void AJxWindFieldActor::HandleUmgVolumeOpacitySlider(float Value)
{
	SetVolumeOpacity(Value);
}

namespace JxVolumeSliceUi
{
	static void ForEachWidgetRecursive(UUserWidget* Root, TFunctionRef<void(UWidget*)> Fn)
	{
		if (!Root || !Root->WidgetTree)
		{
			return;
		}
		Root->WidgetTree->ForEachWidget([&](UWidget* W)
		{
			if (!W)
			{
				return;
			}
			Fn(W);
			if (UUserWidget* Nested = Cast<UUserWidget>(W))
			{
				if (Nested != Root)
				{
					ForEachWidgetRecursive(Nested, Fn);
				}
			}
		});
	}

	static USlider* FindSliderInUserWidget(UUserWidget* Root)
	{
		USlider* Found = nullptr;
		ForEachWidgetRecursive(Root, [&](UWidget* W)
		{
			if (!Found)
			{
				Found = Cast<USlider>(W);
			}
		});
		return Found;
	}

	static void CollectSliders(UWidget* Root, TArray<USlider*>& Out)
	{
		if (!Root)
		{
			return;
		}
		if (USlider* S = Cast<USlider>(Root))
		{
			Out.AddUnique(S);
		}
		if (UUserWidget* UW = Cast<UUserWidget>(Root))
		{
			if (USlider* Inner = FindSliderInUserWidget(UW))
			{
				Out.AddUnique(Inner);
			}
		}
		if (UPanelWidget* Panel = Cast<UPanelWidget>(Root))
		{
			for (int32 i = 0; i < Panel->GetChildrenCount(); ++i)
			{
				CollectSliders(Panel->GetChildAt(i), Out);
			}
		}
	}

	static USlider* FindSliderNearLabel(UWidget* Label)
	{
		UWidget* Cur = Label;
		for (int32 Depth = 0; Depth < 10 && Cur; ++Depth)
		{
			UWidget* Parent = Cur->GetParent();
			if (!Parent)
			{
				break;
			}
			TArray<USlider*> Sliders;
			CollectSliders(Parent, Sliders);
			if (Sliders.Num() == 1)
			{
				return Sliders[0];
			}
			Cur = Parent;
		}
		return nullptr;
	}
}

void AJxWindFieldActor::TryBindUmgVolumeSliceControls()
{
	if (BoundUmgAltSliceSlider.IsValid() && BoundUmgVolumeOpacitySlider.IsValid())
	{
		bUmgSliceControlsBound = true;
		return;
	}

	TArray<UUserWidget*> FoundWidgets;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, FoundWidgets, UUserWidget::StaticClass(), false);

	for (UUserWidget* Root : FoundWidgets)
	{
		if (!Root)
		{
			continue;
		}
		const FString ClassName = Root->GetClass()->GetName();
		if (!ClassName.Contains(TEXT("UMG_New")))
		{
			continue;
		}

		UWidget* HeightLabel = nullptr;
		UWidget* OpacityLabel = nullptr;
		int32 OpacityRank = 0;
		JxVolumeSliceUi::ForEachWidgetRecursive(Root, [&](UWidget* W)
		{
			if (const UTextBlock* Text = Cast<UTextBlock>(W))
			{
				const FString S = Text->GetText().ToString();
				if (!HeightLabel && S.Contains(TEXT("切片高度")))
				{
					HeightLabel = W;
				}
				int32 Rank = 0;
				if (S.Contains(TEXT("图层整体透明度")))
				{
					Rank = 3;
				}
				else if (S.Contains(TEXT("整体透明度")) && !S.Contains(TEXT("切片")))
				{
					Rank = 2;
				}
				else if (S.Contains(TEXT("切片透明度")))
				{
					Rank = 1;
				}
				if (Rank > OpacityRank)
				{
					OpacityRank = Rank;
					OpacityLabel = W;
				}
			}
		});

		if (!BoundUmgAltSliceSlider.IsValid() && HeightLabel)
		{
			if (USlider* Slider = JxVolumeSliceUi::FindSliderNearLabel(HeightLabel))
			{
				Slider->OnValueChanged.AddUniqueDynamic(this, &AJxWindFieldActor::HandleUmgAltSliceSlider);
				BoundUmgAltSliceSlider = Slider;
				const float StartVal = Slider->GetValue();
				if (StartVal > 0.02f)
				{
					HandleUmgAltSliceSlider(StartVal);
				}
				UE_LOG(LogJxField, Log, TEXT("Bound UMG_New 切片高度 slider=%s value=%.3f"), *Slider->GetName(), StartVal);
			}
			else
			{
				UE_LOG(LogJxField, Warning, TEXT("UMG_New found label 切片高度 but no nearby Slider. Bind OnValueChanged to SetVolumeAltSliceMeters or SetVolumeAltSliceNormalized."));
			}
		}
		if (!BoundUmgVolumeOpacitySlider.IsValid() && OpacityLabel)
		{
			if (USlider* Slider = JxVolumeSliceUi::FindSliderNearLabel(OpacityLabel))
			{
				Slider->OnValueChanged.AddUniqueDynamic(this, &AJxWindFieldActor::HandleUmgVolumeOpacitySlider);
				BoundUmgVolumeOpacitySlider = Slider;
				HandleUmgVolumeOpacitySlider(Slider->GetValue());
				FString LabelStr;
				if (const UTextBlock* LabelText = Cast<UTextBlock>(OpacityLabel))
				{
					LabelStr = LabelText->GetText().ToString();
				}
				UE_LOG(LogJxField, Log, TEXT("Bound UMG_New volume opacity slider=%s label=%s"),
					*Slider->GetName(), *LabelStr);
			}
		}
	}

	bUmgSliceControlsBound = BoundUmgAltSliceSlider.IsValid();
}

void AJxWindFieldActor::ApplyVolumeSliceAndMaskToMaterial()
{
	if (!WindMaterialInstance)
	{
		return;
	}

	// 高度切片：SliceAxis=2，SliceValue=归一化高度 W。关闭剖切用 Axis=3。
	if (bVolumeAltSliceEnabled)
	{
		WindMaterialInstance->SetScalarParameterValue(FName("SliceAxis"), 2.0f);
		WindMaterialInstance->SetScalarParameterValue(FName("SliceValue"), FMath::Clamp(VolumeAltSliceNormalized, 0.0f, 1.0f));
	}
	else
	{
		const bool bUseLon = VolumeLonSlice > 0.02f;
		const bool bUseLat = VolumeLatSlice > 0.02f;
		if (!bUseLon && !bUseLat)
		{
			WindMaterialInstance->SetScalarParameterValue(FName("SliceAxis"), 3.0f);
			WindMaterialInstance->SetScalarParameterValue(FName("SliceValue"), 1.0f);
		}
		else if (bUseLon && !bUseLat)
		{
			WindMaterialInstance->SetScalarParameterValue(FName("SliceAxis"), 0.0f);
			WindMaterialInstance->SetScalarParameterValue(FName("SliceValue"), VolumeLonSlice);
		}
		else if (bUseLat && !bUseLon)
		{
			WindMaterialInstance->SetScalarParameterValue(FName("SliceAxis"), 1.0f);
			WindMaterialInstance->SetScalarParameterValue(FName("SliceValue"), VolumeLatSlice);
		}
		else
		{
			WindMaterialInstance->SetScalarParameterValue(FName("SliceAxis"), 0.0f);
			WindMaterialInstance->SetScalarParameterValue(FName("SliceValue"), VolumeLonSlice);
		}
	}

	WindMaterialInstance->SetScalarParameterValue(FName("TotalOpecity"), VolumeOpacity);
	WindMaterialInstance->SetScalarParameterValue(FName("TotalOpacity"), VolumeOpacity);

	if (UTexture2D* WhiteTex = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")))
	{
		WindMaterialInstance->SetTextureParameterValue(FName("Tex_JJJMask"), WhiteTex);
	}
}

void AJxWindFieldActor::RebuildDebugWindArrows(
	const float* LatAxis, int32 LatCount,
	const float* LonAxis, int32 LonCount,
	const float* U, const float* V, const float* GeoM, int32 SpatialCount,
	int32 NumLevel,
	int32 NumLat,
	int32 NumLon)
{
	DebugWindArrows.Reset();
	(void)NumLevel;
	if (!bDebugDrawWindVectors || !LatAxis || !LonAxis || !U || !V || !GeoM ||
		NumLat <= 0 || NumLon <= 0 || LatCount < NumLat || LonCount < NumLon)
	{
		return;
	}

	const int32 Step = FMath::Clamp(DebugWindGridStep, 4, 64);
	const float SampleAltKm = 0.5f * (WindBoundsMin.Z + WindBoundsMax.Z);
	const float InvScale = FMath::Max(UnrealPositionScaleInv, KINDA_SMALL_NUMBER);
	const int32 LayerSize = NumLat * NumLon;
	const int32 SafeLevels = FMath::Max(NumLevel, 1);

	// WorldCenter ENU 基（与 WindField.usf 一致）
	const FVector3d Origin(WorldCenterEcefKm);
	constexpr double Wgs84AKm = 6378.137;
	constexpr double Wgs84BKm = 6356.752314245;
	const static FVector3d OneOverRadiiSq = FVector3d(
		1.0 / (Wgs84AKm * Wgs84AKm),
		1.0 / (Wgs84AKm * Wgs84AKm),
		1.0 / (Wgs84BKm * Wgs84BKm));
	FVector3d UpR = (Origin * OneOverRadiiSq).GetSafeNormal();
	FVector3d EastR(-Origin.Y, Origin.X, 0.0);
	EastR = EastR.SizeSquared() < 1e-20 ? FVector3d(1, 0, 0) : EastR.GetSafeNormal();
	const FVector3d NorthR = FVector3d::CrossProduct(UpR, EastR);

	auto SampleUVAtHeight = [&](int32 Li, int32 Lj, float& OutU, float& OutV)
		{
			OutU = 0.0f;
			OutV = 0.0f;
			if (SafeLevels <= 1)
			{
				const int32 Flat = Li * NumLon + Lj;
				if (Flat >= 0 && Flat < SpatialCount)
				{
					OutU = U[Flat];
					OutV = V[Flat];
				}
				return;
			}

			int32 Lev0 = 0;
			int32 Lev1 = 0;
			float Alpha = 0.0f;
			bool bFound = false;
			for (int32 K = 0; K < SafeLevels - 1; ++K)
			{
				const int32 FlatA = K * LayerSize + Li * NumLon + Lj;
				const int32 FlatB = (K + 1) * LayerSize + Li * NumLon + Lj;
				if (FlatB >= SpatialCount)
				{
					break;
				}
				const float HA = GeoM[FlatA] / 1000.0f;
				const float HB = GeoM[FlatB] / 1000.0f;
				const float HLo = FMath::Min(HA, HB);
				const float HHi = FMath::Max(HA, HB);
				if (SampleAltKm >= HLo && SampleAltKm <= HHi)
				{
					Lev0 = K;
					Lev1 = K + 1;
					Alpha = FMath::Clamp((SampleAltKm - HA) / FMath::Max(HB - HA, KINDA_SMALL_NUMBER), 0.0f, 1.0f);
					bFound = true;
					break;
				}
			}
			if (!bFound)
			{
				const int32 Flat0 = Li * NumLon + Lj;
				const int32 FlatN = (SafeLevels - 1) * LayerSize + Li * NumLon + Lj;
				const float H0 = GeoM[Flat0] / 1000.0f;
				const float HN = GeoM[FlatN] / 1000.0f;
				Lev0 = Lev1 = (SampleAltKm <= FMath::Min(H0, HN))
					? ((H0 <= HN) ? 0 : SafeLevels - 1)
					: ((HN >= H0) ? SafeLevels - 1 : 0);
				Alpha = 0.0f;
			}

			const int32 Flat0 = Lev0 * LayerSize + Li * NumLon + Lj;
			const int32 Flat1 = Lev1 * LayerSize + Li * NumLon + Lj;
			OutU = FMath::Lerp(U[Flat0], U[Flat1], Alpha);
			OutV = FMath::Lerp(V[Flat0], V[Flat1], Alpha);
		};

	for (int32 Li = 0; Li < NumLat; Li += Step)
	{
		for (int32 Lj = 0; Lj < NumLon; Lj += Step)
		{
			float RawU = 0.0f;
			float RawV = 0.0f;
			SampleUVAtHeight(Li, Lj, RawU, RawV);
			if (!FMath::IsFinite(RawU) || !FMath::IsFinite(RawV) || (FMath::IsNearlyZero(RawU) && FMath::IsNearlyZero(RawV)))
			{
				continue;
			}

			const FVector3d Ecef = FJxFieldUtils::GeodeticToEcef(LatAxis[Li], LonAxis[Lj], SampleAltKm);
			const FVector UnrealPos = FJxFieldUtils::EcefToUnreal(Ecef, Origin) / InvScale;

			const FVector3d Up = Ecef.GetSafeNormal();
			FVector3d East(-Ecef.Y, Ecef.X, 0.0);
			East = East.SizeSquared() < 1e-20 ? FVector3d(1, 0, 0) : East.GetSafeNormal();
			const FVector3d North = FVector3d::CrossProduct(Up, East);
			const FVector3d WindEcef = RawU * East + RawV * North;

			FVector UnrealVel(
				static_cast<float>(FVector3d::DotProduct(WindEcef, EastR)),
				static_cast<float>(FVector3d::DotProduct(WindEcef, -NorthR)),
				0.0f);
			UnrealVel *= 100.0f; // m/s -> cm/s

			FWindDebugArrow Arrow;
			Arrow.Start = UnrealPos;
			Arrow.End = UnrealPos + UnrealVel.GetSafeNormal() * DebugWindArrowLengthCm;
			DebugWindArrows.Add(Arrow);
		}
	}

	UE_LOG(LogJxField, Log, TEXT("RebuildDebugWindArrows: %d arrows (step=%d midH=%.1fm ZKm[%.3f,%.3f])"),
		DebugWindArrows.Num(), Step, SampleAltKm * 1000.0f, WindBoundsMin.Z, WindBoundsMax.Z);
}

void AJxWindFieldActor::ConnectUeBridge()
{
	if (UeWsUrl.IsEmpty())
	{
		UE_LOG(LogJxField, Warning, TEXT("ConnectUeBridge: UeWsUrl empty"));
		return;
	}

	// 失败后 socket 可能仍 Valid 但未连接；允许重连。仅在已连通时跳过。
	if (UeBridgeSocket.IsValid() && UeBridgeSocket->IsConnected())
	{
		bUeBridgeConnected = true;
		UE_LOG(LogJxField, Log, TEXT("ConnectUeBridge: already connected %s"), *UeWsUrl);
		return;
	}

	DisconnectUeBridge();

	if (!FModuleManager::Get().IsModuleLoaded(TEXT("WebSockets")))
	{
		FModuleManager::Get().LoadModule(TEXT("WebSockets"));
	}

	// 关键：不要用 CreateWebSocket(Url, FString())。
	// 空 FString 会被塞进 Protocols，发出 Sec-WebSocket-Protocol:（空/无效），
	// FastAPI/Starlette 往往不回该头 → 握手非 101 / 连接失败。
	TArray<FString> Protocols; // 故意为空：不协商子协议
	TMap<FString, FString> UpgradeHeaders;
	UpgradeHeaders.Add(TEXT("User-Agent"), TEXT("JxField-UEBridge/1.0"));

	UeBridgeSocket = FWebSocketsModule::Get().CreateWebSocket(UeWsUrl, Protocols, UpgradeHeaders);
	if (!UeBridgeSocket.IsValid())
	{
		UE_LOG(LogJxField, Error, TEXT("ConnectUeBridge: CreateWebSocket failed for %s"), *UeWsUrl);
		return;
	}

	TWeakObjectPtr<AJxWindFieldActor> WeakThis(this);

	UeBridgeSocket->OnConnected().AddLambda([WeakThis]()
		{
			AsyncTask(ENamedThreads::GameThread, [WeakThis]()
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->bUeBridgeConnected = true;
						Self->UeBridgePingAccum = 0.0f;
						UE_LOG(LogJxField, Log, TEXT("UE Bridge connected: %s"), *Self->UeWsUrl);
					}
				});
		});

	UeBridgeSocket->OnConnectionError().AddLambda([WeakThis](const FString& Error)
		{
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Error]()
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->bUeBridgeConnected = false;
						UE_LOG(LogJxField, Error,
							TEXT("UE Bridge connection error: %s | url=%s | hint=confirm bridge on :8002, path /api/v1/ue/ws, no subprotocol"),
							*Error, *Self->UeWsUrl);
					}
				});
		});

	UeBridgeSocket->OnClosed().AddLambda([WeakThis](int32 StatusCode, const FString& Reason, bool bWasClean)
		{
			AsyncTask(ENamedThreads::GameThread, [WeakThis, StatusCode, Reason, bWasClean]()
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->bUeBridgeConnected = false;
						Self->ResetUeBridgePendingNc();
						UE_LOG(LogJxField, Warning,
							TEXT("UE Bridge closed: code=%d clean=%d reason=%s"),
							StatusCode, bWasClean ? 1 : 0, *Reason);
					}
				});
		});

	UeBridgeSocket->OnMessage().AddLambda([WeakThis](const FString& Message)
		{
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Message]()
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->HandleUeBridgeTextMessage(Message);
					}
				});
		});

#if ENGINE_MAJOR_VERSION >= 5 && ENGINE_MINOR_VERSION >= 5
	UeBridgeSocket->OnBinaryMessage().AddLambda([WeakThis](const void* Data, SIZE_T Size, bool bIsLastFragment)
		{
			UE_LOG(LogJxField, Log,
				TEXT("UE Bridge WS binary frame received size=%zu isLast=%d"),
				Size, bIsLastFragment ? 1 : 0);
			TArray<uint8> Chunk;
			if (Data && Size > 0)
			{
				Chunk.Append(static_cast<const uint8*>(Data), static_cast<int32>(Size));
			}
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Chunk = MoveTemp(Chunk)]() mutable
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->HandleUeBridgeBinaryChunk(Chunk);
					}
				});
		});
#else
	UeBridgeSocket->OnRawMessage().AddLambda([WeakThis](const void* Data, SIZE_T Size, SIZE_T /*BytesRemaining*/)
		{
			UE_LOG(LogJxField, Log,
				TEXT("UE Bridge WS binary frame received size=%zu"),
				Size);
			TArray<uint8> Chunk;
			if (Data && Size > 0)
			{
				Chunk.Append(static_cast<const uint8*>(Data), static_cast<int32>(Size));
			}
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Chunk = MoveTemp(Chunk)]() mutable
				{
					if (AJxWindFieldActor* Self = WeakThis.Get())
					{
						Self->HandleUeBridgeBinaryChunk(Chunk);
					}
				});
		});
#endif

	UE_LOG(LogJxField, Log, TEXT("UE Bridge connecting: %s (protocols=none)"), *UeWsUrl);
	UeBridgeSocket->Connect();
}

void AJxWindFieldActor::DisconnectUeBridge()
{
	ResetUeBridgePendingNc();
	bUeBridgeConnected = false;
	UeBridgePingAccum = 0.0f;

	if (UeBridgeSocket.IsValid())
	{
		UeBridgeSocket->OnConnected().Clear();
		UeBridgeSocket->OnConnectionError().Clear();
		UeBridgeSocket->OnClosed().Clear();
		UeBridgeSocket->OnMessage().Clear();
#if ENGINE_MAJOR_VERSION >= 5 && ENGINE_MINOR_VERSION >= 5
		UeBridgeSocket->OnBinaryMessage().Clear();
#else
		UeBridgeSocket->OnRawMessage().Clear();
#endif
		if (UeBridgeSocket->IsConnected())
		{
			UeBridgeSocket->Close();
		}
		UeBridgeSocket.Reset();
	}
}

void AJxWindFieldActor::SendUeBridgePing()
{
	if (!UeBridgeSocket.IsValid() || !UeBridgeSocket->IsConnected())
	{
		return;
	}
	UeBridgeSocket->Send(TEXT("{\"type\":\"ping\"}"));
}

void AJxWindFieldActor::ResetUeBridgePendingNc()
{
	bUeBridgePendingNc = false;
	bUeBridgeSkipNextBinary = false;
	UeBridgePendingBytes = 0;
	UeBridgePendingKind.Reset();
	UeBridgePendingLabel.Reset();
	UeBridgePendingLayerId.Reset();
	UeBridgePendingFilename.Reset();
	UeBridgePendingProduct.Reset();
	UeBridgePendingRequestId.Reset();
	UeBridgePendingBuffer.Reset();
}

void AJxWindFieldActor::HandleUeBridgeTextMessage(const FString& Message)
{
	if (bIsShuttingDown || Message.IsEmpty())
	{
		return;
	}

	// 纯文本 ping/pong
	if (Message.Equals(TEXT("ping"), ESearchCase::IgnoreCase))
	{
		if (UeBridgeSocket.IsValid() && UeBridgeSocket->IsConnected())
		{
			UeBridgeSocket->Send(TEXT("{\"type\":\"pong\"}"));
		}
		return;
	}
	if (Message.Equals(TEXT("pong"), ESearchCase::IgnoreCase))
	{
		return;
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Message);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		UE_LOG(LogJxField, Warning, TEXT("UE Bridge non-JSON text (%d chars): %.80s"),
			Message.Len(), *Message);
		return;
	}

	const FString Type = Root->GetStringField(TEXT("type"));
	if (Type.Equals(TEXT("welcome"), ESearchCase::IgnoreCase))
	{
		const FString Protocol = Root->HasField(TEXT("protocol"))
			? Root->GetStringField(TEXT("protocol")) : FString();
		const int32 Clients = Root->HasField(TEXT("connected_clients"))
			? static_cast<int32>(Root->GetNumberField(TEXT("connected_clients"))) : -1;
		bUeBridgeConnected = true;
		UE_LOG(LogJxField, Log, TEXT("UE Bridge welcome protocol=%s connected_clients=%d"),
			*Protocol, Clients);
		return;
	}
	if (Type.Equals(TEXT("pong"), ESearchCase::IgnoreCase))
	{
		return;
	}
	if (Type.Equals(TEXT("ping"), ESearchCase::IgnoreCase))
	{
		if (UeBridgeSocket.IsValid() && UeBridgeSocket->IsConnected())
		{
			UeBridgeSocket->Send(TEXT("{\"type\":\"pong\"}"));
		}
		return;
	}
	if (Type.Equals(TEXT("nc_bundle"), ESearchCase::IgnoreCase))
	{
		LastUeBridgeRequestId = Root->HasField(TEXT("request_id"))
			? Root->GetStringField(TEXT("request_id")) : FString();
		const int32 Count = Root->HasField(TEXT("count"))
			? static_cast<int32>(Root->GetNumberField(TEXT("count"))) : 0;
		if (Root->HasField(TEXT("scene")))
		{
			const TSharedPtr<FJsonObject> Scene = Root->GetObjectField(TEXT("scene"));
			if (Scene.IsValid())
			{
				if (Scene->HasField(TEXT("pollutant")))
				{
					LastUeBridgePollutantLabel = Scene->GetStringField(TEXT("pollutant"));
				}
				if (Scene->HasField(TEXT("heatmap_visible")))
				{
					const bool bVisible = Scene->GetBoolField(TEXT("heatmap_visible"));
					if (ProcMesh)
					{
						ProcMesh->SetVisibility(bVisible);
					}
				}
			}
		}
		UE_LOG(LogJxField, Log, TEXT("UE Bridge nc_bundle request_id=%s count=%d"),
			*LastUeBridgeRequestId, Count);
		return;
	}
	if (Type.Equals(TEXT("nc_file"), ESearchCase::IgnoreCase))
	{
		// 新控制帧：丢弃未完成旧 Pending，避免串包
		ResetUeBridgePendingNc();

		UeBridgePendingRequestId = Root->HasField(TEXT("request_id"))
			? Root->GetStringField(TEXT("request_id")) : FString();
		UeBridgePendingKind = Root->HasField(TEXT("kind"))
			? Root->GetStringField(TEXT("kind")) : FString();
		UeBridgePendingLabel = Root->HasField(TEXT("label"))
			? Root->GetStringField(TEXT("label")) : FString();
		UeBridgePendingLayerId = Root->HasField(TEXT("layer_id"))
			? Root->GetStringField(TEXT("layer_id")) : FString();
		UeBridgePendingFilename = Root->HasField(TEXT("filename"))
			? Root->GetStringField(TEXT("filename")) : TEXT("field.nc");
		UeBridgePendingProduct = Root->HasField(TEXT("product"))
			? Root->GetStringField(TEXT("product")) : FString();
		UeBridgePendingBytes = Root->HasField(TEXT("bytes"))
			? static_cast<int32>(Root->GetNumberField(TEXT("bytes"))) : 0;
		LastUeBridgeRequestId = UeBridgePendingRequestId;

		const bool bSupportedKind = UeBridgePendingKind.Equals(TEXT("pollutant"), ESearchCase::IgnoreCase)
			|| UeBridgePendingKind.Contains(TEXT("wind"), ESearchCase::IgnoreCase);
		if (!bSupportedKind)
		{
			bUeBridgeSkipNextBinary = true;
			UE_LOG(LogJxField, Log,
				TEXT("UE Bridge nc_file kind=%s ignored (only pollutant/wind). Will skip next binary (%d bytes)."),
				*UeBridgePendingKind, UeBridgePendingBytes);
			return;
		}

		if (UeBridgePendingBytes <= 0)
		{
			UE_LOG(LogJxField, Error, TEXT("UE Bridge nc_file %s bytes<=0, ignore"), *UeBridgePendingKind);
			ResetUeBridgePendingNc();
			return;
		}

		bUeBridgePendingNc = true;
		UeBridgePendingBuffer.Reserve(UeBridgePendingBytes);
		if (!UeBridgePendingLabel.IsEmpty())
		{
			if (UeBridgePendingKind.Contains(TEXT("wind"), ESearchCase::IgnoreCase))
			{
				LastUeBridgeWindLabel = UeBridgePendingLabel;
			}
			else
			{
				LastUeBridgePollutantLabel = UeBridgePendingLabel;
			}
		}
		UE_LOG(LogJxField, Log,
			TEXT("UE Bridge nc_file kind=%s label=%s bytes=%d product=%s layer_id=%s file=%s"),
			*UeBridgePendingKind, *UeBridgePendingLabel, UeBridgePendingBytes, *UeBridgePendingProduct,
			*UeBridgePendingLayerId, *UeBridgePendingFilename);
		return;
	}

	UE_LOG(LogJxField, Log, TEXT("UE Bridge unhandled text type=%s (message=%d chars)"),
		*Type, Message.Len());
}

void AJxWindFieldActor::HandleUeBridgeBinaryChunk(const TArray<uint8>& Chunk)
{
	if (bIsShuttingDown || Chunk.Num() == 0)
	{
		return;
	}

	if (bUeBridgeSkipNextBinary)
	{
		// 不支持的 kind 的二进制：按 PendingBytes 丢弃（可能分片）
		if (UeBridgePendingBytes <= 0)
		{
			bUeBridgeSkipNextBinary = false;
			return;
		}
		const int32 Take = FMath::Min(Chunk.Num(), UeBridgePendingBytes);
		UeBridgePendingBytes -= Take;
		if (UeBridgePendingBytes <= 0)
		{
		UE_LOG(LogJxField, Log, TEXT("UE Bridge skipped unsupported binary complete"));
		ResetUeBridgePendingNc();
		}
		else if (Take < Chunk.Num())
		{
			// 同一回调多余字节不应出现；保守重置
			ResetUeBridgePendingNc();
		}
		return;
	}

	if (!bUeBridgePendingNc || UeBridgePendingBytes <= 0)
	{
		UE_LOG(LogJxField, Warning,
			TEXT("UE Bridge unexpected binary chunk (%d bytes) without pending nc_file"), Chunk.Num());
		return;
	}

	UeBridgePendingBuffer.Append(Chunk.GetData(), Chunk.Num());

	if (UeBridgePendingBuffer.Num() == Chunk.Num())
	{
		// 首片到达：数据确实收到了，标记接收开始
		UE_LOG(LogJxField, Log,
			TEXT("UE Bridge binary RECEIVED first chunk kind=%s label=%s expected=%d bytes (chunk +%d)"),
			*UeBridgePendingKind, *UeBridgePendingLabel, UeBridgePendingBytes, Chunk.Num());
	}
	else
	{
		UE_LOG(LogJxField, Log, TEXT("UE Bridge binary +%d -> %d / %d bytes"),
			Chunk.Num(), UeBridgePendingBuffer.Num(), UeBridgePendingBytes);
	}

	if (UeBridgePendingBuffer.Num() >= UeBridgePendingBytes)
	{
		if (UeBridgePendingBuffer.Num() > UeBridgePendingBytes)
		{
			UE_LOG(LogJxField, Warning,
				TEXT("UE Bridge binary received more bytes than declared (%d > %d), truncating"),
				UeBridgePendingBuffer.Num(), UeBridgePendingBytes);
			UeBridgePendingBuffer.SetNum(UeBridgePendingBytes, false);
		}
		FinalizeUeBridgeNcFile();
	}
}

void AJxWindFieldActor::FinalizeUeBridgeNcFile()
{
	if (!bUeBridgePendingNc || UeBridgePendingBuffer.Num() <= 0)
	{
		ResetUeBridgePendingNc();
		return;
	}

	const FString CacheDir = GetLocalNcCacheDir();
	IFileManager::Get().MakeDirectory(*CacheDir, true);

	const bool bWind = UeBridgePendingKind.Contains(TEXT("wind"), ESearchCase::IgnoreCase);
	const FString KindTag = bWind ? TEXT("wind") : TEXT("pollutant");

	// 文件名只用 ASCII：netcdf C 库打不开中文路径（rc=-101 HDF error）。
	// 中文 label（如 "PM2.5多层拼接"）会被压缩成 "PM2_5_..."。
	const FString SafeLabel = MakeAsciiSafeFileName(
		UeBridgePendingLabel.IsEmpty() ? KindTag : UeBridgePendingLabel);
	const FString OutPath = FPaths::Combine(
		CacheDir,
		FString::Printf(TEXT("%s_%s_%s.nc"), *KindTag, *SafeLabel, *FGuid::NewGuid().ToString(EGuidFormats::Digits)));

	const TArray<uint8> FileBytes = MoveTemp(UeBridgePendingBuffer);
	const FString Label = UeBridgePendingLabel;
	const FString RequestId = UeBridgePendingRequestId;
	const int32 Expected = UeBridgePendingBytes;
	ResetUeBridgePendingNc();

	if (!FFileHelper::SaveArrayToFile(FileBytes, *OutPath))
	{
		UE_LOG(LogJxField, Error, TEXT("UE Bridge failed to write NC (%d bytes) -> %s"),
			FileBytes.Num(), *OutPath);
		return;
	}

	UE_LOG(LogJxField, Log,
		TEXT("UE Bridge wrote NC kind=%s request_id=%s bytes=%d (expect=%d) -> %s"),
		*KindTag, *RequestId, FileBytes.Num(), Expected, *OutPath);

	if (bWind)
	{
		ApplyWindNc(OutPath, Label);
	}
	else
	{
		ApplyPollutantNc(OutPath, Label);
	}
}

bool AJxWindFieldActor::ApplyPollutantNc(const FString& NcPath, const FString& Label)
{
	if (bIsShuttingDown)
	{
		return false;
	}
	if (NcPath.IsEmpty() || !FPaths::FileExists(NcPath))
	{
		UE_LOG(LogJxField, Error, TEXT("ApplyPollutantNc: file missing %s"), *NcPath);
		return false;
	}

	DataMode = EJxFieldApiDataMode::Pollutant;
	ApplyDataModeSettings();
	VarName_Height = TEXT("height");
	if (!Label.IsEmpty())
	{
		VarName_Pollutant = Label;
	}
	else if (VarName_Pollutant.IsEmpty())
	{
		VarName_Pollutant = LastUeBridgePollutantLabel.IsEmpty() ? TEXT("PM25") : LastUeBridgePollutantLabel;
	}
	LastUeBridgePollutantLabel = VarName_Pollutant;
	SimControlPanel.Atmosphere.Factor.Pollutant = JxSimPanel::NcVarToPollutant(VarName_Pollutant);
	NetCDFPollutantFilePath = NcPath;

	if (!GpuResources)
	{
		GpuResources = new FWindFieldResources();
	}

	EnsureVolumeMaterialInstance();
	if (ProcMesh)
	{
		ProcMesh->SetVisibility(true);
	}
	if (NiagaraComponent)
	{
		NiagaraComponent->SetVisibility(false);
	}

	const int32 NumFrames = LoadPollutantNcData();
	if (NumFrames <= 0)
	{
		UE_LOG(LogJxField, Error,
			TEXT("ApplyPollutantNc: LoadPollutantNcData failed path=%s var=%s"),
			*NcPath, *VarName_Pollutant);
		return false;
	}

	PushVolumeMaterialParams();
	UE_LOG(LogJxField, Log, TEXT("ApplyPollutantNc OK frames=%d var=%s path=%s"),
		NumFrames, *VarName_Pollutant, *NcPath);
	return true;
}

bool AJxWindFieldActor::ApplyWindNc(const FString& NcPath, const FString& Label)
{
	if (bIsShuttingDown)
	{
		return false;
	}
	if (NcPath.IsEmpty() || !FPaths::FileExists(NcPath))
	{
		UE_LOG(LogJxField, Error, TEXT("ApplyWindNc: file missing %s"), *NcPath);
		return false;
	}

	if (!Label.IsEmpty())
	{
		LastUeBridgeWindLabel = Label;
	}

	DataMode = EJxFieldApiDataMode::Wind;
	ApplyDataModeSettings();
	NetCDFWindFilePath = NcPath;

	if (!GpuResources)
	{
		GpuResources = new FWindFieldResources();
	}

	if (LoadWindNcData() <= 0)
	{
		UE_LOG(LogJxField, Error,
			TEXT("ApplyWindNc: LoadWindNcData failed path=%s label=%s"),
			*NcPath, *LastUeBridgeWindLabel);
		return false;
	}

	UE_LOG(LogJxField, Log, TEXT("ApplyWindNc OK NumPoint=%d label=%s path=%s"),
		NumPoint, *LastUeBridgeWindLabel, *NcPath);
	return true;
}


namespace
{
std::string MacroNcPath(const FString& Path)
{
    return TCHAR_TO_UTF8(*FPaths::ConvertRelativePathToFull(Path));
}
}

void AJxWindFieldActor::SetMacroTimeUnixSeconds(double Seconds)
{
    if (MacroTimeSeconds.IsEmpty() || !FMath::IsFinite(Seconds)) return;
    CurrentUnixSeconds = FMath::Clamp(Seconds, MacroTimeSeconds[0], MacroTimeSeconds.Last());
    UpdateMacroTime(0.0);
}

void AJxWindFieldActor::UpdateMacroTime(double DeltaSeconds)
{
    if (MacroTimeSeconds.IsEmpty()) return;
    const double First = MacroTimeSeconds[0], Last = MacroTimeSeconds.Last();
    if (bDataPlaying) CurrentUnixSeconds += DeltaSeconds * FMath::Max(0.f, TimeSpeed);
    if (CurrentUnixSeconds > Last) {
        if (bLoopData && Last > First) CurrentUnixSeconds = First + FMath::Fmod(CurrentUnixSeconds - First, Last - First);
        else { CurrentUnixSeconds = Last; bDataPlaying = false; }
    }
    CurrentUnixSeconds = FMath::Clamp(CurrentUnixSeconds, First, Last);
    CurrentFrameA = CurrentFrameB = 0; CurrentFrameAlpha = 0;
    for (int32 I = 1; I < MacroTimeSeconds.Num(); ++I) {
        if (CurrentUnixSeconds <= MacroTimeSeconds[I]) {
            CurrentFrameA = I - 1; CurrentFrameB = I;
            CurrentFrameAlpha = (CurrentUnixSeconds - MacroTimeSeconds[I-1]) / (MacroTimeSeconds[I] - MacroTimeSeconds[I-1]);
            break;
        }
    }
    const FDateTime UTC = FDateTime(1970,1,1) + FTimespan::FromSeconds(CurrentUnixSeconds);
    const FString NewTime = UTC.ToString(TEXT("%Y-%m-%dT%H:%M:%S")) + TEXT("Z");
    if (NewTime != CurrentTime) { CurrentTime = NewTime; OnTimeChanged.Broadcast(CurrentTime); }
    if (WindMaterialInstance && TimeSequenceTextures.IsValidIndex(CurrentFrameA) && TimeSequenceTextures.IsValidIndex(CurrentFrameB)) {
        WindMaterialInstance->SetTextureParameterValue(TEXT("TexA"), TimeSequenceTextures[CurrentFrameA]);
        WindMaterialInstance->SetTextureParameterValue(TEXT("TexB"), TimeSequenceTextures[CurrentFrameB]);
        WindMaterialInstance->SetScalarParameterValue(TEXT("LerpAlpha"), CurrentFrameAlpha);
    }
}

int AJxWindFieldActor::LoadPollutantNcData()
{
    bHasVolumeData = false;
    if (ProcMesh) ProcMesh->SetVisibility(false);
    TimeSequenceTextures.Reset(); MacroTimeSeconds.Reset(); TimeQueries.Reset();
    try {
        const FString Path = ResolveExistingNcFile(NetCDFPollutantFilePath, TEXT("pollutant"));
        if (Path.IsEmpty()) throw std::runtime_error("Pollutant NC file not found");
        JxMacroNc::Reader Data(MacroNcPath(Path),true);
        const std::string Variable = Data.Resolve(TCHAR_TO_UTF8(*VarName_Pollutant));
        NetCDFPollutantFilePath = Path; VarName_Pollutant = UTF8_TO_TCHAR(Variable.c_str());
        LoadedVariableUnits = UTF8_TO_TCHAR(Data.Units(Variable).c_str());
        AvailableNcVariables.Reset(); for (const auto& V:Data.Variables) AvailableNcVariables.Add(UTF8_TO_TCHAR(V.c_str()));
        const int32 Levels = Data.Layers(Variable), Plane = Data.Nx * Data.Ny;
        VolumeDimensionCounts = FIntVector4(Levels,Data.Ny,Data.Nx,Data.Nt); DimensionCounts = VolumeDimensionCounts;
        bLayerIndexCoordinates = true; VolumeHeightDataMin = 0; VolumeHeightDataMax = Levels - 1;
        // These are display-space offsets in km. They are never presented as NC altitude.
        const float Spacing = FMath::Max(LayerDisplaySpacingKm,0.001f);
        VolumeBoundsMin = FVector(Data.South,Data.West,0);
        VolumeBoundsMax = FVector(Data.North,Data.East,FMath::Max(Levels-1,1)*Spacing);
        VolumeWorldCenterEcefKm = FJxFieldUtils::GeodeticToEcef(Data.South,Data.West,0);
        GridResolution = FIntPoint(64,64); DataBoundsMin=VolumeBoundsMin; DataBoundsMax=VolumeBoundsMax;
        MacroTimeSeconds.Append(Data.Times.data(),Data.Nt); CurrentUnixSeconds = MacroTimeSeconds[0];
        LoadedMinimum = TNumericLimits<float>::Max(); LoadedMaximum = TNumericLimits<float>::Lowest();
        int64 ValidCount = 0;
        for (int32 T=0;T<Data.Nt;++T) {
            const auto Values=Data.ReadFrame(Variable,T);
            TArray<FVector2f> Pixels; Pixels.SetNumUninitialized(Values.size());
            for (int32 I=0;I<Pixels.Num();++I) {
                const float V=Values[I]; const bool Valid=FMath::IsFinite(V);
                Pixels[I]=Valid?FVector2f(V,1.f):FVector2f(0.f,0.f);
                if (Valid) {LoadedMinimum=FMath::Min(LoadedMinimum,V);LoadedMaximum=FMath::Max(LoadedMaximum,V);++ValidCount;}
            }
            UVolumeTexture* Texture=UVolumeTexture::CreateTransient(Data.Nx,Data.Ny,Levels,PF_G32R32F);
            if (!Texture) throw std::runtime_error("Cannot allocate masked pollutant volume texture");
            Texture->NeverStream=true;Texture->SRGB=false;Texture->Filter=TF_Bilinear;
            void* Destination=Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
            FMemory::Memcpy(Destination,Pixels.GetData(),Pixels.Num()*sizeof(FVector2f));
            Texture->GetPlatformData()->Mips[0].BulkData.Unlock();Texture->UpdateResource();TimeSequenceTextures.Add(Texture);
            TimeQueries.Add((FDateTime(1970,1,1)+FTimespan::FromSeconds(Data.Times[T])).ToIso8601());
        }
        if (!ValidCount) throw std::runtime_error("Selected pollutant has no valid samples");
        // Separate material decodes (value,validity), including valid zero concentrations.
        RaymarchingBaseMaterial=LoadObject<UMaterialInterface>(nullptr,TEXT("/JxField/Materials/M_MacroNcVolume.M_MacroNcVolume"));
        if (!RaymarchingBaseMaterial) throw std::runtime_error("Run create_macro_nc_material.py in UE to create the masked NC material");
        WindMaterialInstance=nullptr;EnsureVolumeMaterialInstance();
        bHasVolumeData=true;bVolumeMode=true;GenerateProxyMesh();
        PushVolumeMaterialParams();PushAtmosphereRenderToMaterial();UpdateMacroTime(0);
        NcLoadStatus=FString::Printf(TEXT("%s: %d times, %d layers (indices 0..%d), %s; 2D grid triangulated to %dx%d; no extrapolation"),
            *VarName_Pollutant,Data.Nt,Levels,Levels-1,*LoadedVariableUnits,Data.Nx,Data.Ny);
        UE_LOG(LogJxField,Log,TEXT("%s; UTC %s .. %s; valid=%lld range=[%g,%g]"),*NcLoadStatus,*TimeQueries[0],*TimeQueries.Last(),ValidCount,LoadedMinimum,LoadedMaximum);
        return Data.Nt;
    } catch (const std::exception& Error) {
        bHasVolumeData=false;TimeSequenceTextures.Reset();MacroTimeSeconds.Reset();TimeQueries.Reset();
        if (ProcMesh) ProcMesh->SetVisibility(false);
        NcLoadStatus=UTF8_TO_TCHAR(Error.what());UE_LOG(LogJxField,Error,TEXT("Pollutant NC: %s"),*NcLoadStatus);return 0;
    }
}

int AJxWindFieldActor::LoadWindNcData()
{
    bHasWindGpuData=false; MacroTimeSeconds.Reset();TimeQueries.Reset();
    if (NiagaraComponent) NiagaraComponent->SetVisibility(false);
    try {
        const FString Path=ResolveExistingNcFile(NetCDFWindFilePath,TEXT("wind"));
        if(Path.IsEmpty())throw std::runtime_error("Wind NC file not found");
        JxMacroNc::Reader Data(MacroNcPath(Path),true);
        const auto UName=Data.Resolve(TCHAR_TO_UTF8(*VarName_U)),VName=Data.Resolve(TCHAR_TO_UTF8(*VarName_V)),WName=Data.Resolve(TCHAR_TO_UTF8(*VarName_W)),TName=Data.Resolve(TCHAR_TO_UTF8(*VarName_Temp));
        for(const auto& Name:{UName,VName,WName})if(Data.Units(Name)!="m/s"&&Data.Units(Name)!="m s-1")throw std::runtime_error("Wind components must use m/s");
        for(const auto& Name:{UName,VName,WName,TName})if(Data.Layers(Name)!=Data.Nz)throw std::runtime_error("Wind component dimensions differ");
        if(Data.Units(TName)!="degree celsius"&&Data.Units(TName)!="degC")throw std::runtime_error("Temperature must use Celsius");
        const int64 Total64=static_cast<int64>(Data.Nx)*Data.Ny*Data.Nz*Data.Nt;
        if(Total64>MAX_int32)throw std::runtime_error("Wind field exceeds supported buffer size");
        const int32 Total=Total64,FrameSize=Data.Nx*Data.Ny*Data.Nz;
        using Buffer=TResourceArray<float>;
        Buffer Lat,Lon,U,V,W,Geo,Temp;
        Lat.Append(Data.LatAxis.data(),Data.Ny);Lon.Append(Data.LonAxis.data(),Data.Nx);
        U.SetNumUninitialized(Total);V.SetNumUninitialized(Total);W.SetNumUninitialized(Total);Geo.SetNumUninitialized(Total);Temp.SetNumUninitialized(Total);
        WindSpeedMaxMs=0;double SumU=0,SumV=0,SumW=0;int64 ValidCount=0;
        for(int32 T=0;T<Data.Nt;++T) {
            const auto RU=Data.ReadFrame(UName,T),RV=Data.ReadFrame(VName,T),RW=Data.ReadFrame(WName,T),RT=Data.ReadFrame(TName,T);
            for(int32 I=0;I<FrameSize;++I) {
                const int32 D=T*FrameSize+I;
                const bool Valid=FMath::IsFinite(RU[I])&&FMath::IsFinite(RV[I])&&FMath::IsFinite(RW[I])&&FMath::IsFinite(RT[I]);
                const float Invalid=std::numeric_limits<float>::quiet_NaN();
                U[D]=Valid?RU[I]:Invalid;V[D]=Valid?RV[I]:Invalid;W[D]=Valid?RW[I]:Invalid;Temp[D]=Valid?RT[I]:Invalid;
                // BufGeo retains its legacy /1000 shader transport; value is display offset, not altitude.
                Geo[D]=(I/(Data.Nx*Data.Ny))*FMath::Max(LayerDisplaySpacingKm,0.001f)*1000.f;
                if(Valid){SumU+=RU[I];SumV+=RV[I];SumW+=RW[I];++ValidCount;WindSpeedMaxMs=FMath::Max(WindSpeedMaxMs,FMath::Sqrt(RU[I]*RU[I]+RV[I]*RV[I]));}
            }
        }
        if(!ValidCount)throw std::runtime_error("Wind field has no valid vectors");
        WindMeanUVW=FVector(SumU/ValidCount,SumV/ValidCount,SumW/ValidCount);
        if(!GpuResources)GpuResources=new FWindFieldResources();
        FlushRenderingCommands();GpuResources->Release();
        auto Upload=[](FRHICommandListImmediate& Commands,Buffer& Values,FBufferRHIRef& B,FShaderResourceViewRHIRef& S,const TCHAR* Name){
            FRHIResourceCreateInfo Info(Name,&Values);B=Commands.CreateVertexBuffer(Values.Num()*sizeof(float),BUF_ShaderResource|BUF_Static,Info);
            S=Commands.CreateShaderResourceView(B,sizeof(float),PF_R32_FLOAT);
        };
        ENQUEUE_RENDER_COMMAND(UploadMacroNc)([this,Lat=MoveTemp(Lat),Lon=MoveTemp(Lon),U=MoveTemp(U),V=MoveTemp(V),W=MoveTemp(W),Geo=MoveTemp(Geo),Temp=MoveTemp(Temp),Total,Upload](FRHICommandListImmediate& Commands)mutable{
            Upload(Commands,Lat,GpuResources->BufLat,GpuResources->SrvLat,TEXT("NcLat"));Upload(Commands,Lon,GpuResources->BufLon,GpuResources->SrvLon,TEXT("NcLon"));
            Upload(Commands,U,GpuResources->BufU,GpuResources->SrvU,TEXT("NcU"));Upload(Commands,V,GpuResources->BufV,GpuResources->SrvV,TEXT("NcV"));
            Upload(Commands,W,GpuResources->BufW,GpuResources->SrvW,TEXT("NcW"));Upload(Commands,Geo,GpuResources->BufGeo,GpuResources->SrvGeo,TEXT("NcLayerDisplay"));
            Upload(Commands,Temp,GpuResources->BufTemp,GpuResources->SrvTemp,TEXT("NcTemperature"));GpuResources->TotalCount=Total;
        });FlushRenderingCommands();
        NetCDFWindFilePath=Path;bLayerIndexCoordinates=true;LoadedVariableUnits=TEXT("m/s; T: Celsius");
        AvailableNcVariables.Reset();for(const auto& Name:Data.Variables)AvailableNcVariables.Add(UTF8_TO_TCHAR(Name.c_str()));
        WindDimensionCounts=FIntVector4(Data.Nz,Data.Ny,Data.Nx,Data.Nt);DimensionCounts=WindDimensionCounts;
        WindBoundsMin=FVector(Data.South,Data.West,0);WindBoundsMax=FVector(Data.North,Data.East,FMath::Max(Data.Nz-1,1)*FMath::Max(LayerDisplaySpacingKm,0.001f));
        DataBoundsMin=WindBoundsMin;DataBoundsMax=WindBoundsMax;VolumeHeightDataMin=0;VolumeHeightDataMax=Data.Nz-1;
        MacroTimeSeconds.Append(Data.Times.data(),Data.Nt);CurrentUnixSeconds=MacroTimeSeconds[0];
        for(double T:Data.Times)TimeQueries.Add((FDateTime(1970,1,1)+FTimespan::FromSeconds(T)).ToIso8601());
        UpdateMacroTime(0);bHasWindGpuData=true;BindWindFieldToNiagara();
        NcLoadStatus=FString::Printf(TEXT("Wind: %d UTC times; layers 0..%d (no physical height); 2D grid -> %dx%d; invalid vectors masked"),Data.Nt,Data.Nz-1,Data.Nx,Data.Ny);
        UE_LOG(LogJxField,Log,TEXT("%s; valid=%lld"),*NcLoadStatus,ValidCount);return 1;
    }catch(const std::exception& Error){bHasWindGpuData=false;MacroTimeSeconds.Reset();TimeQueries.Reset();NcLoadStatus=UTF8_TO_TCHAR(Error.what());UE_LOG(LogJxField,Error,TEXT("Wind NC: %s"),*NcLoadStatus);return 0;}
}

void AJxWindFieldActor::ToggleWindFieldVisibility()
{
	if (DataMode == EJxFieldApiDataMode::Pollutant || bVolumeMode)
	{
		const bool bVisible = ProcMesh && ProcMesh->IsVisible();
		if (ProcMesh)
		{
			ProcMesh->SetVisibility(!bVisible);
		}
		return;
	}

	if (NiagaraComponent)
	{
		const bool bIsVisible = NiagaraComponent->IsVisible();
		if (!bIsVisible)
		{
			if (ProcMesh)
			{
				ProcMesh->ClearAllMeshSections();
			}
		}
		NiagaraComponent->SetVisibility(!bIsVisible);
	}
}