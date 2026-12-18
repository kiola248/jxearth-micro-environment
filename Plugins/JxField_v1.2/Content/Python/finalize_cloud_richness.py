"""Save enhanced cloud defaults, then open a separate Beijing01 runtime acceptance window."""
import pathlib,runpy,time,json,unreal
ROOT=pathlib.Path(unreal.Paths.project_dir()).resolve()
PY=ROOT/'Plugins/JxField_v1.2/Content/Python'
control=runpy.run_path(str(PY/'setup_beijing_environment.py'))['setup'](save=True)
assert control.get_editor_property('cloud_type')==unreal.JxEnvironmentCloudType.CUMULUS
d=json.loads(control.get_environment_diagnostics())
assert abs(d['cloud_coverage']-.35)<.0001 and d['cloud_secondary_layer_enabled']
(ROOT/'Saved/BeijingEnvironment/cloud-richness-saved-defaults.json').write_text(json.dumps(d,ensure_ascii=False,indent=2),encoding='utf8')
api=runpy.run_path(str(PY/'beijing_environment_visual_bridge.py'))
start=time.monotonic();phase=0
def tick(dt):
 global phase
 if phase==0 and time.monotonic()-start>4:
  api['command']({'op':'panel_start'});phase=1
 elif phase==1 and api['LEVELS'].is_in_play_in_editor():
  for cmd in ['DisableAllScreenMessages','t.MaxFPS 30']:
   unreal.SystemLibrary.execute_console_command(api['world'](),cmd)
  api['command']({'op':'case','preset':'day','view':'sky','seconds':4500})
  phase=2;unreal.unregister_slate_post_tick_callback(handle)
  unreal.log('CLOUD_RICHNESS_ACCEPTANCE_READY')
handle=unreal.register_slate_post_tick_callback(tick)
