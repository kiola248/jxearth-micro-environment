"""Interactive-editor QA mailbox. Screenshot requests are asynchronous; no screenshot callback or waits."""
import json,pathlib,runpy,time,traceback
import unreal
ROOT=pathlib.Path(unreal.Paths.project_dir()).resolve()
OUT=ROOT/'Saved/BeijingEnvironment/visual-qa';OUT.mkdir(parents=True,exist_ok=True)
LEVELS=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
EDITOR=unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
BUSY=False;CALLBACK=None;CAMERA=None;TASKS=[];ORIGINAL={}; BATCH=None; LAST_HEARTBEAT=0

def write(name,value):
    path=OUT/name;temp=path.with_suffix('.tmp');temp.write_text(json.dumps(value,ensure_ascii=False,indent=2),encoding='utf8');
    try:temp.replace(path)
    except PermissionError:
        if name not in ['batch-progress.json','heartbeat.json']:raise
def world():return EDITOR.get_game_world() if LEVELS.is_in_play_in_editor() else EDITOR.get_editor_world()
def actors(cls):return unreal.GameplayStatics.get_all_actors_of_class(world(),cls)
def bindings():
    env=next(a for a in actors(unreal.Actor) if a.get_class().get_name()=='JxMicroEnvironmentActor')
    return env,env.get_editor_property('data_clock'),env.get_editor_property('sky_actor'),env.get_editor_property('weather_actor')
def snapshot():
    env,data,sky,weather=bindings()
    result={'pie':LEVELS.is_in_play_in_editor(),'world':world().get_path_name(),'environment':json.loads(env.get_environment_diagnostics()),'data':json.loads(data.get_diagnostics())}
    result['data_display']={k:data.get_editor_property(k) for k in ['show_smoke','show_wind','peak_opacity_per_kilometre','wind_particle_count','wind_stroke_width_meters','wind_trail_seconds']}
    result['components']=[{'name':c.get_name(),'class':c.get_class().get_name(),'active':c.is_active(),'visible':c.is_visible()} for c in weather.get_components_by_class(unreal.NiagaraComponent)]
    pc=unreal.GameplayStatics.get_player_controller(world(),0)
    if pc:
        result['camera_location']=str(pc.player_camera_manager.get_camera_location())
        result['view_target']=str(pc.get_view_target())
    test=getattr(unreal.AutomationLibrary,'are_shaders_compiling',None)
    if test:result['shaders_compiling']=test()
    return result
def camera(view):
    global CAMERA
    env,data,sky,weather=bindings()
    matches=[a for a in actors(unreal.CameraActor) if a.actor_has_tag('JxWeatherVisualQACamera')]
    if matches:CAMERA=matches[0]
    elif not LEVELS.is_in_play_in_editor():
        CAMERA=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).spawn_actor_from_class(unreal.CameraActor,unreal.Vector(0,0,0))
        CAMERA.set_editor_property('tags',[unreal.Name('JxWeatherVisualQACamera')])
    else:raise RuntimeError('QA camera was not duplicated into PIE')
    # EditorLevelLibrary spawning is editor-only; in PIE use the game's player pawn camera by moving its view target.
    helper=runpy.run_path(str(ROOT/'Plugins/JxField_v1.2/Content/Python/capture_local_volume_render_checks.py'))
    cache=pathlib.Path(data.get_editor_property('ground_cache_path'))
    if not cache.is_absolute():cache=ROOT/cache
    ground=helper['GroundCache'](cache)
    try:
        views={'hero':((10000,-5000,300),(5500,-1500,220)),
               'street':((10000,-2500,150),(5000,-1500,150)),
               'sky':((10000,-5000,300),(6000,-2000,1800)),
               'overview':((5000,-13000,2500),(-3000,0,200))}
        location=ground.world(*views['hero' if view=='sun' else view][0]);target=ground.world(*views['hero' if view=='sun' else view][1])
    finally:ground.close()
    rotation=unreal.MathLibrary.find_look_at_rotation(location,target)
    if view=='sun':
        state=json.loads(env.get_environment_diagnostics())
        rotation=unreal.Rotator(pitch=float(state['sun_elevation_degrees'])*.45,yaw=float(state['sun_azimuth_degrees'])+float(env.get_editor_property('north_yaw_degrees')),roll=0)
    if CAMERA:CAMERA.set_actor_location_and_rotation(location,rotation,False,True)
    if LEVELS.is_in_play_in_editor():
        pc=unreal.GameplayStatics.get_player_controller(world(),0)
        if CAMERA:pc.set_view_target_with_blend(CAMERA,0)
        else:
            pawn=pc.get_pawn();pawn.set_actor_location(location,False,True);pc.set_control_rotation(rotation)
    else:EDITOR.set_level_viewport_camera_info(location,rotation)
    return {'location':str(location),'rotation':str(rotation)}
