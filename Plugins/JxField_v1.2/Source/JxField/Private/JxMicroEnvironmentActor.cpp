#include "JxMicroEnvironmentActor.h"
#include "JxLocalPollutantVolumeActor.h"
#include "EngineUtils.h"
#include "UObject/UnrealType.h"
#include "UObject/StructOnScope.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "SunPosition.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Engine/Texture2D.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/VolumetricCloudComponent.h"
#if WITH_EDITOR
#include "UObject/Script.h"
#endif

namespace JxEnvironment
{
FString Key(FString Text){Text=Text.ToLower();Text.ReplaceInline(TEXT(" "),TEXT(""));Text.ReplaceInline(TEXT("_"),TEXT(""));return Text;}
FProperty* Property(UObject* Object,const TCHAR* Name)
{
    if(!IsValid(Object))return nullptr;
    const FString Wanted=Key(Name);
    for(TFieldIterator<FProperty> P(Object->GetClass());P;++P)if(Key(P->GetName())==Wanted)return *P;
    return nullptr;
}
bool Number(UObject* Object,const TCHAR* Name,double Value)
{
    if(!FMath::IsFinite(Value))return false;
    FNumericProperty* P=CastField<FNumericProperty>(Property(Object,Name));if(!P)return false;
    void* Ptr=P->ContainerPtrToValuePtr<void>(Object);
    if(P->IsFloatingPoint())P->SetFloatingPointPropertyValue(Ptr,Value);else P->SetIntPropertyValue(Ptr,static_cast<int64>(Value));return true;
}
double NumberValue(UObject* Object,const TCHAR* Name)
{
    auto* P=CastField<FNumericProperty>(Property(Object,Name));if(!P)return -1;
    const void* Ptr=P->ContainerPtrToValuePtr<void>(Object);
    return P->IsFloatingPoint()?P->GetFloatingPointPropertyValue(Ptr):static_cast<double>(P->GetSignedIntPropertyValue(Ptr));
}
bool Boolean(UObject* Object,const TCHAR* Name,bool Value)
{
    auto* P=CastField<FBoolProperty>(Property(Object,Name));if(!P)return false;P->SetPropertyValue_InContainer(Object,Value);return true;
}
UObject* ObjectValue(UObject* Object,const TCHAR* Name)
{
    auto* P=CastField<FObjectPropertyBase>(Property(Object,Name));return P?P->GetObjectPropertyValue_InContainer(Object):nullptr;
}
bool ObjectReference(UObject* Object,const TCHAR* Name,UObject* Value)
{
    auto* P=CastField<FObjectPropertyBase>(Property(Object,Name));if(!P||(Value&&!Value->IsA(P->PropertyClass)))return false;
    P->SetObjectPropertyValue_InContainer(Object,Value);return true;
}
bool Vector(UObject* Object,const TCHAR* Name,const FVector& Value)
{
    auto* P=CastField<FStructProperty>(Property(Object,Name));if(!P||P->Struct!=TBaseStructure<FVector>::Get())return false;
    *P->ContainerPtrToValuePtr<FVector>(Object)=Value;return true;
}
UFunction* Function(UObject* Object,const TCHAR* Name)
{
    if(!IsValid(Object))return nullptr;
    for(TFieldIterator<UFunction> F(Object->GetClass());F;++F)if(Key(F->GetName())==Key(Name))return *F;
    return nullptr;
}
// FStructOnScope initializes every typed parameter; only inspected, nonlatent UDS/UDW functions are called.
bool Call(UObject* Object,const TCHAR* Name,TFunctionRef<void(UFunction*,void*)> Fill)
{
    UFunction* F=Function(Object,Name);if(!F)return false;
    FStructOnScope Args(F);Fill(F,Args.GetStructMemory());
#if WITH_EDITOR
    FEditorScriptExecutionGuard Guard;
#endif
    Object->ProcessEvent(F,Args.GetStructMemory());return true;
}
bool Call(UObject* Object,const TCHAR* Name)
{
    UFunction* F=Function(Object,Name);if(!F||F->NumParms)return false;
    return Call(Object,Name,[](UFunction*,void*){});
}
void Argument(UFunction* F,void* Memory,const TCHAR* Name,double Value)
{
    for(TFieldIterator<FProperty> P(F);P&&P->HasAnyPropertyFlags(CPF_Parm);++P)if(Key(P->GetName())==Key(Name)){
        void* Ptr=P->ContainerPtrToValuePtr<void>(Memory);
        if(auto* N=CastField<FNumericProperty>(*P)){if(N->IsFloatingPoint())N->SetFloatingPointPropertyValue(Ptr,Value);else N->SetIntPropertyValue(Ptr,static_cast<int64>(Value));}
        else if(auto* B=CastField<FBoolProperty>(*P))B->SetPropertyValue(Ptr,Value!=0);
    }
}
}

