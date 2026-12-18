#include "JxLocalPollutantVolumeActor.h"
#include "JxField.h"
#include "JxFieldUtils.h"
#include "JxLocalGroundRaster.h"
#include "ProceduralMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/VolumeTexture.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"
#include "HAL/FileManager.h"
#include "Serialization/BufferArchive.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
UTexture2D* FloatTexture(UObject* Owner, int32 Nx, int32 Ny, const TArray<float>& Values)
{
    UTexture2D* Texture = UTexture2D::CreateTransient(Nx, Ny, PF_R32_FLOAT);
    Texture->SRGB = false;
    Texture->NeverStream = true;
    Texture->Filter = TF_Bilinear;
    Texture->AddressX = TA_Clamp; Texture->AddressY = TA_Clamp;
    void* Destination = Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
    FMemory::Memcpy(Destination, Values.GetData(), Values.Num() * sizeof(float));
    Texture->GetPlatformData()->Mips[0].BulkData.Unlock();
    Texture->UpdateResource();
    return Texture;
}
}

AJxLocalPollutantVolumeActor::AJxLocalPollutantVolumeActor()
{
    PrimaryActorTick.bCanEverTick = true;
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("LocalCoordinates"));
    VolumeProxy = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("PollutantVolume"));
    VolumeProxy->SetupAttachment(RootComponent);
    VolumeProxy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    VolumeProxy->SetCastShadow(false);
    VolumeProxy->SetCanEverAffectNavigation(false);
    WindStrokes = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("ThreeDimensionalWind"));
    WindStrokes->SetupAttachment(RootComponent);
    WindStrokes->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    WindStrokes->SetCastShadow(false);
    WindStrokes->SetCanEverAffectNavigation(false);
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (Cube.Succeeded()) WindStrokes->SetStaticMesh(Cube.Object);
    TerrainAssetPrefixes = { TEXT("/Game/Beijing/Dixing/"), TEXT("/Game/Beijing/Shan/") };
    Status = TEXT("Load NC, then bake the UE terrain once. Terrain conformity is a display remapping.");
}

void AJxLocalPollutantVolumeActor::BeginPlay()
{
    Super::BeginPlay();
    LoadNc();
    SimulationTimeSeconds = Field.Times.IsEmpty() ? 0 : Field.Times[0];
    Playing = true;
    ResetWind(); UpdateMaterial();
    if (ShowRuntimePanel)
    {
        UJxLocalFieldPanel* Panel = CreateWidget<UJxLocalFieldPanel>(GetWorld(), UJxLocalFieldPanel::StaticClass());
        if (Panel)
        {
            Panel->FieldActor = this; Panel->AddToViewport(20); RuntimePanel = Panel;
            if (auto* Player = UGameplayStatics::GetPlayerController(this, 0))
            {
                FInputModeGameAndUI Input;
                Input.SetHideCursorDuringCapture(false);
                Input.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
                Player->SetInputMode(Input);
                Player->bShowMouseCursor = true;
            }
        }
    }
}

void AJxLocalPollutantVolumeActor::EndPlay(const EEndPlayReason::Type Reason)
{
    if (RuntimePanel) RuntimePanel->RemoveFromParent();
    RuntimePanel = nullptr;
    Super::EndPlay(Reason);
}

void AJxLocalPollutantVolumeActor::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
#if WITH_EDITOR
    // Reconstructed textures/mesh instances are derived preview state. Preserve
    // a clean map across automatic ticks, while retaining any user's dirty edits.
    UPackage* PreviewPackage = GetOutermost();
    const bool KeepPreviewClean = GetWorld() && !GetWorld()->IsGameWorld() && !PreviewPackage->IsDirty();
    ON_SCOPE_EXIT { if (KeepPreviewClean) PreviewPackage->SetDirtyFlag(false); };
