"""Run in an isolated editor project; no experiment maps are loaded or saved."""
import json
import pathlib
import runpy
import unreal
root=pathlib.Path(__file__).resolve().parents[4]
runpy.run_path(str(pathlib.Path(__file__).with_name('create_macro_nc_material.py')))
actor_class=unreal.load_class(None,'/Script/JxField.JxWindFieldActor')
assert actor_class is not None
actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
actor=actors.spawn_actor_from_class(actor_class,unreal.Vector(0,0,0))
actor.set_editor_property('raymarching_base_material',unreal.load_asset('/JxField/Materials/M_MacroNcVolume'))
actor.set_editor_property('connect_ue_bridge_on_begin_play',False)
actor.set_editor_property('load_local_nc_on_begin_play',False)
try:
    nc=root/'Saved/VspCache/pollutant_new.nc'
    assert actor.apply_pollutant_nc(str(nc),'pm2_5'),actor.get_editor_property('nc_load_status')
    assert str(actor.get_editor_property('var_name_pollutant'))=='PM25'
    assert actor.get_editor_property('volume_height_data_max')==11
    assert actor.get_editor_property('dimension_counts').w==10
    actor.set_macro_time_unix_seconds(1765553400.0)
    assert str(actor.get_current_time())=='2025-12-12T15:30:00Z'
    assert actor.get_editor_property('loaded_minimum')>=0
    pollutant=str(actor.get_editor_property('nc_load_status'))
    actor.set_editor_property('data_playing',False)
    actor.get_editor_property('niagara_component').set_asset(unreal.load_asset('/JxField/VFX/NS_WindField'))
    assert actor.apply_wind_nc(str(root/'Saved/VspCache/wind_new.nc'),''),actor.get_editor_property('nc_load_status')
    actor.set_macro_time_unix_seconds(1765580400.0)
    assert str(actor.get_current_time())=='2025-12-12T23:00:00Z'
    assert actor.get_editor_property('volume_height_data_max')==11
    report={'pollutant':pollutant,'wind':str(actor.get_editor_property('nc_load_status')),'last_time':str(actor.get_current_time()),'layers':'0..11, no physical heights','result':'passed'}
    (root/'Saved/MacroNcFix/editor-validation.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
    unreal.log('MACRO_NC_EDITOR_VALIDATION_PASSED '+json.dumps(report))
finally:
    actors.destroy_actor(actor)
