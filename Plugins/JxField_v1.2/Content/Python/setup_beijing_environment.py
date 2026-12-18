"""Install/update the environment controller in Beijing01. Saves only after validation."""
import datetime
import hashlib
import json
import pathlib
import shutil
import unreal
MAP='/Game/Beijing/Maps/Beijing01'
TAG='JxBeijingMicroEnvironment'
WEATHER_TAG='JxBeijingEnvironmentWeather'

def setup(save=True):
    root=pathlib.Path(unreal.Paths.project_dir()).resolve()
    levels=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    world=unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    if not world or world.get_path_name()!=MAP+'.Beijing01':
        if not levels.load_level(MAP):raise RuntimeError('Cannot load Beijing01')
    actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    all_actors=list(actors.get_all_level_actors())
    skies=[a for a in all_actors if a.get_class().get_name()=='Ultra_Dynamic_Sky_C']
    data=[a for a in all_actors if a.get_class().get_name()=='JxLocalPollutantVolumeActor']
    if len(skies)!=1 or len(data)!=1:raise RuntimeError('Expected exactly one UDS sky and one local NC actor')
    sky=skies[0]
    backup=root/'Saved/BeijingEnvironment/backups'/datetime.datetime.now().strftime('%Y%m%d-%H%M%S-before-setup')
    backup.mkdir(parents=True)
    shutil.copy2(root/'Content/Beijing/Maps/Beijing01.umap',backup/'Beijing01.umap')
    for directory in ['__ExternalActors__','__ExternalObjects__']:
        source=root/'Content'/directory/'Beijing/Maps/Beijing01'
        if source.is_dir():shutil.copytree(source,backup/directory)
    hashes={str(p.relative_to(root)):hashlib.sha256(p.read_bytes()).hexdigest() for p in [root/'Saved/VspCache/foothill_pm25_openfoam.nc',root/'Data/Beijing/beijing_pm25_openfoam.nc']}
    weather=[a for a in all_actors if a.get_class().get_name()=='Ultra_Dynamic_Weather_C']
    if len(weather)>1:raise RuntimeError('Multiple weather actors: resolve ambiguous ownership first')
    if weather:weather=weather[0]
    else:
        cls=unreal.load_class(None,'/Game/UltraDynamicSky/Blueprints/Ultra_Dynamic_Weather.Ultra_Dynamic_Weather_C')
        weather=actors.spawn_actor_from_class(cls,sky.get_actor_location())
        weather.set_actor_label('Beijing01 - Environment Rain and Snow')
        weather.set_editor_property('tags',[unreal.Name(WEATHER_TAG)])
    controller_cls=unreal.load_class(None,'/Script/JxField.JxMicroEnvironmentActor')
    controls=[a for a in all_actors if a.get_class()==controller_cls]
    if len(controls)>1:raise RuntimeError('Multiple environment controllers found')
    control=controls[0] if controls else actors.spawn_actor_from_class(controller_cls,sky.get_actor_location())
    control.modify();sky.modify();weather.modify()
    data[0].modify();data[0].set_editor_property('show_runtime_panel',True)
    control.set_actor_label('Beijing01 - 微观环境控制（天气 / 时间同步）')
    control.set_editor_property('tags',[unreal.Name(TAG)])
    control.set_editor_property('sky_actor',sky)
    control.set_editor_property('weather_actor',weather)
    control.set_editor_property('data_clock',data[0])
    control.set_editor_property('latitude',39.9042)
    control.set_editor_property('longitude',116.4074)
    control.set_editor_property('utc_offset_hours',8.0)
    control.set_editor_property('location_is_reference',True)
    control.set_editor_property('sync_to_data_time',False)
    control.day_preset()
    if not control.apply_environment():raise RuntimeError(control.get_editor_property('status'))
    for p,digest in hashes.items():assert hashlib.sha256((root/p).read_bytes()).hexdigest()==digest,'NC changed'
    if save and not levels.save_current_level():raise RuntimeError('Could not save Beijing01')
    actors.set_selected_level_actors([control])
    report={'map':MAP,'controller':control.get_path_name(),'sky':sky.get_path_name(),'weather':weather.get_path_name(),
            'backup':str(backup),'nc_sha256':hashes,'saved':save,'diagnostics':json.loads(control.get_environment_diagnostics())}
    (root/'Saved/BeijingEnvironment/setup-report.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
    unreal.log('BEIJING_ENVIRONMENT_SETUP_PASSED')
    return control
if __name__=='__main__':setup()
