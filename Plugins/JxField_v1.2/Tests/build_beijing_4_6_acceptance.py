"""Build the 4.6 evidence index from completed verification outputs; never edits NC or the map."""
import hashlib,json,pathlib
ROOT=pathlib.Path(__file__).resolve().parents[3]
OUT=ROOT/'Saved/BeijingEnvironment'
def read(name):return json.loads((OUT/name).read_text(encoding='utf8'))
component=read('verification.json')
panel=read('visual-qa/runtime-panel-verification.json')
clouds=read('visual-qa/cloud-types-verification.json')
clock=read('visual-qa/runtime-time-verification.json')
alignment=read('alignment-audit.json')
reference=read('reference-display-verification.json')
assert component['result']=='passed' and panel['passed'] and clouds['passed'] and clock['passed']
assert alignment['solar_axis_convention_tests']['passed'] and reference['passed']
hashes=read('visual-qa/nc-before.json')
assert all(hashlib.sha256((ROOT/k).read_bytes()).hexdigest()==v for k,v in hashes.items())
base='Saved/BeijingEnvironment/visual-qa/'
requirements=[
 ('weather_presets',['final_day_hero.png','final_night_hero.png','accepted_rain.png','accepted_snow.png']),
 ('cloud_switch_amount_height',['final_clouds_off.png','final_clouds_overcast.png','final_cloud_base_low.png','final_cloud_base_high.png']),
 ('precipitation_switch_intensity_type',['final_rain_off.png','final_rain_light.png','final_rain_heavy.png','accepted_snow_off.png','accepted_snow_on.png']),
 ('ambient_light',['final_ambient_low.png','final_ambient_high.png']),
 ('fog_and_atmosphere',['final_fog_off.png','final_fog_dense.png','final_scattering_low.png','final_scattering_high.png']),
 ('time_sync',['runtime-time-verification.json','runtime-panel-verification.json']),
 ('cloud_types_optional',['cloud_type_cumulus.png','cloud_type_stratus.png','cloud_type_stratocumulus.png','cloud_types_off.png','cloud_stratus_reenabled.png','cloud-types-verification.json'])
]
items=[]
for identifier,files in requirements:
    evidence=[base+f for f in files]
    assert all((ROOT/f).exists() for f in evidence),(identifier,evidence)
    items.append({'requirement':identifier,'status':'passed','evidence':evidence})
items.extend([
 {'requirement':'solar_position','status':'passed_under_configured_reference','evidence':['Saved/BeijingEnvironment/alignment-audit.json'],'limitation':'Geographical registration and true north are not established.'},
 {'requirement':'reference_date_and_start','status':'passed','evidence':['Plugins/JxField_v1.2/Tests/BeijingEnvironment-使用说明.txt',base+'runtime-panel-verification.json','Saved/BeijingEnvironment/alignment-audit.json']},
 {'requirement':'nc_data_isolation','status':'passed','evidence':[base+'nc-before.json',base+'runtime-panel-verification.json'],'verified_nc_files':len(hashes)}
])
result={'scope':'4.6','map':'/Game/Beijing/Maps/Beijing01','functional_status':'passed_under_declared_reference_location',
 'documentation_updated':True,'reference_label_verified':True,'nc_hashes_unchanged':True,
 'location':alignment['configured_location'],'geographic_registration':'not_established','true_north_registration':'not_established',
 'remaining_external_evidence':'Reliable scene origin/CRS and north-axis mapping, or geographically identified scene control points.',
 'solar_axis_cases':len(alignment['solar_axis_convention_tests']['cases']),'requirements':items}
(OUT/'4.6-acceptance.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf8')
print('4.6_ACCEPTANCE_INDEX_SAVED; FUNCTIONS_PASSED_WITH_REFERENCE_LOCATION; NC_UNCHANGED')
