"""Verify Beijing01 controls and NC invariants; restore settings without saving test changes."""
import hashlib,json,math,pathlib
import unreal
root=pathlib.Path(unreal.Paths.project_dir()).resolve()
levels=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
assert levels.load_level('/Game/Beijing/Maps/Beijing01')
all_actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
e=next(a for a in all_actors if a.get_class().get_name()=='JxMicroEnvironmentActor')
data=e.get_editor_property('data_clock');sky=e.get_editor_property('sky_actor');weather=e.get_editor_property('weather_actor')
original_time=data.get_editor_property('simulation_time_seconds')
data_snapshot={k:str(data.get_editor_property(k)) for k in ['simulation_time_seconds','playback_rate','playing','maximum_concentration','nc_file_path']}
keys=['preset','volumetric_clouds','cloud_coverage','cloud_base_meters','precipitation','precipitation_intensity','precipitation_type','ambient_light_scale','ground_fog_density','fog_height_falloff','rayleigh_scale','mie_scale','mie_anisotropy','sync_to_data_time','has_absolute_data_start','reference_local_start','absolute_data_start_utc','manual_local_date_time','latitude','longitude','utc_offset_hours','north_yaw_degrees']
original={k:e.get_editor_property(k) for k in keys}
nc_files=list((root/'Saved/VspCache').glob('*.nc'))+[root/'Data/Beijing/beijing_pm25_openfoam.nc']
hashes={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in nc_files}
results={}
def diag():return json.loads(e.get_environment_diagnostics())
def props(o):return json.loads(e.describe_weather_object(o))['properties']
def num(o,key):return float(props(o)[key].split(': ',1)[1])
def close(a,b):assert abs(a-b)<1e-4,(a,b)
def apply():assert e.apply_environment(),e.get_editor_property('status')
def date(text):
    candidates=[n for n in dir(unreal.MathLibrary) if 'iso' in n.lower() and 'from' in n.lower()]
    value=getattr(unreal.MathLibrary,candidates[0])(text)
    if isinstance(value,tuple):value=next(v for v in value if isinstance(v,unreal.DateTime))
    assert value is not None
    return value
try:
    e.set_editor_property('sync_to_data_time',False)
    e.day_preset();apply();day=diag();assert day['sun_elevation_degrees']>50;close(num(sky,'Time of Day'),1200)
    e.night_preset();apply();night=diag();assert night['sun_elevation_degrees']<-10;close(num(sky,'Time of Day'),0)
    results['day_night']={'day_elevation':day['sun_elevation_degrees'],'night_elevation':night['sun_elevation_degrees']}
    e.rain_preset();apply();close(num(weather,'Rain'),7.5);close(num(weather,'Snow'),0);close(diag()['actual_local_rain'],7.5);close(diag()['actual_local_snow'],0)
    e.snow_preset();apply();close(num(weather,'Rain'),0);close(num(weather,'Snow'),6.5);close(diag()['actual_local_rain'],0);close(diag()['actual_local_snow'],6.5)
    e.set_editor_property('precipitation',False);apply();close(num(weather,'Rain'),0);close(num(weather,'Snow'),0)
    results['precipitation']='rain/snow mutually exclusive; switch off clears both'
    e.day_preset();e.set_editor_property('cloud_coverage',.64);e.set_editor_property('cloud_base_meters',2300);e.set_editor_property('volumetric_clouds',True);apply()
    cloud=sky.get_components_by_class(unreal.VolumetricCloudComponent)[0]
    close(cloud.get_editor_property('layer_bottom_altitude'),2.3);close(num(weather,'Cloud Coverage'),6.4)
    e.set_editor_property('volumetric_clouds',False);apply();assert not cloud.is_visible()
    results['clouds']='coverage applied, 2300 m -> 2.3 km, volumetric visibility off'
    e.set_editor_property('ground_fog_density',.073);e.set_editor_property('fog_height_falloff',.31)
    e.set_editor_property('rayleigh_scale',1.7);e.set_editor_property('mie_scale',2.4);e.set_editor_property('mie_anisotropy',.67)
    e.set_editor_property('ambient_light_scale',1.25);apply()
    fog=sky.get_components_by_class(unreal.ExponentialHeightFogComponent)[0]
    atmo=sky.get_components_by_class(unreal.SkyAtmosphereComponent)[0]
    close(fog.get_editor_property('fog_density'),.073);close(fog.get_editor_property('fog_height_falloff'),.31)
    close(atmo.get_editor_property('rayleigh_scattering_scale'),.0331*1.7);close(atmo.get_editor_property('mie_scattering_scale'),.003996*2.4);close(atmo.get_editor_property('mie_anisotropy'),.67)
    close(num(sky,'Sky Light Intensity'),1.25)
    skylights=sky.get_components_by_class(unreal.SkyLightComponent)
    e.set_editor_property('ambient_light_scale',.5);apply();low=max(c.get_editor_property('intensity') for c in skylights)
    e.set_editor_property('ambient_light_scale',1.5);apply();high=max(c.get_editor_property('intensity') for c in skylights)
    assert high>low*1.1,(low,high)
    results['ambient_light_components']={'low':low,'high':high}
    results['lighting_fog_scattering']='actual component values verified'
    # Presets and all environment parameter changes must leave the data actor untouched.
    assert data_snapshot=={k:str(data.get_editor_property(k)) for k in data_snapshot}
    e.set_editor_property('sync_to_data_time',True);e.set_editor_property('has_absolute_data_start',False)
    e.set_editor_property('reference_local_start',date('2025-06-21T23:50:00'))
    data.set_editor_property('simulation_time_seconds',1200);apply();assert diag()['local_datetime'].startswith('2025-06-22T00:10:00')
    paused=diag()['local_datetime'];apply();assert diag()['local_datetime']==paused
    data.set_editor_property('simulation_time_seconds',0);apply();assert diag()['local_datetime'].startswith('2025-06-21T23:50:00')
    e.set_editor_property('has_absolute_data_start',True);e.set_editor_property('absolute_data_start_utc',date('2025-12-12T14:00:00Z'))
    data.set_editor_property('simulation_time_seconds',3600);apply();assert diag()['local_datetime'].startswith('2025-12-12T23:00:00');close(num(sky,'Time of Day'),2300)
    e.set_editor_property('sync_to_data_time',False);manual=diag()['local_datetime'];apply();manual=diag()['local_datetime']
    data.set_editor_property('simulation_time_seconds',5000);apply();assert diag()['local_datetime']==manual
    results['time']='relative/absolute start, UTC+8, midnight rollover, pause, seek and sync off verified'
    assert all(hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()==h for p,h in hashes.items())
    results['nc_files_unchanged']=True
    results['result']='passed'
finally:
    data.set_editor_property('simulation_time_seconds',original_time)
    for key,value in original.items():e.set_editor_property(key,value)
    apply()
(root/'Saved/BeijingEnvironment/verification.json').write_text(json.dumps(results,ensure_ascii=False,indent=2),encoding='utf8')
unreal.log('BEIJING_ENVIRONMENT_VERIFICATION_PASSED '+json.dumps(results))