#endif
    if (!AttemptedLoad) LoadNc();
    if (!Ready) return;
    if (!GetActorLocation().Equals(CachedOrigin, .01) || !GetActorRotation().IsNearlyZero() || !GetActorScale3D().Equals(FVector::OneVector))
    {
        Status = TEXT("Coordinate transform changed. Restore unit scale/zero rotation and rebake the ground.");
        VolumeProxy->SetVisibility(false); WindStrokes->SetVisibility(false); return;
    }
    if (Playing)
    {
        const double Before = SimulationTimeSeconds;
        SimulationTimeSeconds += FMath::Min(DeltaSeconds, .1f) * FMath::Clamp(PlaybackRate, .1f, 600.f);
        if (SimulationTimeSeconds > DurationSeconds)
        {
            SimulationTimeSeconds = Field.Times[0]; ResetWind();
        }
        else if (ShowWind) AdvanceWind(Before, SimulationTimeSeconds);
    }
    if (Particles.Num() != WindParticleCount) ResetWind();
    if (ShowWind && (Playing || !WindStrokes->IsVisible())) UpdateWindInstances();
    UpdateMaterial();
}

#if WITH_EDITOR
void AJxLocalPollutantVolumeActor::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
    Super::PostEditChangeProperty(Event);
    const FName Name = Event.GetPropertyName();
    if (Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, NcFilePath)) { AttemptedLoad = false; Ready = false; }
    else if (Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, SimulationTimeSeconds)) SetSimulationTime(SimulationTimeSeconds);
    else if (Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, VolumeMaterial)) { VolumeMID = nullptr; RefreshVisualization(); }
    else if (Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, WindParticleCount)) ResetWind();
    else if (Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, ShowWind)
        || Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, WindStrokeWidthMeters)
        || Name == GET_MEMBER_NAME_CHECKED(AJxLocalPollutantVolumeActor, WindTrailSeconds)) { UpdateWindInstances(); UpdateMaterial(); }
    else UpdateMaterial();
}
#endif

bool AJxLocalPollutantVolumeActor::LoadNc()
{
    AttemptedLoad = true; Ready = false; Frames.Empty();
    VolumeProxy->ClearAllMeshSections(); WindStrokes->ClearInstances();
    FString Error;
    if (!Field.LoadFromNc(FPaths::IsRelative(NcFilePath) ? FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), NcFilePath)) : NcFilePath, Error))
    {
        Status = Error; UE_LOG(LogJxField, Error, TEXT("Local field: %s"), *Error); return false;
    }
    if (Field.Nx < 2 || Field.Ny < 2 || Field.Nz < 2 || Field.Nz > 8)
    {
        Status = TEXT("The volume requires at least two X/Y samples and two to eight physical height levels."); return false;
    }
    MaximumConcentration = Field.MaxConcentration; DurationSeconds = Field.Times.Last();
    SimulationTimeSeconds = FMath::Clamp(SimulationTimeSeconds, Field.Times[0], Field.Times.Last());
    if (!VolumeMaterial) VolumeMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/JxField/Materials/M_LocalPollutantVolume.M_LocalPollutantVolume"));
    if (!WindMaterial) WindMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/JxField/Materials/M_LocalWindStroke.M_LocalWindStroke"));
    if (WindMaterial) WindStrokes->SetMaterial(0, WindMaterial);
    if (!ReadGroundCache())
    {
        Status = TEXT("NC loaded. No matching ground cache: use Bake Terrain in the Beijing01 editor viewport.");
        return true;
    }
    RefreshVisualization();
    return true;
}

FString AJxLocalPollutantVolumeActor::CacheFullPath() const
{
    return FPaths::IsRelative(GroundCachePath) ? FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), GroundCachePath)) : GroundCachePath;
}

bool AJxLocalPollutantVolumeActor::WriteGroundCache()
{
    FBufferArchive Bytes;
    uint32 Magic = 0x4A584731; int32 Version = 4;
    Bytes << Magic << Version << GroundNx << GroundNy << CachedOrigin;
    float Limits[] = {Field.X[0], Field.Y[0], Field.X.Last(), Field.Y.Last()};
    for (float& Value : Limits) Bytes << Value;
    Bytes << GroundMinCm << GroundMaxCm << GroundCoveragePercent;
    Bytes << GroundHeights << GroundMask;
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(CacheFullPath()), true);
    return FFileHelper::SaveArrayToFile(Bytes, *CacheFullPath());
}

