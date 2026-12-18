"""Verify cloud morphology through the real runtime selector and preserve the data clock."""
import pathlib,json,time,uuid,hashlib
ROOT=pathlib.Path(__file__).resolve().parents[3]
OUT=ROOT/'Saved/BeijingEnvironment/visual-qa'
PREFIX='cloud-regression-'+uuid.uuid4().hex[:8]
RESULTS={}
def send(label,op='panel',**kwargs):
    identifier=PREFIX+'-'+label;request=OUT/'request.tmp'
    request.write_text(json.dumps(dict(id=identifier,op=op,**kwargs)),encoding='utf8');request.replace(OUT/'request.json')
    response=OUT/('response-'+identifier+'.json');deadline=time.monotonic()+15
    while not response.exists() and time.monotonic()<deadline:time.sleep(.1)
    assert response.exists(),label
    result=json.loads(response.read_text(encoding='utf8'));assert result.get('ok'),result
    RESULTS[label]=result['result'];return result['result']
def close(a,b):assert abs(a-b)<.0001,(a,b)
base=send('base','case',preset='day',view='sky',seconds=4500,values={'cloud_coverage':.6,'cloud_base_meters':1500})
for index,name,height in [(0,'cumulus',1.45),(1,'stratus',.18),(2,'stratocumulus',.65),(0,'cumulus',1.45),(1,'stratus',.18)]:
    state=send('select-'+str(len(RESULTS)),cloud_type=index)
    assert state['panel']['cloud_type']==index and state['environment']['cloud_type']==name
    close(state['environment']['cloud_layer_height_scale'],height)
    assert state['environment']['cloud_secondary_layer_enabled']==(index!=1)
    close(state['environment']['cloud_coverage'],.6);close(state['environment']['cloud_base_meters'],1500)
    assert state['environment']['local_datetime']==base['environment']['local_datetime']
    for k in ['input_signature','time_seconds','max_concentration','probe']:assert state['data'][k]==base['data'][k]
state=send('clouds-off',checks={'clouds':False});assert not state['panel']['cloud_type_enabled'] and state['environment']['cloud_type']=='stratus'
state=send('clouds-on',checks={'clouds':True});assert state['panel']['cloud_type_enabled'] and state['environment']['cloud_type']=='stratus'
for label,values,coverage,height in [('low',{'0':22,'1':500},.22,500),('high',{'0':86,'1':3000},.86,3000)]:
    state=send(label,values=values);assert state['environment']['cloud_type']=='stratus'
    close(state['environment']['cloud_coverage'],coverage);close(state['environment']['cloud_base_meters'],height)
state=send('rain',method='RainClicked');assert state['environment']['cloud_type']=='stratus' and state['environment']['precipitation_type']=='rain'
state=send('snow',method='SnowClicked');assert state['environment']['cloud_type']=='stratus' and state['environment']['precipitation_type']=='snow'
state=send('sync',checks={'sync':True});assert state['environment']['cloud_type']=='stratus'
send('unsync',checks={'sync':False})
state=send('night',method='NightClicked');assert state['environment']['cloud_type']=='stratus' and not state['environment']['sync_to_data_time']
state=send('day',method='DayClicked');assert state['environment']['cloud_type']=='stratus'
state=send('restore-comparison',values={'0':60,'1':1500})
state=send('reentered-stratus',cloud_type=1)
send('rich-cumulus',cloud_type=0)
state=send('rich-layers-off',checks={'clouds':False})
assert not state['environment']['cloud_secondary_layer_enabled']
state=send('rich-layers-on',checks={'clouds':True})
assert state['environment']['cloud_secondary_layer_enabled']
close(state['environment']['cloud_coverage'],.6);close(state['environment']['cloud_base_meters'],1500)
hashes=json.loads((OUT/'nc-before.json').read_text(encoding='utf8'))
assert all(hashlib.sha256((ROOT/k).read_bytes()).hexdigest()==v for k,v in hashes.items())
report={'passed':True,'nc_hashes_unchanged':True,'states':RESULTS}
(OUT/'cloud-types-verification.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
print('CLOUD_TYPES_VERIFICATION_PASSED',len(RESULTS),'states')