def command(req):
    global CAMERA,BATCH
    op=req['op']
    if op=='panel_start':
        camera('hero')
        unreal.SystemLibrary.execute_console_command(world(),'Jx.Demo.StartPanelPIE')
        return {'requested':'separate PIE'}
    if op=='panel_record':
        unreal.unregister_slate_post_tick_callback(CALLBACK)
        runpy.run_path(str(ROOT/'Plugins/JxField_v1.2/Content/Python/record_beijing_panel_demo.py'))
        return {'recording':True}
    if op=='status':return snapshot()


    if op=='panel':
        main_class=unreal.load_class(None,'/Script/JxField.JxLocalFieldPanel')
        env_class=unreal.load_class(None,'/Script/JxField.JxEnvironmentPanel')
        mains=unreal.WidgetLibrary.get_all_widgets_of_class(world(),main_class,False)
        panels=unreal.WidgetLibrary.get_all_widgets_of_class(world(),env_class,False)
        assert len(mains)==1 and len(panels)==1,(len(mains),len(panels))
        main,panel=mains[0],panels[0]
        tree=unreal.find_object(panel,'WidgetTree')
        assert tree
        def control(name):
            item=unreal.find_object(tree,name)
            assert item,name
            return item
        def member(obj,name):
            env,data,sky,weather=bindings()
            value=json.loads(env.describe_weather_object(obj))['properties'][name].split(': ',1)[1]
            return unreal.find_object(None,value.split("'")[1])
        names=['CloudCoverage','CloudHeight','PrecipitationIntensity','AmbientLight','GroundFog','FogFalloff','Rayleigh','Mie','MieAnisotropy']
        if req.get('page'):main.call_method('ShowEnvironment' if req['page']=='environment' else 'ShowData')
        if req.get('method'):panel.call_method(req['method'],tuple(req.get('args',[])))
        for index,value in req.get('values',{}).items():control(names[int(index)]).set_value(float(value))
        for name,value in req.get('checks',{}).items():
            panel.call_method({'clouds':'CloudsChanged','precipitation':'PrecipitationChanged','sync':'SyncChanged'}[name],(value,))
        if 'cloud_type' in req:control('CloudType').set_selected_index(int(req['cloud_type']))
        if 'type' in req:control('PrecipitationType').set_selected_index(int(req['type']))
        for key,value in req.get('dates',{}).items():
            control('ReferenceDateTime' if key=='reference' else 'ManualDateTime').set_text(unreal.Text(value))
            panel.call_method('ReferenceClicked' if key=='reference' else 'ManualClicked')
        if 'scroll' in req:control('EnvironmentScroll').set_scroll_offset(float(req['scroll']))
        if 'advanced' in req:control('AtmosphereAdvanced').set_is_expanded(bool(req['advanced']))
        result=snapshot()
        result['panel']={'in_viewport':main.is_in_viewport(),'page':member(main,'Pages').get_active_widget_index(),
            'values':[control(n).get_value() for n in names],
            'cloud_type':control('CloudType').get_selected_index(),
            'cloud_type_enabled':control('CloudType').get_is_enabled(),
            'sync':control('TimeSync').is_checked(),
            'status':str(member(panel,'StatusText').get_text()),
            'time_source':str(member(panel,'TimeSourceText').get_text()),
            'scroll_offset':control('EnvironmentScroll').get_scroll_offset(),
            'scroll_end':control('EnvironmentScroll').get_scroll_offset_of_end(),
            'validation':str(member(panel,'ValidationText').get_text()),
            'manual_enabled':control('ManualDateTime').get_is_enabled(),
            'reference':str(control('ReferenceDateTime').get_text()),
            'manual':str(control('ManualDateTime').get_text()),
            'local_size':str(unreal.SlateLibrary.get_local_size(main.get_cached_geometry())),
            'mouse_cursor':unreal.GameplayStatics.get_player_controller(world(),0).get_editor_property('show_mouse_cursor')}
        return result

    if op=='inspect':
        env,data,sky,weather=bindings()
        objects={'sky':sky,'weather':weather}
        objects.update({'sky_'+c.get_name():c for c in sky.get_components_by_class(unreal.ActorComponent)})
        return {k:json.loads(env.describe_weather_object(v)) for k,v in objects.items()}
    if op=='probe':
        env,data,sky,weather=bindings()
        obj={'sky':sky,'weather':weather}[req['target']]
        if 'component' in req:obj=next(c for c in obj.get_components_by_class(unreal.ActorComponent) if c.get_name()==req['component'])
        for key,value in req.get('values',{}).items():obj.set_editor_property(key,value)
        for method in req.get('methods',[]):obj.call_method(method)
        return snapshot()

    if op=='play':
        camera('hero')
        LEVELS.editor_request_begin_play();CAMERA=None;return {'requested':'play'}
    if op=='stop':
        LEVELS.editor_request_end_play();CAMERA=None;return {'requested':'stop'}
    if op=='case':
        env,data,sky,weather=bindings()
        for k in ['playing','show_smoke','show_wind']:
            if k not in ORIGINAL:ORIGINAL[k]=data.get_editor_property(k)
        data.set_editor_property('playing',False)
        data.set_editor_property('show_smoke',bool(req.get('smoke',False)));data.set_editor_property('show_wind',bool(req.get('wind',False)))
        for key,value in req.get('data_values',{}).items():
            assert key in ['wind_stroke_width_meters','wind_trail_seconds','peak_opacity_per_kilometre','wind_particle_count']
            data.set_editor_property(key,value)
        if req.get('data_values'):data.refresh_visualization()
        if req.get('seconds') is not None:data.set_simulation_time(float(req['seconds']))
        env.set_editor_property('sync_to_data_time',False)
        preset=req.get('preset')
        if preset:getattr(env,preset+'_preset')()
        for key,value in req.get('values',{}).items():
            if isinstance(value,str) and key in ['reference_local_start','manual_local_date_time','absolute_data_start_utc']:
                name=next(n for n in dir(unreal.MathLibrary) if 'from' in n.lower() and 'iso' in n.lower())
                value=getattr(unreal.MathLibrary,name)(value)
                if isinstance(value,tuple):value=next(v for v in value if isinstance(v,unreal.DateTime))
            env.set_editor_property(key,value)
        assert env.apply_environment(),env.get_editor_property('status')
        if 'view' in req:camera(req['view'])
        return snapshot()
    if op=='camera':return camera(req['view'])
    if op=='batch':
        BATCH={'cases':req['cases'],'index':0,'phase':'apply','deadline':0,'completed':[]}
        write('batch-progress.json',BATCH);return {'queued':len(req['cases'])}
    if op=='capture':
        path=OUT/(req['name']+'.png')
        # The engine processes the request on a later render frame. Never wait inside Slate callbacks.
        unreal.SystemLibrary.execute_console_command(world(),('Shot showui ' if req.get('ui',True) else 'Shot ')+'-nosuffix filename="'+str(path)+'"')
        state=snapshot();write(req['name']+'.json',state);return {'screenshot':str(path),'state':state}
    if op=='data_playback':
        env,data,sky,weather=bindings()
        data.set_editor_property('playing',bool(req['playing']))
        if 'rate' in req:data.set_editor_property('playback_rate',float(req['rate']))
        env.apply_environment();return snapshot()
    if op=='console':
        allowed=['r.VolumetricCloud','r.Fog','r.SkyAtmosphere','r.EyeAdaptationQuality','r.MotionBlurQuality','r.ScreenPercentage','r.Nanite','t.MaxFPS','r.ShaderPipelineCache','r.ViewDistanceScale']
        text=req['text'];assert any(text.startswith(p+' ') for p in allowed)
        unreal.SystemLibrary.execute_console_command(world(),text);return {'console':text}
    if op=='reload':
        unreal.unregister_slate_post_tick_callback(CALLBACK)
        runpy.run_path(str(ROOT/'Plugins/JxField_v1.2/Content/Python/beijing_environment_visual_bridge.py'),run_name='__main__')
        return {'reloaded':True}
    if op=='shutdown':
        if LEVELS.is_in_play_in_editor():LEVELS.editor_request_end_play()
        unreal.SystemLibrary.quit_editor();return {'requested':'quit'}
    raise RuntimeError('Unknown QA operation: '+op)