bool AJxLocalPollutantVolumeActor::ReadGroundCache()
{
    GroundHeights.Empty(); GroundMask.Empty();
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *CacheFullPath()) || Bytes.Num() < 76) return false;
    FMemoryReader Reader(Bytes);
    uint32 Magic = 0; int32 Version = 0;
    Reader << Magic << Version << GroundNx << GroundNy << CachedOrigin;
    if (Magic != 0x4A584731 || Version != 4 || GroundNx < 2 || GroundNy < 2 || GroundNx > 8192 || GroundNy > 8192 || !GetActorLocation().Equals(CachedOrigin, .01)) return false;
    float Limits[4]; for (float& Value : Limits) Reader << Value;
    if (Limits[0] != Field.X[0] || Limits[1] != Field.Y[0] || Limits[2] != Field.X.Last() || Limits[3] != Field.Y.Last()) return false;
    Reader << GroundMinCm << GroundMaxCm << GroundCoveragePercent;
    const int32 Count = GroundNx * GroundNy;
    // Check lengths before allocating arrays from an external cache.
    for (TArray<float>* Values : {&GroundHeights, &GroundMask})
    {
        int32 Size = 0; Reader << Size;
        if (Reader.IsError() || Size != Count || Reader.TotalSize() - Reader.Tell() < int64(Size)*int64(sizeof(float))) return false;
        Values->SetNumUninitialized(Size); Reader.Serialize(Values->GetData(), int64(Size)*sizeof(float));
    }
    return !Reader.IsError() && GroundCoveragePercent > 0;
}

bool AJxLocalPollutantVolumeActor::BakeTerrain()
{
    if (Field.Nx < 2 && !LoadNc()) return false;
    if (!GetWorld() || !GetActorRotation().IsNearlyZero() || !GetActorScale3D().Equals(FVector::OneVector))
    { Status = TEXT("Ground baking requires a loaded world and unit scale/zero rotation."); return false; }
    TArray<UStaticMeshComponent*> TerrainComponents;
    for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
    {
        UStaticMeshComponent* Component = It->GetStaticMeshComponent();
        if (!Component || !Component->GetStaticMesh()) continue;
        const FString AssetPath = Component->GetStaticMesh()->GetPathName();
        bool Included = false;
        for (const FString& Prefix : TerrainAssetPrefixes) Included |= AssetPath.StartsWith(Prefix);
        if (Included) TerrainComponents.Add(Component);
    }
    if (TerrainComponents.IsEmpty()) { Status = TEXT("No terrain meshes match Terrain Asset Prefixes."); return false; }
    CachedOrigin = GetActorLocation();
    GroundNx = FMath::Clamp(FMath::CeilToInt((Field.X.Last()-Field.X[0])/FMath::Max(5.f,GroundSpacingMeters))+1,2,8192);
    GroundNy = FMath::Clamp(FMath::CeilToInt((Field.Y.Last()-Field.Y[0])/FMath::Max(5.f,GroundSpacingMeters))+1,2,8192);
    // Use original source triangles, with render LOD0 only as a fallback.
    // A one-shot Nanite scene-depth capture can
    // return different coarse heights while its pages are still streaming.
    JxLocalGround::FRasterResult Ground;
    FString Error;
    if (!JxLocalGround::RasterizeTerrain(TerrainComponents, CachedOrigin,
        FVector4(Field.X[0], Field.Y[0], Field.X.Last(), Field.Y.Last()), GroundNx, GroundNy, Ground, Error))
    { Status = Error; return false; }
    GroundHeights = MoveTemp(Ground.Heights); GroundMask = MoveTemp(Ground.Mask);
    GroundMinCm = Ground.MinWorldZCm; GroundMaxCm = Ground.MaxWorldZCm;
    GroundCoveragePercent = Ground.CoveragePercent;
    if (!WriteGroundCache()) { Status=TEXT("Could not save terrain cache."); return false; }
    RefreshVisualization();
    UE_LOG(LogJxField, Display, TEXT("Local ground baked: %d x %d, coverage %.2f%%, height %.3f..%.3f cm"),GroundNx,GroundNy,GroundCoveragePercent,GroundMinCm,GroundMaxCm);
    return true;
}