AJxMicroEnvironmentActor::AJxMicroEnvironmentActor()
{
    PrimaryActorTick.bCanEverTick=true;PrimaryActorTick.TickGroup=TG_PostUpdateWork;
    RootComponent=CreateDefaultSubobject<USceneComponent>(TEXT("EnvironmentRoot"));
}
void AJxMicroEnvironmentActor::BeginPlay(){Super::BeginPlay();ApplyEnvironment();}
void AJxMicroEnvironmentActor::Tick(float Delta)
{
    Super::Tick(Delta);UpdateAccumulator+=Delta;
    if(UpdateAccumulator>=.1){UpdateAccumulator=0;ApplyEnvironment();}
    // UDS updates its cached component values on tick. Apply our explicit fog/scattering last.
    if(IsValid(SkyActor))ApplyComponents();
}
#if WITH_EDITOR
void AJxMicroEnvironmentActor::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
    Super::PostEditChangeProperty(Event);
    if(Event.GetPropertyName()==GET_MEMBER_NAME_CHECKED(AJxMicroEnvironmentActor,Preset))SetPreset(Preset);else ApplyEnvironment();
}
#endif
bool AJxMicroEnvironmentActor::ResolveBindings()
{
    if(!GetWorld())return false;
    if(!IsValid(SkyActor)||!IsValid(WeatherActor)||!IsValid(DataClock))
    for(TActorIterator<AActor> It(GetWorld());It;++It){
        if(!IsValid(SkyActor)&&It->GetClass()->GetName()==TEXT("Ultra_Dynamic_Sky_C"))SkyActor=*It;
        if(!IsValid(WeatherActor)&&It->GetClass()->GetName()==TEXT("Ultra_Dynamic_Weather_C"))WeatherActor=*It;
        if(!IsValid(DataClock))if(auto* Data=Cast<AJxLocalPollutantVolumeActor>(*It))DataClock=Data;
    }
    if(!IsValid(SkyActor)||!IsValid(WeatherActor)){Status=TEXT("请绑定 Ultra Dynamic Sky 与 Ultra Dynamic Weather 场景对象。");return false;}
    AddTickPrerequisiteActor(SkyActor);AddTickPrerequisiteActor(WeatherActor);
    return true;
}
bool AJxMicroEnvironmentActor::ResolveDateTime()
{
    if(!FMath::IsFinite(Latitude)||!FMath::IsFinite(Longitude)||!FMath::IsFinite(UtcOffsetHours)||Latitude < -89||Latitude > 89||Longitude < -180||Longitude >180||UtcOffsetHours < -12||UtcOffsetHours >14){Status=TEXT("经纬度或 UTC 时区偏移无效。");return false;}
    EffectiveLocalDateTime=ManualLocalDateTime;
    if(SyncToDataTime){
        if(!IsValid(DataClock)||!FMath::IsFinite(DataClock->SimulationTimeSeconds)){Status=TEXT("同步已开启，但没有有效的微观数据时钟。");return false;}
        // The supplied NC time is seconds since simulation start. Read only; never seek or change NC playback.
        const FDateTime Start=HasAbsoluteDataStart?AbsoluteDataStartUtc+FTimespan::FromHours(UtcOffsetHours):ReferenceLocalStart;
        const double Seconds=DataClock->SimulationTimeSeconds;
        if(Seconds<0||Seconds>3155760000.0||Start.GetYear()>9898){Status=TEXT("数据时间或参考日期超出环境时间支持范围。");return false;}
        EffectiveLocalDateTime=Start+FTimespan::FromSeconds(Seconds);
    }
    if(EffectiveLocalDateTime.GetYear()<1900||EffectiveLocalDateTime.GetYear()>2100){Status=TEXT("太阳计算支持的环境日期范围为 1900～2100 年。");return false;}
    FSunPositionData Sun;
    USunPositionFunctionLibrary::GetSunPosition(Latitude,Longitude,UtcOffsetHours,false,
        EffectiveLocalDateTime.GetYear(),EffectiveLocalDateTime.GetMonth(),EffectiveLocalDateTime.GetDay(),
        EffectiveLocalDateTime.GetHour(),EffectiveLocalDateTime.GetMinute(),EffectiveLocalDateTime.GetSecond(),Sun);
    // Epic encodes elevation with a +180 degree light-rotation offset.
    SolarElevationDegrees=Sun.CorrectedElevation-180.f;SolarAzimuthDegrees=Sun.Azimuth;
    return FMath::IsFinite(SolarElevationDegrees)&&FMath::IsFinite(SolarAzimuthDegrees);
}
void AJxMicroEnvironmentActor::SetPreset(EJxEnvironmentPreset Value)
{
    Preset=Value;LastPreset=static_cast<int32>(Value);VolumetricClouds=true;
    Precipitation=Value==EJxEnvironmentPreset::Rain||Value==EJxEnvironmentPreset::Snow;
    PrecipitationType=Value==EJxEnvironmentPreset::Snow?EJxEnvironmentPrecipitation::Snow:EJxEnvironmentPrecipitation::Rain;
    const bool Wet=Precipitation;
    CloudCoverage=Wet?.95f:(Value==EJxEnvironmentPreset::Night?.25f:.35f);
    PrecipitationIntensity=Value==EJxEnvironmentPreset::Snow?.65f:.75f;
    AmbientLightScale=Value==EJxEnvironmentPreset::Night?.25f:(Wet?.65f:1.f);
    GroundFogDensity=Wet?.04f:.012f;FogHeightFalloff=.2f;RayleighScale=1;MieScale=Wet?1.8f:1;MieAnisotropy=.8f;
    const FDateTime Date=ManualLocalDateTime.GetDate();
    ManualLocalDateTime=Date+FTimespan::FromHours(Value==EJxEnvironmentPreset::Night?0:12);
    ApplyEnvironment();
}
void AJxMicroEnvironmentActor::DayPreset(){SetPreset(EJxEnvironmentPreset::Day);}
void AJxMicroEnvironmentActor::NightPreset(){SetPreset(EJxEnvironmentPreset::Night);}
void AJxMicroEnvironmentActor::RainPreset(){SetPreset(EJxEnvironmentPreset::Rain);}
void AJxMicroEnvironmentActor::SnowPreset(){SetPreset(EJxEnvironmentPreset::Snow);}