def tick(delta):
    global BUSY,BATCH,LAST_HEARTBEAT
    if BUSY:return
    path=OUT/'request.json'
    if not path.is_file():
        if time.monotonic()-LAST_HEARTBEAT>5:
            LAST_HEARTBEAT=time.monotonic();write('heartbeat.json',{'time':time.time(),'pie':LEVELS.is_in_play_in_editor()})
        if BATCH is not None:
            BUSY=True
            try:
                if BATCH['index']>=len(BATCH['cases']):
                    write('batch-complete.json',BATCH);BATCH=None;return
                case=BATCH['cases'][BATCH['index']]
                if BATCH['phase']=='apply':
                    command(dict(case,op='case'))
                    if 'cloud_type' in case:command({'op':'panel','cloud_type':case['cloud_type']})
                    if case.get('sky_values'):command({'op':'probe','target':'sky','values':case['sky_values'],'methods':['Static Properties - Volumetric Clouds']})
                    BATCH['deadline']=time.monotonic()+case.get('settle',8);BATCH['phase']='settle'
                elif BATCH['phase']=='settle' and time.monotonic()>=BATCH['deadline']:
                    command({'op':'capture','name':case['name']});BATCH['deadline']=time.monotonic()+120;BATCH['phase']='capture'
                elif BATCH['phase']=='capture':
                    target=OUT/(case['name']+'.png')
                    if target.is_file() and target.stat().st_size>5000:
                        BATCH['completed'].append(case['name']);BATCH['index']+=1;BATCH['phase']='apply'
                    elif time.monotonic()>BATCH['deadline']:raise RuntimeError('Screenshot did not complete: '+case['name'])
                write('batch-progress.json',BATCH)
            except Exception:
                write('batch-error.json',{'error':traceback.format_exc(),'batch':BATCH});BATCH=None
            finally:BUSY=False
        return
    BUSY=True
    try:
        req=json.loads(path.read_text(encoding='utf8'));path.unlink()
        try:result=command(req);write('response-'+req['id']+'.json',{'ok':True,'result':result})
        except Exception:write('response-'+req['id']+'.json',{'ok':False,'error':traceback.format_exc()})
    finally:BUSY=False
LEVELS.editor_set_game_view(True)
CALLBACK=unreal.register_slate_post_tick_callback(tick)
write('bridge-ready.json',{'ready':True,'project':str(ROOT),'time':time.time()})
unreal.log('BEIJING_ENVIRONMENT_VISUAL_BRIDGE_READY')
