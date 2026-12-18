"""Exercise the real PIE panel widgets through the native QA mailbox, not the NC reader."""
import hashlib,json,pathlib,time,uuid
ROOT=pathlib.Path(__file__).resolve().parents[3]
OUT=ROOT/'Saved/BeijingEnvironment/visual-qa'
PREFIX='panel-'+uuid.uuid4().hex[:8]
RESULTS={}
def send(label,op='panel',**kwargs):
    identifier=PREFIX+'-'+label
    request=OUT/'request.tmp'
    request.write_text(json.dumps(dict(id=identifier,op=op,**kwargs)),encoding='utf8')
    request.replace(OUT/'request.json')
    response=OUT/('response-'+identifier+'.json');deadline=time.monotonic()+20
    while not response.exists() and time.monotonic()<deadline:time.sleep(.1)
    assert response.exists(),label
    value=json.loads(response.read_text(encoding='utf8'));assert value.get('ok'),value
    RESULTS[label]=value['result'];return value['result']
def close(a,b):assert abs(a-b)<.0001,(a,b)
def clock(state):return state['environment']['local_datetime']
def unchanged(before,after):
    keys=['input_signature','time_seconds','max_concentration','probe']
    assert all(before['data'][k]==after['data'][k] for k in keys)
start=send('initial-case',op='case',preset='day',view='hero',seconds=4500)
panel=send('initial-panel');assert panel['panel']['in_viewport'] and panel['panel']['page']==1 and panel['panel']['mouse_cursor']
send('enable-weather',checks={'clouds':True,'precipitation':True})
values=[64,2300,37,1.25,.073,.31,1.7,2.4,.67]
state=send('numeric-controls',values={str(i):v for i,v in enumerate(values)})
for key,expected in dict(cloud_coverage=.64,cloud_base_meters=2300,precipitation_intensity=.37,ambient_light_scale=1.25,ground_fog_density=.073,rayleigh_scale=1.7,mie_scale=2.4,mie_anisotropy=.67).items():close(state['environment'][key],expected)
unchanged(start,state)
state=send('clouds-off',checks={'clouds':False});assert not state['environment']['clouds_enabled']
send('clouds-on',checks={'clouds':True})
state=send('select-snow',type=1);assert state['environment']['precipitation_type']=='snow';close(state['environment']['actual_local_snow'],3.7);close(state['environment']['actual_local_rain'],0)
state=send('precipitation-off',checks={'precipitation':False});close(state['environment']['actual_local_snow'],0)
send('precipitation-on',checks={'precipitation':True})
state=send('reference-date',dates={'reference':'2025-06-21 23:50:00'})
state=send('sync-enabled',checks={'sync':True});assert clock(state).startswith('2025-06-22T01:05:00') and not state['panel']['manual_enabled']
state=send('freeze-sync',checks={'sync':False});assert clock(state).startswith('2025-06-22T01:05:00') and state['panel']['manual_enabled']
state=send('manual-date',dates={'manual':'2025-07-03 10:20:30'});assert clock(state).startswith('2025-07-03T10:20:30')
state=send('invalid-date',dates={'manual':'2025-02-30 12:00:00'});assert clock(state).startswith('2025-07-03T10:20:30') and state['panel']['validation']
state=send('rain-preset',method='RainClicked');assert clock(state).startswith('2025-07-03T10:20:30');assert state['environment']['precipitation_type']=='rain';close(state['panel']['values'][2],75)
state=send('snow-preset',method='SnowClicked');assert clock(state).startswith('2025-07-03T10:20:30');assert state['environment']['precipitation_type']=='snow';close(state['panel']['values'][2],65)
state=send('night-preset',method='NightClicked');assert clock(state).startswith('2025-07-03T00:00:00') and not state['environment']['sync_to_data_time'];close(state['panel']['values'][3],.25)
state=send('day-preset',method='DayClicked');assert clock(state).startswith('2025-07-03T12:00:00');close(state['panel']['values'][0],30);assert not state['panel']['validation']
unchanged(start,state)
state=send('data-page',page='data');assert state['panel']['page']==0
state=send('environment-page',page='environment');assert state['panel']['page']==1
hashes=json.loads((OUT/'nc-before.json').read_text(encoding='utf8'))
assert all(hashlib.sha256((ROOT/k).read_bytes()).hexdigest()==v for k,v in hashes.items())
report={'passed':True,'nc_hashes_unchanged':True,'states':RESULTS}
(OUT/'runtime-panel-verification.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
print('RUNTIME_PANEL_VERIFICATION_PASSED',len(RESULTS),'states; all NC hashes unchanged')