bool AJxLocalPollutantVolumeActor::GroundAt(double X, double Y, float& WorldZ) const
{
    if (GroundHeights.IsEmpty() || X<Field.X[0] || X>Field.X.Last() || Y<Field.Y[0] || Y>Field.Y.Last()) return false;
    const double Fx=(X-Field.X[0])/(Field.X.Last()-Field.X[0])*(GroundNx-1);
    const double Fy=(Y-Field.Y[0])/(Field.Y.Last()-Field.Y[0])*(GroundNy-1);
    const int32 Ix=FMath::Min(FMath::FloorToInt(Fx),GroundNx-2), Iy=FMath::Min(FMath::FloorToInt(Fy),GroundNy-2);
    const int32 I=Iy*GroundNx+Ix;
    if (GroundMask[I]<.5 || GroundMask[I+1]<.5 || GroundMask[I+GroundNx]<.5 || GroundMask[I+GroundNx+1]<.5) return false;
    WorldZ=FMath::Lerp(FMath::Lerp(GroundHeights[I],GroundHeights[I+1],Fx-Ix),FMath::Lerp(GroundHeights[I+GroundNx],GroundHeights[I+GroundNx+1],Fx-Ix),Fy-Iy);
    return true;
}

FVector AJxLocalPollutantVolumeActor::DisplayPosition(const FVector& Position, bool& Valid) const
{
    float SourceGround=0, TargetGround=0;
    Valid=Field.SampleTerrain(Position.X,Position.Y,SourceGround) && GroundAt(Position.X,Position.Y,TargetGround);
    return FVector(CachedOrigin.X+Position.X*100,CachedOrigin.Y+Position.Y*100,TargetGround+(Position.Z-SourceGround)*100);
}

void AJxLocalPollutantVolumeActor::CreateGroundTextures()
{
    GroundTexture=FloatTexture(this,GroundNx,GroundNy,GroundHeights);
    GroundMaskTexture=FloatTexture(this,GroundNx,GroundNy,GroundMask);
}

void AJxLocalPollutantVolumeActor::CreateProxy()
{
    const FVector Min(Field.X[0]*100,Field.Y[0]*100,GroundMinCm-CachedOrigin.Z+Field.Z[0]*100);
    const FVector Max(Field.X.Last()*100,Field.Y.Last()*100,GroundMaxCm-CachedOrigin.Z+Field.Z.Last()*100);
    TArray<FVector> P={{Min.X,Min.Y,Min.Z},{Max.X,Min.Y,Min.Z},{Max.X,Max.Y,Min.Z},{Min.X,Max.Y,Min.Z},
        {Min.X,Min.Y,Max.Z},{Max.X,Min.Y,Max.Z},{Max.X,Max.Y,Max.Z},{Min.X,Max.Y,Max.Z}};
    TArray<int32> Indices={0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,1,2,6,1,6,5,2,3,7,2,7,6,3,0,4,3,4,7};
    // UE front faces use clockwise winding (see GenerateBoxMesh). The list
    // above is mathematical CCW outward; reverse it so TwoSidedSign identifies
    // the exit faces correctly, including when the camera is inside the volume.
    for (int32 I=0; I<Indices.Num(); I+=3) Swap(Indices[I+1],Indices[I+2]);
    VolumeProxy->ClearAllMeshSections();
    VolumeProxy->CreateMeshSection_LinearColor(0,P,Indices,TArray<FVector>(),TArray<FVector2D>(),TArray<FLinearColor>(),TArray<FProcMeshTangent>(),false);
    VolumeProxy->SetMaterial(0,VolumeMID);
}

void AJxLocalPollutantVolumeActor::RefreshVisualization()
{
    if (Field.Nx<2 || GroundHeights.IsEmpty()) return;
    if (!VolumeMaterial) VolumeMaterial=LoadObject<UMaterialInterface>(nullptr,TEXT("/JxField/Materials/M_LocalPollutantVolume.M_LocalPollutantVolume"));
    if (!VolumeMaterial) { Status=TEXT("Create M_LocalPollutantVolume before loading the visualization."); return; }
    VolumeMID=UMaterialInstanceDynamic::Create(VolumeMaterial,this);
    Frames.Empty();
    const int32 FrameSize=Field.Nx*Field.Ny*Field.Nz;
    for (int32 I=0; I<Field.Nt; ++I) Frames.Add(FJxFieldUtils::CreateR32VolumeTexture(Field.Nx,Field.Ny,Field.Nz,Field.Concentration.GetData()+I*FrameSize,NAME_None));
    CreateGroundTextures(); CreateProxy();
    Ready=true;
    Status=FString::Printf(TEXT("NC %d x %d x %d, %d times; UE ground coverage %.2f%%. Terrain-conforming display remapping."),Field.Nx,Field.Ny,Field.Nz,Field.Nt,GroundCoveragePercent);
    ResetWind(); UpdateMaterial(); ProbeConcentration();
}

