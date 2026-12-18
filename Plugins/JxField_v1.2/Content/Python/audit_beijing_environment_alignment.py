"""Read-only scene/NC registration audit plus solar-axis convention checks. Never saves the map."""
import ctypes,json,math,pathlib
import unreal
ROOT=pathlib.Path(unreal.Paths.project_dir()).resolve()
OUT=ROOT/'Saved/BeijingEnvironment';OUT.mkdir(parents=True,exist_ok=True)
levels=unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
assert levels.load_level('/Game/Beijing/Maps/Beijing01')
actors=unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
e=next(a for a in actors if a.get_class().get_name()=='JxMicroEnvironmentActor')
data=e.get_editor_property('data_clock');sky=e.get_editor_property('sky_actor')
def details(a):return {'name':a.get_name(),'class':a.get_class().get_name(),'location':str(a.get_actor_location()),'rotation':str(a.get_actor_rotation())}
geo=[];anchors=[];meshes=0
for a in actors:
    cname=a.get_class().get_name()
    if 'georeferenc' in cname.lower():
        item=details(a)
        for key in ['origin_latitude','origin_longitude','origin_height']:
            fn=getattr(a,'get_'+key,None)
            if fn:item[key]=fn()
        geo.append(item)
    for c in a.get_components_by_class(unreal.ActorComponent):
        if 'globeanchor' in c.get_class().get_name().lower():anchors.append({'actor':a.get_name(),'component':c.get_name()})
    if a.get_components_by_class(unreal.StaticMeshComponent):meshes+=1
report={'scene':'/Game/Beijing/Maps/Beijing01','scene_actors':len(actors),'static_mesh_actors':meshes,
    'georeference_actors':geo,'globe_anchors':anchors,'environment':details(e),'sky':details(sky),'data_actor':details(data),
    'configured_location':{k:e.get_editor_property(k) for k in ['latitude','longitude','utc_offset_hours','north_yaw_degrees','location_is_reference']},
    'geographic_registration_verified':False,'north_registration_verified':False}
# Read metadata only through the project's existing NetCDF C library.
nc=ctypes.CDLL(str(ROOT/'Binaries/Win64/netcdf.dll'))
nc.nc_open.argtypes=[ctypes.c_char_p,ctypes.c_int,ctypes.POINTER(ctypes.c_int)]
nc.nc_inq_att.argtypes=[ctypes.c_int,ctypes.c_int,ctypes.c_char_p,ctypes.POINTER(ctypes.c_int),ctypes.POINTER(ctypes.c_size_t)]
def check(code):assert code==0,code
def attrs(ncid,varid,count):
    result={}
    for i in range(count):
        name=ctypes.create_string_buffer(257);check(nc.nc_inq_attname(ncid,varid,i,name))
        kind=ctypes.c_int();length=ctypes.c_size_t();check(nc.nc_inq_att(ncid,varid,name.value,ctypes.byref(kind),ctypes.byref(length)))
        if kind.value==2:
            value=ctypes.create_string_buffer(length.value+1);check(nc.nc_get_att_text(ncid,varid,name.value,value));v=value.raw[:length.value].decode('utf8',errors='replace')
        elif kind.value==12:
            value=(ctypes.c_char_p*length.value)();check(nc.nc_get_att_string(ncid,varid,name.value,value));v=[x.decode('utf8',errors='replace') for x in value];nc.nc_free_string(length,value)
        else:
            value=(ctypes.c_double*length.value)();check(nc.nc_get_att_double(ncid,varid,name.value,value));v=list(value)
        result[name.value.decode('utf8')]=v
    return result
path=pathlib.Path(data.get_editor_property('nc_file_path'))
if not path.is_absolute():path=ROOT/path
ncid=ctypes.c_int();check(nc.nc_open(str(path).encode('utf8'),0,ctypes.byref(ncid)))
try:
    nd,nv,na,unlimited=ctypes.c_int(),ctypes.c_int(),ctypes.c_int(),ctypes.c_int()
    check(nc.nc_inq(ncid,ctypes.byref(nd),ctypes.byref(nv),ctypes.byref(na),ctypes.byref(unlimited)))
    variables={}
    for i in range(nv.value):
        name=ctypes.create_string_buffer(257);check(nc.nc_inq_varname(ncid,i,name));count=ctypes.c_int();check(nc.nc_inq_varnatts(ncid,i,ctypes.byref(count)))
        variables[name.value.decode('utf8')]=attrs(ncid,i,count.value)
    report['nc_metadata']={'path':str(path),'global_attributes':attrs(ncid,-1,na.value),'variables':variables}
finally:nc.nc_close(ncid)
keys=['sync_to_data_time','manual_local_date_time','north_yaw_degrees']
original={k:e.get_editor_property(k) for k in keys}
try:
    fn=next(n for n in dir(unreal.MathLibrary) if 'from' in n.lower() and 'iso' in n.lower())
    value=getattr(unreal.MathLibrary,fn)('2025-06-21T12:00:00')
    if isinstance(value,tuple):value=next(v for v in value if isinstance(v,unreal.DateTime))
    e.set_editor_property('sync_to_data_time',False);e.set_editor_property('manual_local_date_time',value)
    sun=next(c for c in sky.get_components_by_class(unreal.DirectionalLightComponent) if c.get_name()=='Sun')
    results=[]
    for yaw in [0,90,180,270]:
        e.set_editor_property('north_yaw_degrees',float(yaw));assert e.apply_environment()
        d=json.loads(e.get_environment_diagnostics());el=math.radians(d['sun_elevation_degrees']);az=math.radians(d['sun_azimuth_degrees']+yaw)
        expected=[-math.cos(el)*math.cos(az),-math.cos(el)*math.sin(az),-math.sin(el)]
        v=sun.get_forward_vector();actual=[v.x,v.y,v.z];error=math.degrees(math.acos(max(-1,min(1,sum(a*b for a,b in zip(expected,actual))))))
        assert error<.02,(yaw,error)
        results.append({'north_yaw_degrees':yaw,'solar_elevation':d['sun_elevation_degrees'],'solar_azimuth':d['sun_azimuth_degrees'],'expected_light_ray':expected,'actual_light_ray':actual,'direction_error_degrees':error})
    report['solar_axis_convention_tests']={'passed':True,'cases':results,'scope':'Confirms configured world-axis convention, not geographic registration.'}
finally:
    for k,v in original.items():e.set_editor_property(k,v)
    e.apply_environment()
report['map_saved']=False
(OUT/'alignment-audit.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
unreal.log('BEIJING_ALIGNMENT_AUDIT_PASSED')