bool AJxMicroEnvironmentActor::ApplySkyAndWeather()
{
    using namespace JxEnvironment;
    bool Good=true;
    const double Coverage=FMath::Clamp(CloudCoverage,0.f,1.f)*10;
    const double Strength=Precipitation?FMath::Clamp(PrecipitationIntensity,0.f,1.f)*10:0;
    const FString WeatherSignature=FString::Printf(TEXT("%p/%p/%g/%g/%d/%d"),WeatherActor.Get(),SkyActor.Get(),Coverage,Strength,static_cast<int32>(PrecipitationType),Precipitation?1:0);
    if(WeatherSignature!=LastWeatherSignature){
        Good&=ObjectReference(WeatherActor,TEXT("UltraDynamicSky"),SkyActor);
        Good&=ObjectReference(WeatherActor,TEXT("Weather"),nullptr);
        Good&=Number(WeatherActor,TEXT("Cloud Coverage"),Coverage);
        Good&=Number(WeatherActor,TEXT("Rain"),PrecipitationType==EJxEnvironmentPrecipitation::Rain?Strength:0);
        Good&=Number(WeatherActor,TEXT("Snow"),PrecipitationType==EJxEnvironmentPrecipitation::Snow?Strength:0);
        Good&=Number(WeatherActor,TEXT("Fog"),0); // Explicit height fog below owns its concentration.
        for(const TCHAR* Name:{TEXT("Cloud Coverage - Manual Override"),TEXT("Rain - Manual Override"),TEXT("Snow - Manual Override"),TEXT("Fog - Manual Override")})Good&=Boolean(WeatherActor,Name,true);
        Good&=Boolean(WeatherActor,TEXT("Enable Rain Particles"),Precipitation&&PrecipitationType==EJxEnvironmentPrecipitation::Rain);
        Good&=Boolean(WeatherActor,TEXT("Enable Snow Particles"),Precipitation&&PrecipitationType==EJxEnvironmentPrecipitation::Snow);
        if(!ObjectValue(WeatherActor,TEXT("Manual Weather State")))Call(WeatherActor,TEXT("Construct All Weather State Objects"));
        Good&=Call(WeatherActor,TEXT("Make Manual State"));
        Good&=Call(WeatherActor,TEXT("Update Current Global And Local Weather State"));
        Call(WeatherActor,TEXT("Set All Update Checks"),[](UFunction* F,void* P){Argument(F,P,TEXT("On"),1);});
        Good&=Call(WeatherActor,TEXT("Update Active Variables"));
        // Runtime enable/type changes also require UDW's static resource initialization.
        // Otherwise a newly created snow component has no Niagara system assigned.
        Good&=Call(WeatherActor,TEXT("Static Properties - Rain"));
        Good&=Call(WeatherActor,TEXT("Static Properties - Snow"));
        if(Strength>0){
            const bool Snow=PrecipitationType==EJxEnvironmentPrecipitation::Snow;
            auto* Particles=Cast<UNiagaraComponent>(ObjectValue(WeatherActor,Snow?TEXT("Snow Particles"):TEXT("Rain Particles")));
            // A type first enabled after BeginPlay can be constructed before its soft asset is loaded.
            // Resolve the configured resource and let UDW initialize its parameters before activation.
            if(Particles&&!Particles->GetAsset()){
                auto* AssetProperty=CastField<FSoftObjectProperty>(Property(WeatherActor,Snow?TEXT("Snow Particle Niagara System"):TEXT("Rain Particle Niagara System")));
                auto* System=AssetProperty?Cast<UNiagaraSystem>(AssetProperty->GetPropertyValue_InContainer(WeatherActor).LoadSynchronous()):nullptr;
                if(System){
                    Particles->SetAsset(System);
                    Call(WeatherActor,Snow?TEXT("Static Properties - Snow"):TEXT("Static Properties - Rain"));
                    Call(WeatherActor,Snow?TEXT("Update Active Snow Parameters"):TEXT("Update Active Rain Parameters"));
                    Particles->Activate(true);
                }else Good=false;
            }
        }
        if(Good)LastWeatherSignature=WeatherSignature;
    }

    Good&=Number(SkyActor,TEXT("Cloud Coverage"),Coverage);
    Good&=Number(SkyActor,TEXT("Bottom Altitude"),FMath::Clamp(CloudBaseMeters,100.f,20000.f)/1000.0);
    Good&=Number(SkyActor,TEXT("Sky Light Intensity"),FMath::Clamp(AmbientLightScale,0.f,10.f));
    Good&=Number(SkyActor,TEXT("Base Fog Density"),FMath::Clamp(GroundFogDensity,0.f,1.f));
    Number(SkyActor,TEXT("Foggy Density Contribution"),0);Number(SkyActor,TEXT("Cloudy Density Contribution"),0);Number(SkyActor,TEXT("Dust Density Contribution"),0);
    Number(SkyActor,TEXT("Base Height Fog Falloff"),FMath::Clamp(FogHeightFalloff,.001f,2.f));
    Boolean(SkyActor,TEXT("Control Sky Atmosphere Settings"),false); // Prevent the sky cache from undoing explicit scattering controls.
    Good&=Boolean(SkyActor,TEXT("Animate Time of Day"),false);
    Good&=Boolean(SkyActor,TEXT("Use System Time"),false);
    Boolean(SkyActor,TEXT("Apply Daylight Savings Time"),false);
    Boolean(SkyActor,TEXT("Use Sky Mode Scalability Map"),false);
    Good&=Boolean(SkyActor,TEXT("Manually Position Sun Target"),true);
    Boolean(SkyActor,TEXT("Simulate Real Sun"),true);
    Number(SkyActor,TEXT("Latitude"),Latitude);Number(SkyActor,TEXT("Longitude"),Longitude);Number(SkyActor,TEXT("Time Zone"),UtcOffsetHours);Number(SkyActor,TEXT("North Yaw"),NorthYawDegrees);
    Good&=Number(SkyActor,TEXT("Year"),EffectiveLocalDateTime.GetYear());Good&=Number(SkyActor,TEXT("Month"),EffectiveLocalDateTime.GetMonth());Good&=Number(SkyActor,TEXT("Day"),EffectiveLocalDateTime.GetDay());
    // UDS encodes a day as 0..2400 (fractional hours * 100), not 0..1440 minutes.
    const double SkyTime=EffectiveLocalDateTime.GetTimeOfDay().GetTotalHours()*100.0;
    Good&=Number(SkyActor,TEXT("Time of Day"),SkyTime);
    const double Elev=FMath::DegreesToRadians(SolarElevationDegrees),Az=FMath::DegreesToRadians(SolarAzimuthDegrees+NorthYawDegrees);
    const FVector SunVector(FMath::Cos(Elev)*FMath::Cos(Az),FMath::Cos(Elev)*FMath::Sin(Az),FMath::Sin(Elev));
    // UDS manual Sun Target is a vector in actor-local coordinates, not a physical distance.
    Good&=Vector(SkyActor,TEXT("Sun Target"),SkyActor->GetActorTransform().InverseTransformVectorNoScale(SunVector)*10000);
    if(LastCloudMode!=static_cast<int32>(VolumetricClouds)){
        Good&=Call(SkyActor,TEXT("Change Sky Mode at Runtime"),[&](UFunction* F,void* P){Argument(F,P,TEXT("New Sky Mode"),VolumetricClouds?0:3);});
        LastCloudMode=VolumetricClouds;
    }
    // Shape is independent of user coverage, cloud base, weather and the data clock.
    const FString ShapeSignature=FString::Printf(TEXT("%p/%d/%d"),SkyActor.Get(),static_cast<int32>(CloudType),VolumetricClouds?1:0);
    if(ShapeSignature!=LastCloudShapeSignature){
        struct FShape
        {
            float Height, Erosion, Noise, TextureScale;
            float Detail, Distortion, MipLevel;
            bool TwoLayers;
            float UpperCoverage, UpperExtinction, LayerSeparation;
            const TCHAR* Texture;
        };
        // A thicker, detailed primary layer and a low-extinction secondary layer
        // provide different cloud scales without replacing the user's coverage or cloud base.
        const FShape Shapes[]={
            {1.45f,1.5f,.8f,1.f, .28f,.3f,2.f, true,.65f,.035f,.8f,
                TEXT("/Game/UltraDynamicSky/Textures/Clouds/clouds_diverse.clouds_diverse")},
            {.18f,.22f,.65f,1.8f, .12f,.14f,2.4f, false,1.f,.025f,0.f,
                TEXT("/Game/UltraDynamicSky/Textures/Clouds/clouds_voronoi_smooth.clouds_voronoi_smooth")},
            {.65f,1.f,1.15f,.85f, .25f,.28f,2.f, true,.5f,.025f,.6f,
                TEXT("/Game/UltraDynamicSky/Textures/Clouds/clouds_diverse.clouds_diverse")}
        };
        const FShape& Shape=Shapes[FMath::Clamp(static_cast<int32>(CloudType),0,2)];
        auto* Texture=LoadObject<UTexture2D>(nullptr,Shape.Texture);
        bool ShapeGood=Texture&&ObjectReference(SkyActor,TEXT("Volumetric Cloud Formation Texture"),Texture);
        ShapeGood&=Number(SkyActor,TEXT("Layer Height Scale"),Shape.Height);
        ShapeGood&=Number(SkyActor,TEXT("3D Erosion Intensity"),Shape.Erosion);
        ShapeGood&=Number(SkyActor,TEXT("3D Noise Scale"),Shape.Noise);
        ShapeGood&=Number(SkyActor,TEXT("Cloud Formation Texture Scale"),Shape.TextureScale);
        ShapeGood&=Number(SkyActor,TEXT("High Frequency Noise Amount"),Shape.Detail);
        ShapeGood&=Number(SkyActor,TEXT("Distort High Frequency Noise"),Shape.Distortion);
        ShapeGood&=Number(SkyActor,TEXT("Cloud Formation Texture Mip Level"),Shape.MipLevel);
        ShapeGood&=Boolean(SkyActor,TEXT("Two Layers"),VolumetricClouds&&Shape.TwoLayers);
        ShapeGood&=Number(SkyActor,TEXT("Layer 2 Coverage Scale"),Shape.UpperCoverage);
        ShapeGood&=Number(SkyActor,TEXT("Layer 2 Extinction Scale"),Shape.UpperExtinction);
        ShapeGood&=Number(SkyActor,TEXT("Distance Between Layers"),Shape.LayerSeparation);
        ShapeGood&=Number(SkyActor,TEXT("Layer 2 Mip Offset"),1);
        ShapeGood&=Number(SkyActor,TEXT("Cloud Wisps Opacity (Clear)"),VolumetricClouds?.24:0);
        ShapeGood&=Number(SkyActor,TEXT("Cloud Wisps Opacity (Cloudy)"),VolumetricClouds?.38:0);
        ShapeGood&=Call(SkyActor,TEXT("Static Properties - Volumetric Clouds"));
        if(ShapeGood)LastCloudShapeSignature=ShapeSignature;
        Good&=ShapeGood;
    }
    Call(SkyActor,TEXT("Cache Sun and Moon Orientation"));
    if(!GetWorld()->IsGameWorld())Good&=Call(SkyActor,TEXT("Editor Instant Update Active Properties"));
    else Good&=Call(SkyActor,TEXT("Update Active Variables"));
    return Good;
}
void AJxMicroEnvironmentActor::ApplyComponents()
{
    if(!IsValid(SkyActor))return;
    TInlineComponentArray<UActorComponent*> Components(SkyActor);
    for(UActorComponent* Component:Components){
        if(auto* C=Cast<UVolumetricCloudComponent>(Component)){C->SetVisibility(VolumetricClouds);C->SetLayerBottomAltitude(FMath::Clamp(CloudBaseMeters,100.f,20000.f)/1000.f);}
        if(auto* Fog=Cast<UExponentialHeightFogComponent>(Component)){Fog->SetFogDensity(FMath::Clamp(GroundFogDensity,0.f,1.f));Fog->SetFogHeightFalloff(FMath::Clamp(FogHeightFalloff,.001f,2.f));}
        if(auto* Atmo=Cast<USkyAtmosphereComponent>(Component)){// UDS uses normalized scattering colors; these scales are inverse-km coefficients, not unit multipliers.
            Atmo->SetRayleighScatteringScale(.0331f*FMath::Clamp(RayleighScale,0.f,10.f));Atmo->SetMieScatteringScale(.003996f*FMath::Clamp(MieScale,0.f,10.f));Atmo->SetMieAnisotropy(FMath::Clamp(MieAnisotropy,0.f,.99f));}
        if(auto* Sun=Cast<UDirectionalLightComponent>(Component))if(Component->GetName()==TEXT("Sun")){
            Sun->SetWorldRotation(FRotator(-SolarElevationDegrees,SolarAzimuthDegrees+NorthYawDegrees+180.f,0));
        }
    }
}
bool AJxMicroEnvironmentActor::ApplyEnvironment()
{
    if(!ResolveBindings()||!ResolveDateTime())return false;
    const bool Good=ApplySkyAndWeather();ApplyComponents();
    if(!Good){Status=TEXT("天气资源接口不匹配，请查看环境诊断；未修改 NC 数据。");return false;}
    Status=FString::Printf(TEXT("%s | %s | %s | 太阳高度 %.1f° | NC 数据只读"),
        *EffectiveLocalDateTime.ToString(TEXT("%Y-%m-%d %H:%M:%S")),
        SyncToDataTime?TEXT("跟随数据时间"):TEXT("手动环境时间"),
        HasAbsoluteDataStart?TEXT("已知数据起点 UTC"):TEXT("使用参考日期/起始时间"),SolarElevationDegrees);
    return true;
}
FString AJxMicroEnvironmentActor::GetEnvironmentDiagnostics()const
{
    TSharedRef<FJsonObject> R=MakeShared<FJsonObject>();
    R->SetStringField(TEXT("status"),Status);const int32 OffsetMinutes=FMath::RoundToInt(UtcOffsetHours*60);
    const FString Offset=FString::Printf(TEXT("%c%02d:%02d"),OffsetMinutes<0?TEXT('-'):TEXT('+'),FMath::Abs(OffsetMinutes)/60,FMath::Abs(OffsetMinutes)%60);
    R->SetStringField(TEXT("local_datetime"),EffectiveLocalDateTime.ToString(TEXT("%Y-%m-%dT%H:%M:%S"))+Offset);
    R->SetStringField(TEXT("utc_datetime"),(EffectiveLocalDateTime-FTimespan::FromHours(UtcOffsetHours)).ToIso8601());
    R->SetNumberField(TEXT("utc_offset_hours"),UtcOffsetHours);R->SetNumberField(TEXT("latitude"),Latitude);R->SetNumberField(TEXT("longitude"),Longitude);
    R->SetBoolField(TEXT("reference_location"),LocationIsReference);R->SetBoolField(TEXT("reference_date_used"),!HasAbsoluteDataStart);R->SetBoolField(TEXT("sync_to_data_time"),SyncToDataTime);
    R->SetNumberField(TEXT("sun_elevation_degrees"),SolarElevationDegrees);R->SetNumberField(TEXT("sun_azimuth_degrees"),SolarAzimuthDegrees);
    R->SetStringField(TEXT("cloud_type"),CloudType==EJxEnvironmentCloudType::Stratus?TEXT("stratus"):(CloudType==EJxEnvironmentCloudType::Stratocumulus?TEXT("stratocumulus"):TEXT("cumulus")));
    R->SetNumberField(TEXT("cloud_layer_height_scale"),JxEnvironment::NumberValue(SkyActor,TEXT("Layer Height Scale")));
    R->SetNumberField(TEXT("cloud_erosion"),JxEnvironment::NumberValue(SkyActor,TEXT("3D Erosion Intensity")));
    static const TCHAR* CloudNames[]={TEXT("cumulus"),TEXT("stratus"),TEXT("stratocumulus")};
    R->SetStringField(TEXT("cloud_type"),CloudNames[FMath::Clamp(static_cast<int32>(CloudType),0,2)]);
    R->SetNumberField(TEXT("cloud_layer_height_scale"),JxEnvironment::NumberValue(SkyActor,TEXT("Layer Height Scale")));
    R->SetNumberField(TEXT("cloud_erosion"),JxEnvironment::NumberValue(SkyActor,TEXT("3D Erosion Intensity")));
    if(auto* Layers=CastField<FBoolProperty>(JxEnvironment::Property(SkyActor,TEXT("Two Layers"))))
        R->SetBoolField(TEXT("cloud_secondary_layer_enabled"),Layers->GetPropertyValue_InContainer(SkyActor));
    R->SetNumberField(TEXT("cloud_secondary_coverage_scale"),JxEnvironment::NumberValue(SkyActor,TEXT("Layer 2 Coverage Scale")));
    R->SetNumberField(TEXT("cloud_secondary_extinction_scale"),JxEnvironment::NumberValue(SkyActor,TEXT("Layer 2 Extinction Scale")));
    R->SetNumberField(TEXT("cloud_detail_noise"),JxEnvironment::NumberValue(SkyActor,TEXT("High Frequency Noise Amount")));
    R->SetNumberField(TEXT("cloud_noise_scale"),JxEnvironment::NumberValue(SkyActor,TEXT("3D Noise Scale")));
    R->SetBoolField(TEXT("clouds_enabled"),VolumetricClouds);R->SetNumberField(TEXT("cloud_coverage"),CloudCoverage);R->SetNumberField(TEXT("cloud_base_meters"),CloudBaseMeters);
    R->SetBoolField(TEXT("precipitation_enabled"),Precipitation);R->SetNumberField(TEXT("precipitation_intensity"),Precipitation?PrecipitationIntensity:0);
    R->SetStringField(TEXT("precipitation_type"),PrecipitationType==EJxEnvironmentPrecipitation::Rain?TEXT("rain"):TEXT("snow"));
    R->SetNumberField(TEXT("ambient_light_scale"),AmbientLightScale);R->SetNumberField(TEXT("ground_fog_density"),GroundFogDensity);
    R->SetNumberField(TEXT("rayleigh_scale"),RayleighScale);R->SetNumberField(TEXT("mie_scale"),MieScale);R->SetNumberField(TEXT("mie_anisotropy"),MieAnisotropy);
    R->SetBoolField(TEXT("nc_values_modified"),false);
    R->SetNumberField(TEXT("uds_time_of_day"),JxEnvironment::NumberValue(SkyActor,TEXT("Time of Day")));
    if(IsValid(SkyActor)){
        if(auto* Property=JxEnvironment::Property(SkyActor,TEXT("Sun World Rotation"))){
            FString Value;Property->ExportText_InContainer(0,Value,SkyActor,SkyActor,SkyActor,PPF_None);
            R->SetStringField(TEXT("uds_cached_sun_rotation"),Value);
        }
        TInlineComponentArray<UDirectionalLightComponent*> Lights(SkyActor);
        for(auto* Light:Lights)if(Light->GetName()==TEXT("Sun")){
            R->SetNumberField(TEXT("sun_component_pitch"),Light->GetComponentRotation().Pitch);
            R->SetNumberField(TEXT("sun_component_yaw"),Light->GetComponentRotation().Yaw);
            R->SetNumberField(TEXT("sun_component_intensity"),Light->Intensity);
        }
    }
    for(const TCHAR* Kind:{TEXT("Rain"),TEXT("Snow")}){
        const FString Field=FString(Kind)+TEXT(" Particles");
        if(auto* Component=Cast<UNiagaraComponent>(JxEnvironment::ObjectValue(WeatherActor,*Field))){
            R->SetBoolField(FString(Kind)+TEXT("_particles_active"),Component->IsActive());
            R->SetStringField(FString(Kind)+TEXT("_particles_location"),Component->GetComponentLocation().ToString());
            R->SetStringField(FString(Kind)+TEXT("_particles_asset"),Component->GetAsset()?Component->GetAsset()->GetPathName():TEXT("None"));
        }
    }
    if(auto* Property=JxEnvironment::Property(WeatherActor,TEXT("Player Camera Location"))){
        FString Value;Property->ExportText_InContainer(0,Value,WeatherActor,WeatherActor,WeatherActor,PPF_None);
        R->SetStringField(TEXT("weather_camera_location"),Value);
    }
    UObject* LocalState=JxEnvironment::ObjectValue(WeatherActor,TEXT("Local Weather State"));
    R->SetNumberField(TEXT("actual_local_rain"),JxEnvironment::NumberValue(LocalState,TEXT("Rain")));
    R->SetNumberField(TEXT("actual_local_snow"),JxEnvironment::NumberValue(LocalState,TEXT("Snow")));
    FString Text;auto Writer=TJsonWriterFactory<>::Create(&Text);FJsonSerializer::Serialize(R,Writer);return Text;
}
FString AJxMicroEnvironmentActor::DescribeWeatherObject(UObject* Object)
{
    if(!Object)return TEXT("{}");
    TSharedRef<FJsonObject> Root=MakeShared<FJsonObject>(),Properties=MakeShared<FJsonObject>(),Functions=MakeShared<FJsonObject>();
    for(TFieldIterator<FProperty> I(Object->GetClass());I;++I){FProperty* P=*I;
        if(P->IsA<FNumericProperty>()||P->IsA<FBoolProperty>()||P->IsA<FEnumProperty>()||P->IsA<FObjectPropertyBase>()||P->IsA<FStructProperty>()){
            FString Value;P->ExportText_InContainer(0,Value,Object,Object,Object,PPF_None);
            Properties->SetStringField(P->GetName(),P->GetCPPType()+TEXT(": ")+Value.Left(400));
        }
    }
    for(TFieldIterator<UFunction> I(Object->GetClass());I;++I){UFunction* F=*I;FString Args;
        for(TFieldIterator<FProperty> P(F);P&&P->HasAnyPropertyFlags(CPF_Parm);++P)Args+=P->GetName()+TEXT(":")+P->GetCPPType()+TEXT("; ");
        Functions->SetStringField(F->GetName(),Args);
    }
    Root->SetObjectField(TEXT("properties"),Properties);Root->SetObjectField(TEXT("functions"),Functions);
    FString Text;auto Writer=TJsonWriterFactory<>::Create(&Text);FJsonSerializer::Serialize(Root,Writer);return Text;
}