void AJxLocalPollutantVolumeActor::UpdateMaterial()
{
    if (!Ready || !VolumeMID || Frames.IsEmpty()) return;
    VolumeProxy->SetVisibility(ShowSmoke); WindStrokes->SetVisibility(ShowWind);
    int32 A,B; float Weight; Field.TimeBracket(SimulationTimeSeconds,A,B,Weight);
    VolumeMID->SetTextureParameterValue(TEXT("Scalar0"),Frames[A]); VolumeMID->SetTextureParameterValue(TEXT("Scalar1"),Frames[B]);
    VolumeMID->SetTextureParameterValue(TEXT("TerrainMap"),GroundTexture); VolumeMID->SetTextureParameterValue(TEXT("GroundMask"),GroundMaskTexture);
    VolumeMID->SetVectorParameterValue(TEXT("BoundsXY"),FLinearColor(Field.X[0],Field.Y[0],Field.X.Last(),Field.Y.Last()));
    VolumeMID->SetVectorParameterValue(TEXT("GroundGridSize"),FLinearColor(GroundNx,GroundNy,0,0));
    VolumeMID->SetVectorParameterValue(TEXT("GridSize"),FLinearColor(Field.Nx,Field.Ny,Field.Nz,0));
    float Levels[8]; for(int32 I=0;I<8;++I) Levels[I]=Field.Z[FMath::Min(I,Field.Nz-1)];
    VolumeMID->SetVectorParameterValue(TEXT("Levels0"),FLinearColor(Levels[0],Levels[1],Levels[2],Levels[3]));
    VolumeMID->SetVectorParameterValue(TEXT("Levels1"),FLinearColor(Levels[4],Levels[5],Levels[6],Levels[7]));
    VolumeMID->SetVectorParameterValue(TEXT("OriginCm"),FLinearColor(CachedOrigin.X,CachedOrigin.Y,CachedOrigin.Z,0));
    VolumeMID->SetVectorParameterValue(TEXT("BoxMin"),FLinearColor(Field.X[0],Field.Y[0],(GroundMinCm-CachedOrigin.Z)*.01+Field.Z[0],0));
    VolumeMID->SetVectorParameterValue(TEXT("BoxMax"),FLinearColor(Field.X.Last(),Field.Y.Last(),(GroundMaxCm-CachedOrigin.Z)*.01+Field.Z.Last(),0));
    VolumeMID->SetScalarParameterValue(TEXT("TimeAlpha"),Weight);
    VolumeMID->SetScalarParameterValue(TEXT("Background"),BackgroundConcentration);
    const float Excess=FMath::Max(.05f,Field.MaxConcentration-BackgroundConcentration);
    VolumeMID->SetScalarParameterValue(TEXT("MaxExcess"),Excess);
    VolumeMID->SetScalarParameterValue(TEXT("DensityCoefficient"),-FMath::Loge(1-FMath::Clamp(PeakOpacityPerKilometre,.01f,.99f))/(1000*Excess));
    VolumeMID->SetScalarParameterValue(TEXT("Style"),DisplayStyle==EJxLocalSmokeStyle::Smoke?0:1);
    VolumeMID->SetScalarParameterValue(TEXT("MinAGL"),Field.Z[0]); VolumeMID->SetScalarParameterValue(TEXT("MaxAGL"),Field.Z.Last());
    VolumeMID->SetScalarParameterValue(TEXT("StepMeters"),FMath::Max(5.f,RayStepMeters));
    VolumeMID->SetScalarParameterValue(TEXT("MaxSteps"),FMath::Clamp(MaximumRaySteps,128,4096));
    LastPresentedTime=SimulationTimeSeconds;
}

void AJxLocalPollutantVolumeActor::TogglePlayback() { Playing=!Playing; }
void AJxLocalPollutantVolumeActor::SetSimulationTime(float Seconds)
{
    if (Field.Times.IsEmpty()) return;
    SimulationTimeSeconds=FMath::Clamp(Seconds,Field.Times[0],Field.Times.Last()); ResetWind(); UpdateMaterial(); ProbeConcentration();
}

FJxLocalFieldSample AJxLocalPollutantVolumeActor::SampleWorldPosition(FVector WorldPosition) const
{
    FJxLocalFieldSample Result;
    if (!Ready) return Result;
    const double X=(WorldPosition.X-CachedOrigin.X)*.01,Y=(WorldPosition.Y-CachedOrigin.Y)*.01;
    float Ground=0, OriginalGround=0;
    if (!GroundAt(X,Y,Ground) || !Field.SampleTerrain(X,Y,OriginalGround)) return Result;
    Result.HeightAboveGroundMeters=(WorldPosition.Z-Ground)*.01;
    // Ground textures/caches retain float32 cm. A caller using double precision
    // bilinear ground can differ by micrometres at an exact support boundary.
    if (FMath::Abs(Result.HeightAboveGroundMeters-Field.Z[0])<1.e-4f) Result.HeightAboveGroundMeters=Field.Z[0];
    if (FMath::Abs(Result.HeightAboveGroundMeters-Field.Z.Last())<1.e-4f) Result.HeightAboveGroundMeters=Field.Z.Last();
    Result.DataPositionMeters=FVector(X,Y,OriginalGround+Result.HeightAboveGroundMeters);
    Result.Valid=Field.Sample(Result.DataPositionMeters,SimulationTimeSeconds,Result.ConcentrationUgM3,Result.VelocityMetersPerSecond);
    return Result;
}

void AJxLocalPollutantVolumeActor::ProbeConcentration()
{
    float Ground=0;
    if (!GroundAt(ProbePositionXYAndAGLMeters.X,ProbePositionXYAndAGLMeters.Y,Ground)) { ProbeResult=TEXT("No valid UE terrain at probe position."); return; }
    const auto Result=SampleWorldPosition(FVector(CachedOrigin.X+ProbePositionXYAndAGLMeters.X*100,CachedOrigin.Y+ProbePositionXYAndAGLMeters.Y*100,Ground+ProbePositionXYAndAGLMeters.Z*100));
    ProbeResult=Result.Valid?FString::Printf(TEXT("t=%.1f s; AGL=%.2f m; PM2.5=%.6f ug/m3; U=(%.6f, %.6f, %.6f) m/s"),SimulationTimeSeconds,Result.HeightAboveGroundMeters,Result.ConcentrationUgM3,Result.VelocityMetersPerSecond.X,Result.VelocityMetersPerSecond.Y,Result.VelocityMetersPerSecond.Z):TEXT("Probe outside NC support.");
}

FString AJxLocalPollutantVolumeActor::GetDiagnostics() const
{
    TSharedRef<FJsonObject> Root=MakeShared<FJsonObject>();
    Root->SetBoolField(TEXT("ready"),Ready); Root->SetStringField(TEXT("status"),Status);
    Root->SetStringField(TEXT("input_signature"),Field.InputSignature);
    Root->SetNumberField(TEXT("time_seconds"),SimulationTimeSeconds); Root->SetNumberField(TEXT("duration_seconds"),DurationSeconds);
    Root->SetNumberField(TEXT("max_concentration"),MaximumConcentration); Root->SetNumberField(TEXT("ground_coverage_percent"),GroundCoveragePercent);
    Root->SetNumberField(TEXT("ground_nx"),GroundNx);Root->SetNumberField(TEXT("ground_ny"),GroundNy);
    Root->SetNumberField(TEXT("ground_min_cm"),GroundMinCm); Root->SetNumberField(TEXT("ground_max_cm"),GroundMaxCm);
    Root->SetNumberField(TEXT("wind_instances"),WindStrokes->GetInstanceCount());
    Root->SetStringField(TEXT("probe"),ProbeResult);
    FString Text; const TSharedRef<TJsonWriter<>> Writer=TJsonWriterFactory<>::Create(&Text); FJsonSerializer::Serialize(Root,Writer); return Text;
}
