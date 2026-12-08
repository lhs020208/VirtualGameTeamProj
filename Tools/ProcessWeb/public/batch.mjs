import {operatorNumber,displayMetric} from './protocol.mjs';
import {webContext,sendCommand,reason,acknowledgeTransfer} from './manual.mjs';
import {emptyRecipe,decodeRecipe,grainKg,validDiameter,exceptionErrors,exceptionPreview} from './recipes.mjs';
import {pending,statusLabels} from './commands.mjs';
const $=id=>document.getElementById(id),make=(tag,text)=>{const x=document.createElement(tag);if(text!==undefined)x.textContent=text;return x;},fmt=v=>v===null||v===undefined?'확인 중':operatorNumber(v),mass=v=>{const m=displayMetric({unit:'kg',value:v,validity:Number.isFinite(v)?'valid':'unknown'},{mass:true});return m.text+' '+m.unit;};
let original=emptyRecipe(),files=[],loaded=null,editing=false,feedback='',lastBatch='',identity='';const fields=new Map(),intents=new Map();
const filePlaceholder='저장 레시피 선택(선택 사항)';
let reviewingStart=false;
let loadedDraft=false,appliedKey='',editVersion=0;
const countBasis=new Set();let grainEdited=false;
let lastDiameter,renderEpoch;
function loadedDiameter(k){
 if(!k)return null;
 const ctx=webContext(),p=ctx.packet;
 if(ctx.unavailable||p?.data_stale||p?.connection?.status!=='connected'||p?.envelope?.snapshot?.validity!=='valid')return null;
 const mm=p.envelope.control?.batch_workflow?.supplier_diameters_mm?.[k.charCodeAt(0)-97];
 return validDiameter(mm)?mm:null;
}
function needsReview(){
 return Object.entries(original.particle_settings??{}).some(([id,p])=>{
  const mm=loadedDiameter(id.slice(-1));
  return !mm||Math.fround(p.diameter_mm*.0005)!==Math.fround(mm*.0005);
 });
}
function refreshEquivalent(k){
 const mm=loadedDiameter(value('hopper-'+k)), grams=fields.get('target-'+k).input, n=fields.get('count-'+k).input;
 if(!mm){(countBasis.has(k)?grams:n).value='';return;}
 const one=grainKg(mm)*1000;
 if(countBasis.has(k)){const count=value('count-'+k);grams.value=Number.isSafeInteger(count)&&count>0?String(count*grainKg(mm)*1000):'';}
 else{const g=value('target-'+k);n.value=Number.isFinite(g)&&g>=0?String(Math.round(g/one)):'';}
}
function summary(text){
 try{
  const r=JSON.parse(text);
  const goals=r.materials.filter(m=>m.enabled!==false).map(m=>{
   const profile=r.particle_settings?.[m.hopper_id];
   const amount=r.mode==='a_full'||m.full_stock?'전량':profile?.target_basis==='count'?profile.target_count+'개':mass(m.target_kg)+' ± '+mass(m.tolerance_kg);
   return m.hopper_id.slice(-1).toUpperCase()+' '+amount;
  });
  const schedule=r.additive.enabled?(r.additive.scheduled?' · 첨가제 예약 '+fmt(r.additive.delay_s)+'초':' · 첨가제 초기 투입'):'';
  return (r.name?r.name+' · ':'')+goals.join(' → ')+' · '+fmt(r.mixing.target_rpm)+' RPM · 혼합 '+fmt(r.mixing.duration_s)+'초'+schedule;
 }catch{return '확인 대기';}
}
function field(id,label,{unit='',step=1,type='number',options=[],parent=$('recipe-fields')}={}){
 const box=make('div'),l=make('label',label),row=make('div'),input=make(options.length?'select':'input'),err=make('p');box.className='recipe-field';row.className='number-row';input.id='recipe-'+id;input.setAttribute('aria-label',label);l.htmlFor=input.id;
 if(options.length)for(const [v,t]of options){const o=make('option',t);o.value=v;input.append(o);}else{input.type=type==='check'?'checkbox':'text';if(type==='number')input.inputMode='decimal';}
 const f={input,box,err,initial:'',value:undefined,type};fields.set(id,f);
 if(type==='number'){for(const [sign,txt]of [[-1,'−'],[1,'+']]){const b=make('button',txt);b.type='button';b.setAttribute('aria-label',label+(sign<0?' 감소':' 증가'));b.onclick=()=>{const v=Number(input.value);if(input.value.trim()&&Number.isFinite(v)){input.value=String(Number((v+sign*step).toPrecision(15)));input.dispatchEvent(new Event('input'));}};if(sign<0)row.append(b);else{row.append(input,b,make('span',unit));}}}else row.append(input);
 input.addEventListener('keydown',e=>{if(e.key==='Enter')e.preventDefault();});input.addEventListener('wheel',e=>e.preventDefault(),{passive:false});input.addEventListener('input',()=>{if(id==='name'){render();return;}++editVersion;editing=true;editDose(id);render();});input.addEventListener('change',()=>{if(id!=='name'){++editVersion;editing=true;}render();});err.className='field-error';box.append(l,row,err);parent.append(box);
}
const slots=[...'abcdef'];
const suppliers=slots.map(k=>[k,'공급 '+k.toUpperCase()]);
const faultField=(key,title,options)=>field('fault-'+key,title,{...options,parent:$('exception-fields')});
faultField('kind','밸브·압력 고장',{type:'text',options:[['','밸브·압력 고장 없음'],['vt_open','밸브가 예기치 않게 열림'],['supply_pressure_drop','공급 압력 급락']]});
faultField('source','발생 조건 · 이번에 계량하는 공급원',{type:'text',options:suppliers});
faultField('target','고장 대상 공급호퍼',{type:'text',options:suppliers});
faultField('arrivals','이번 원료의 WH-101 도착 개수 이상',{unit:'개'});
faultField('duration','고장 지속 시간',{unit:'해석초',step:.1});
faultField('pressure','고장 중 적용할 압력',{unit:'kPa(g)',step:.1});
for(const [i,k] of slots.entries()){
 const row=make('fieldset');row.className='recipe-grid';row.append(make('legend',(i+1)+'번째 투입'));
 $('recipe-rows').append(row);
 const add=(id,label,options)=>field(id+'-'+k,label,{...options,parent:row});
 add('hopper','공급호퍼',{type:'text',options:[['','미지정'],...suppliers]});
 add('role','역할',{type:'text',options:[['material','일반 원료'],['additive','첨가제'],['off-material','일반 원료 · 미사용'],['off-additive','첨가제 · 미사용']]});
 add('amount','투입량',{type:'text',options:[['target','목표량'],['full','전량']]});
 add('name','원료 표시명',{type:'text'});
 add('count','목표 입자 수',{unit:'개'});add('target','목표 투입량',{unit:'g'});
 add('tolerance','허용오차 ±',{unit:'g',step:.1});
 const dock=make('div'),pair=make('p');
 dock.id='recipe-source-editor-'+k;pair.id='recipe-feed-pair-'+k;pair.className='pressure-pair';
 const goal=make('p');goal.id='recipe-goal-'+k;
 row.append(goal,dock,pair);

}
field('name','파일 저장 이름 (선택)',{type:'text',parent:$('recipe-save-name')});
field('c-scheduled','첨가제 예약 ON (OFF는 초기 투입)',{type:'check'});field('delay','혼합 시작 후 첨가제 투입 시각 N',{unit:'해석초',step:.1});field('rpm','혼합 목표 RPM',{unit:'RPM',step:1});field('duration','혼합 시간',{unit:'해석초',step:1});
const pressureFields=[
 ['feed-wh','공급 → WH-101 · 받는 칭량호퍼 목표 압력 (모든 공급 행 공통)','supply_to_weighing','weigher'],
 ['feed-rh','공급 중 RH-201 수취호퍼 흡입 압력 (경로 외 설정 · 0 kPa(g) = 대기압 · −1 kPa(g) = 모델의 최대 흡입 설정)','supply_to_weighing','receiver'],
 ['transfer-wh','보내는 WH-101 칭량호퍼 목표 압력','weighing_to_receiver','weigher']
];
const pressureParents={'feed-wh':'recipe-shared-pressure','feed-rh':'recipe-feed-receiver','transfer-wh':'recipe-transfer-fields'};
for(const [id,label] of pressureFields)field(id,label,{unit:'kPa(g)',step:.1,parent:$(pressureParents[id])});
field('receiver','RH-201 수취호퍼 흡입 압력',{unit:'kPa(g)',step:.1,parent:$('recipe-transfer-fields')});
for(const k of slots)field('pressure-'+k,'보내는 공급 '+k.toUpperCase()+' 목표 압력',{unit:'kPa(g)',step:.1,parent:$('recipe-unused-source-fields')});

function pressurePair(source,from,to){
 const signed=(n,unit)=>{
  if(!Number.isFinite(n))return '미확인';
  const text=operatorNumber(n);
  return (n>0&&!text.startsWith('<')?'+':'')+text+' '+unit;
 };
 const sender=source?'공급 '+source.toUpperCase():'WH-101 칭량',receiver=source?'WH-101 칭량':'RH-201 수취';
 return sender+' '+signed(from,'kPa(g)')+' → '+receiver+' '+signed(to,'kPa(g)')+' · 목표 차압 '+signed(from-to,'kPa');
}

function renderPressurePairs(){
 const docks=new Map(),weigher=value('feed-wh');
 for(const slot of slots){
  const source=value('hopper-'+slot),used=source&&!value('role-'+slot).startsWith('off-');
  const pair=$('recipe-feed-pair-'+slot),dock=$('recipe-source-editor-'+slot);
  pair.hidden=!used;
  pair.textContent=used?pressurePair(source,value('pressure-'+source),weigher):'';
  if(used&&!docks.has(source))docks.set(source,dock);
 }
 const unused=$('recipe-unused-source-fields');
 for(const source of slots){
  const box=fields.get('pressure-'+source).box,parent=docks.get(source)??unused;
  if(box.parentElement!==parent)parent.append(box);
 }
 $('recipe-other-pressures').hidden=!unused.childElementCount;
 $('recipe-transfer-pair').textContent=pressurePair(null,value('transfer-wh'),value('receiver'));
}
function editDose(id){
 if(id.startsWith('hopper-')){refreshEquivalent(id.slice(-1));return;}
 const match=/^(count|target)-([a-f])$/.exec(id);
 if(!match)return;
 const [,unit,k]=match;
 if(unit==='count')countBasis.add(k);
 if(unit==='target')countBasis.delete(k);
 grainEdited=true;
 refreshEquivalent(k);
}
function fill(r){++editVersion;loadedDraft=false;countBasis.clear();grainEdited=false;original=structuredClone(r);const e=r.exception_test;
 const vals={'fault-kind':e?.kind??'','fault-source':e?.supplier.slice(-1)??'a','fault-target':e?.kind==='supply_pressure_drop'?e.target.slice(-1):'a',
 'fault-arrivals':e?.wh_arrivals??3,'fault-duration':e?.duration_s??2,'fault-pressure':(e?.pressure_pa??-800)/1000,name:r.name,'c-scheduled':r.additive.scheduled,delay:r.additive.delay_s,rpm:r.mixing.target_rpm,duration:r.mixing.duration_s,receiver:r.hopper_pressure_targets.weighing_to_receiver.receiver/1000};for(const [id,,phase,axis] of pressureFields)vals[id]=r.hopper_pressure_targets[phase][axis]/1000;for(const k of 'abcdef'){vals['pressure-'+k]=(r.hopper_pressure_targets.supplier_feed_pa?.['supply-'+k]??r.hopper_pressure_targets.supply_to_weighing['supply-common'])/1000;const m=r.materials[slots.indexOf(k)], source=m?.hopper_id.slice(-1)??'';
 const profile=r.particle_settings?.[m?.hopper_id],mm=loadedDiameter(source);
 vals['hopper-'+k]=source;
 vals['amount-'+k]=m&&(m.full_stock||r.mode==='a_full')?'full':'target';
 vals['count-'+k]=profile?.target_count||(mm?Math.round((m?.target_kg??0)/grainKg(mm)):'');
 if(profile?.target_basis==='count')countBasis.add(k);
 vals['role-'+k]=(m?.enabled===false?'off-':'')+(m?.role??(m&&m.hopper_id===r.additive.hopper_id&&r.additive.enabled?'additive':'material'));
 const defaultName=(vals['role-'+k].endsWith('additive')?'첨가제 ':'원료 ')+source.toUpperCase();
 vals['name-'+k]=m&&m.display_name!==defaultName?m.display_name:'';
 vals['target-'+k]=(m?.target_kg??0)*1000;
 vals['tolerance-'+k]=(m?.tolerance_kg??0)*1000;
 }
 for(const [k,v]of Object.entries(vals)){const f=fields.get(k);if(f.type==='check')f.input.checked=v;else f.input.value=String(v);f.initial=f.input.value;f.value=v;}for(const k of 'abcdef')refreshEquivalent(k);$('diameter-review').checked=false;editing=false;}
const value=k=>{const f=fields.get(k);return f.type==='check'?f.input.checked:f.type==='number'?f.input.value.trim()===''?NaN:Number(f.input.value):f.input.value;};
// Unedited values use the exact decoded number, never a formatted display converted back to kg/Pa.
const preserved=(k,raw,scale=1)=>fields.get(k).input.value===fields.get(k).initial&&raw!==undefined?raw:value(k)/scale;
function collect(){
 const r=emptyRecipe();r.name=original.name;r.mode='hopper_sequence';r.version=3;
 const keys=slots.filter(k=>value('hopper-'+k));
 r.materials=keys.map(k=>{
  const id='supply-'+value('hopper-'+k),role=value('role-'+k),full=value('amount-'+k)==='full';
  const prior=original.materials[slots.indexOf(k)],old=prior?.hopper_id===id?prior:null;
  return {hopper_id:id,display_name:value('name-'+k)||(role.endsWith('additive')?'첨가제 ':'원료 ')+id.slice(-1).toUpperCase(),
   enabled:!role.startsWith('off-'),role:role.replace('off-',''),full_stock:full,
   target_kg:full?0:preserved('target-'+k,old?.target_kg,1000),tolerance_kg:full?0:preserved('tolerance-'+k,old?.tolerance_kg,1000)};
 });
 const active=r.materials.filter(m=>m.enabled),add=active.find(m=>m.role==='additive');
 r.feed_order=active.map(m=>m.hopper_id);
 const scheduled=!!add&&value('c-scheduled');
 r.additive={enabled:!!add,hopper_id:add?.hopper_id??'',scheduled,delay_s:scheduled?preserved('delay',original.additive.delay_s):0};
 r.mixing={target_rpm:preserved('rpm',original.mixing.target_rpm),duration_s:preserved('duration',original.mixing.duration_s)};r.hopper_pressure_targets.weighing_to_receiver.receiver=preserved('receiver',original.hopper_pressure_targets.weighing_to_receiver.receiver,.001);
 const old=original.hopper_pressure_targets,p=r.hopper_pressure_targets,sources={};
 let individual=!!old.supplier_feed_pa;
 for(const [id,,phase,axis] of pressureFields){
  p[phase][axis]=preserved(id,old[phase][axis],.001);
  if(p[phase][axis]!==old[phase][axis])individual=true;
 }
 p.supply_to_weighing['supply-common']=old.supply_to_weighing['supply-common'];
 for(const k of 'abcdef'){
  const id='supply-'+k;
  sources[id]=preserved('pressure-'+k,old.supplier_feed_pa?.[id]??p.supply_to_weighing['supply-common'],.001);
  if(sources[id]!==p.supply_to_weighing['supply-common'])individual=true;
 }
 if(individual){r.version=4;p.supplier_feed_pa=sources;}
 if(grainEdited||original.particle_settings){
  r.version=5;r.particle_settings={};
  for(const k of 'abcdef'){
   const id='supply-'+k,mm=loadedDiameter(k),m=r.materials.find(x=>x.hopper_id===id);
   const row=keys.find(slot=>value('hopper-'+slot)===k);
   const prior=original.particle_settings?.[id];
   const sameDiameter=validDiameter(mm)&&prior&&Math.fround(prior.diameter_mm*.0005)===Math.fround(mm*.0005);
   const counted=countBasis.has(row)&&m&&m.enabled&&!m.full_stock;
   const n=counted?value('count-'+row):0;
   r.particle_settings[id]={diameter_mm:sameDiameter?prior.diameter_mm:mm,target_count:n,target_basis:counted?'count':'mass'};
   if(counted){
    const same=sameDiameter&&prior.target_basis==='count'&&prior.target_count===n;
    m.target_kg=same?original.materials.find(e=>e.hopper_id===id).target_kg:n*grainKg(mm);
    m.tolerance_kg=0;
   }
  }
 }
 if(r.materials.some(m=>m.full_stock))r.version=6;
 else for(const m of r.materials)delete m.full_stock;
 const kind=value('fault-kind');
 if(kind){
  const f={kind,supplier:'supply-'+value('fault-source'),target:'VT',wh_arrivals:value('fault-arrivals'),duration_s:value('fault-duration')};
  if(kind==='supply_pressure_drop'){
   f.target='supply-'+value('fault-target');
   f.pressure_pa=preserved('fault-pressure',original.exception_test?.pressure_pa,.001);
  }
  r.base_version=r.version;r.version=7;r.exception_test=f;
 }
 return r;}
function validation(){let first='';for(const f of fields.values())f.err.textContent='';const fail=(k,s)=>{fields.get(k).err.textContent=s;first ||=s;};const r=collect();
 const fault=r.exception_test;
 const issues=exceptionErrors(r);
 for(const [key,why] of Object.entries(issues))fail('fault-'+key,why);
 $('exception-preview').textContent=Object.keys(issues).length?(fault?.kind==='vt_open'?'대상 · WH-101 출구 VT · ':'')+'입력값을 확인하세요.':fault?exceptionPreview(fault):'밸브·압력 고장 없음';
 const used=new Set();
 for(const k of slots){
  const source=value('hopper-'+k);
  if(!source)continue;
  if(used.has(source))fail('hopper-'+k,'같은 호퍼는 한 번만 지정하세요.');
  used.add(source);
  if(value('role-'+k).startsWith('off-')||value('amount-'+k)==='full')continue;
  const n=value('count-'+k),m=r.materials.find(m=>m.hopper_id==='supply-'+source);
  if((grainEdited||original.particle_settings)&&!loadedDiameter(source))first||='호퍼별 장입 지름 확인 대기';
  if(countBasis.has(k)&&(!Number.isSafeInteger(n)||n<1||n>1000000))fail('count-'+k,'1~1,000,000개 정수 입력');
  else fields.get('count-'+k).err.textContent=countBasis.has(k)?'확정 개수로 판정':Number.isFinite(n)?'질량 기준 · 예상 약 '+n+'개':'';
  if(!Number.isFinite(m.target_kg)||m.target_kg<=0)fail('target-'+k,'양수 목표량 필요');
  if(!Number.isFinite(m.tolerance_kg)||m.tolerance_kg<0||m.tolerance_kg>=m.target_kg)fail('tolerance-'+k,'허용오차는 0 이상, 목표량 미만');
 }
 if(!Number.isFinite(r.mixing.target_rpm)||r.mixing.target_rpm<=0||r.mixing.target_rpm>30)fail('rpm','0 초과 30 이하 RPM');if(!Number.isFinite(r.mixing.duration_s)||r.mixing.duration_s<=0)fail('duration','혼합 시간을 0초보다 크게 입력하세요.');if(r.additive.scheduled&&(!Number.isFinite(r.additive.delay_s)||r.additive.delay_s<0||r.additive.delay_s>=r.mixing.duration_s))fail('delay','0 이상, 혼합 시간 미만');for(const [id,,phase,axis] of pressureFields){
 const pa=r.hopper_pressure_targets[phase][axis];
 if(!Number.isFinite(pa)||pa < -1000||pa>(axis==='receiver'?0:1000))fail(id,axis==='receiver'?'−1~0 kPa(g) 범위':'−1~+1 kPa(g) 범위');
 }
 for(const [id,pa] of Object.entries(r.hopper_pressure_targets.supplier_feed_pa??{})){
  if(!Number.isFinite(pa)||Math.abs(pa)>1000)fail('pressure-'+id.slice(-1),'−1~+1 kPa(g) 범위');
 }
 const p=r.hopper_pressure_targets.weighing_to_receiver.receiver;if(!Number.isFinite(p)||p<-1000||p>0)fail('receiver','−1~0 kPa(g) 범위');if(!first)try{decodeRecipe(JSON.stringify(r),true);}catch(e){first=e.message;}if(needsReview()&&!$('diameter-review').checked)first||='환산된 목표 개수와 g를 확인하고 확인란을 선택하세요.';return {r,error:first};}
function operationReason(k){const ctx=webContext();const ownPending=ctx.records.some(r=>r.command?.kind===k&&pending(r.status));return ownPending?'현재 요청 처리 확인 중':reason('plant',k,0);}
async function send(k,extra={},intent=k){const scope=identity,version=editVersion;feedback='요청 접수 · 처리 확인 중';render();const r=await sendCommand(k,'plant',0,'none',extra);if(r&&identity===scope){intents.set(r.request_id,{intent,version});consume();}render();}
function consume(){const ctx=webContext();for(const r of ctx.records){if(!intents.has(r.request_id)||pending(r.status))continue;const {intent,version}=intents.get(r.request_id);intents.delete(r.request_id);feedback=`${statusLabels[r.status]??r.status} · ${r.message??''}`;
 if(r.status==='applied'&&r.data){if(intent==='recipe_list'){files=r.data.files??[];const selected=$('recipe-files').value;$('recipe-files').replaceChildren(make('option',filePlaceholder));$('recipe-files').firstChild.value='';for(const f of files){const o=make('option',f.name+(f.error?' · 파일 오류':''));o.value=f.file_id;$('recipe-files').append(o);}if(files.some(f=>f.file_id===selected))$('recipe-files').value=selected;if(r.data.truncated)feedback+=' · 목록 128개 한도';}
 if(intent==='recipe_load'){try{if(!webContext().packet?.envelope?.control?.batch_workflow?.sphere_exception_enabled)$('execution-mode').value='normal';fill(decodeRecipe(r.data.recipe_json));loadedDraft=true;loaded={file_id:r.data.file_id,file_version:r.data.file_version};feedback='불러오기 완료 · 편집값만 변경. 전체 적용 후 공정 화면에서 시작하세요.';}catch(e){feedback=e.message;}}
 if(intent==='recipe_save'){loaded={file_id:r.data.file_id,file_version:r.data.file_version};$('overwrite-confirm').checked=false;feedback='저장 완료 · 적용값·장비 상태는 바뀌지 않았습니다. 목록 새로고침으로 확인하세요.';}
 if(intent==='recipe_apply'){if(version===editVersion){editing=false;loadedDraft=false;appliedKey='';}feedback='레시피 적용됨 · 공정 화면에서 남은 시작 조건을 확인하세요.';}
 }
}}
function render(){if(!$('recipe-panel'))return;const ctx=webContext(),w=ctx.packet?.envelope?.control?.batch_workflow,b=ctx.packet?.envelope?.snapshot?.batch;const id=ctx.packet?.envelope?ctx.packet.envelope.run_id+'|'+ctx.packet.envelope.snapshot?.epoch:'';
 const fresh=ctx.packet?.connection.status==='connected'&&!ctx.packet?.data_stale&&!ctx.unavailable&&ctx.packet?.envelope?.snapshot?.validity==='valid';
 if(fresh&&id!==identity){
  identity=id;$('execution-mode').value=w?.sphere_exception_enabled?'exception':'normal';reviewingStart=false;appliedKey='';files=[];loaded=null;intents.clear();feedback='';
  fill(emptyRecipe());
  $('recipe-files').replaceChildren(new Option(filePlaceholder,''));
  $('overwrite-confirm').checked=false;
 }
 if(fresh)consume();
 if(fresh&&w?.applied_json&&appliedKey!==w.applied_json){
  if(!editing&&!loadedDraft){
   try{fill(JSON.parse(w.applied_json));}catch{feedback='현재 운전 설정을 읽을 수 없습니다.';}
  }
  appliedKey=w.applied_json;
 }
 renderPressurePairs();
 const sizes=[...'abcdef'].map(loadedDiameter), signature=sizes.join(',');
 if(signature!==lastDiameter||identity!==renderEpoch){lastDiameter=signature;renderEpoch=identity;$('diameter-review').checked=false;for(const k of 'abcdef')refreshEquivalent(k);}
 const review=needsReview();
 $('diameter-review-row').hidden=!review;
 $('recipe-common-diameter').textContent=(sizes.every(validDiameter)?'장입 지름 (mm)  '+sizes.map((mm,i)=>'ABCDEF'[i]+' '+fmt(mm)).join(' · '):'호퍼별 장입 지름 확인 대기')+(review?' · 저장 지름이 달라 목표를 다시 환산했습니다.':'');
 if(lastBatch!==w?.batch_id){$('abandon-confirm').checked=false;lastBatch=w?.batch_id;}
 for(const k of slots){
  const goal=$('recipe-goal-'+k),n=value('count-'+k),g=value('target-'+k),tol=value('tolerance-'+k);
  goal.hidden=!value('hopper-'+k);
  if(value('amount-'+k)==='full')goal.textContent='이 호퍼의 전량 · 배치 시작 시점 재고 기준';
  else if(countBasis.has(k))goal.textContent=Number.isSafeInteger(n)&&n>0&&n<=1000000?
    '정확히 '+n+'개 · 약 '+(Number.isFinite(g)?fmt(g)+' g':'미확인'):'목표 개수 확인 중';
  else goal.textContent=Number.isFinite(g)&&g>0&&Number.isFinite(tol)&&tol>=0&&tol<g?
    '목표 '+fmt(g)+' g · 허용오차 ±'+fmt(tol)+' g · 합격 범위 '+fmt(g-tol)+' ~ '+fmt(g+tol)+' g':'목표 질량·허용오차 확인 중';
 }
 const active=!!b?.active,locked=active||['requested','closing','pausing'].includes(b?.stop_stage),v=validation();
 for(const [k,f] of fields){
  const dose=/^(count|target|tolerance)-([a-f])$/.exec(k);
  const activeDose=dose&&value('hopper-'+dose[2])&&value('amount-'+dose[2])==='target';
  const choice=/^(name|role|amount)-([a-f])$/.exec(k);
  const faultFieldHidden=k.startsWith('fault-')&&k!=='fault-kind'&&(!v.r.exception_test||(['fault-target','fault-pressure'].includes(k)&&v.r.exception_test.kind!=='supply_pressure_drop'));
  f.box.hidden=faultFieldHidden||!!choice&&!value('hopper-'+choice[2])||!!dose&&(!activeDose||dose[1]==='tolerance'&&countBasis.has(dose[2]))||(k==='c-scheduled'||k==='delay')&&!v.r.additive.enabled;
  if(k.startsWith('name-')){const slot=k.slice(-1),source=value('hopper-'+slot);f.input.placeholder=source?(value('role-'+slot).endsWith('additive')?'첨가제 ':'원료 ')+source.toUpperCase():'';}
  f.input.disabled=locked||f.box.hidden||(k==='delay'&&!v.r.additive.scheduled)||!!dose&&(!activeDose||dose[1]==='tolerance'&&countBasis.has(dose[2]));
  for(const button of f.box.querySelectorAll('button'))button.disabled=f.input.disabled;
 }
 $('recipe-order').textContent='투입 순서 · '+v.r.feed_order.map(id=>id.slice(-1).toUpperCase()).join(' → ');
 $('applied-summary').textContent=fresh&&w?`${Number(w.recipe_revision)>0?'현재 적용':'현재 운전 설정'} · ${summary(w.applied_json)}${Number(w.recipe_revision)>0?' · r'+w.recipe_revision:''}`:'현재 적용값 확인 대기';$('recipe-applied-summary').textContent=$('applied-summary').textContent;
 if(fresh&&(editing||loadedDraft))$('applied-summary').textContent+=' · 편집값 미적용';
 $('execution-summary').textContent=w?.execution_json?summary(w.execution_json)+' · 배치 '+w.batch_id:'배치 시작 전 · 시작 시 실행값 확정';$('recipe-dirty').textContent=[
  loadedDraft?'편집 중 · '+original.name+' · 미적용':'',
  editing?'변경사항 미적용':'',
 ].filter(Boolean).join(' · ')||(fresh&&w?(Number(w.recipe_revision)>0?'편집값과 현재 적용값 일치':'현재 운전 설정'):'설정 확인 대기');

 const completed=fresh&&b?.stage==='complete'&&!b.active;
 // A transfer's transient complete flag no longer describes the process after mixer delivery.
 // Keep its record for diagnostics; current-state text follows the confirmed batch stage.
 const t=w?.transfer;$('transfer-progress').textContent=!fresh?'이송 상태 미확인':completed?'이송 종료 · 원료별 최종 혼합기 도착량은 아래 결과에서 확인하세요.':t?`이송 #${t.id} · ${t.complete?'완료':'진행/확인 중'} · 기준 ${mass(t.baseline_kg)} / 남은 ${mass(t.remaining_kg)} / 배관 ${mass(t.transit_kg)} / 수취 ${mass(t.arrived_kg)}`:'';acknowledgeTransfer(t?.complete&&fresh?{run_id:ctx.packet.envelope.run_id,epoch:ctx.packet.envelope.snapshot.epoch,sequence:ctx.packet.envelope.snapshot.sequence,batch_id:w.batch_id,transfer_id:t.id}:null);
 $('mix-progress').textContent=fresh&&w?.batch_id?`혼합 ${fmt(w.mixing_elapsed_s)} / ${fmt(w.mixing_duration_s)} 해석초 · 남은 ${fmt(w.mixing_remaining_s)}초`:'';$('additive-progress').textContent=fresh?(w?.additive_status??''):'';
 const set=(id,k,msg,extra='')=>{const why=operationReason(k)||extra;$(id).disabled=!!why;$(msg).textContent=why||'사용 가능 · 명시적으로 눌러 실행하세요.';};set('batch-start','batch_start','start-reason');set('batch-check','batch_check','check-reason');set('batch-resume','batch_resume','batch-resume-reason');set('batch-abandon','batch_abandon','abandon-reason',!$('abandon-confirm').checked?'대상 배치 포기 확인란을 선택하세요.':'');
 const why=operationReason('batch_start');
 const key=fresh?w?.start_input:'';
 const setup=fresh&&ctx.packet.envelope.snapshot.awaiting_operation_start&&!active&&b.stop_stage==='none'&&!w?.recovery?.pending&&!ctx.packet.envelope.snapshot.error&&!ctx.packet.envelope.control?.operator_warnings?.length;
 const dirty=editing||loadedDraft;
 const first=setup&&!reviewingStart&&!dirty&&Number(w?.recipe_revision)===0;
 const source=/^(?:count|target)-([a-f])$/.exec(key)?.[1];
 const action=key==='duration'?'혼합 시간 입력으로 이동':key==='rpm'?'혼합 RPM 입력으로 이동':key==='charge'?'초기 장입 설정 열기':source?'공급 '+source.toUpperCase()+' 목표 입력으로 이동':dirty?'레시피 검증·적용으로 이동':'② 이번 배치 목표 설정';
 $('start-settings').textContent=first?'① 초기 장입 확인':action;
 $('start-settings').hidden=!fresh||locked||w?.recovery?.pending||!(first||key||dirty);
 if(setup){
  const remaining=[...new Set([w?.start_condition,why].filter(Boolean))].join(' · ');
  const guide=!$('recipe-panel').hidden?(dirty?'편집값 미적용 · 레시피 검증·적용 후 ③ 시작 전 확인으로 이동하세요.':'저장 파일 없이 개별 목표를 입력할 수 있습니다.'):
   $('charge-panel').open?'현재 장입을 그대로 사용하려면 ② 이번 배치 목표 설정을 누르세요.':
   first?'자동 배치는 ① 초기 장입 확인부터 시작하세요. 수동 운전은 레시피 없이 시작할 수 있습니다.':
   (dirty?'편집값 미적용 · 자동 시작은 현재 적용값을 사용합니다. ':'')+(remaining||'시작 가능 · 적용된 목표량과 혼합 조건을 확인하고 자동 배치 시작을 누르세요.');
  $('stage-reason').textContent=guide;
  $('start-reason').textContent=first?guide:remaining||'시작 가능 · 현재 적용값으로 자동 배치를 시작합니다.';
 }
 const exceptionRun=$('execution-mode').value==='exception';
 let appliedRecipe;
 if(exceptionRun&&fresh&&w){try{appliedRecipe=JSON.parse(w.applied_json);}catch{}}
 const spheres=Boolean(w?.sphere_exception_enabled);
 const sphereBlock=!fresh?'최신 설비 상태 확인 중':operationReason(spheres?'sphere_off':'sphere_on');
 $('sphere-exception').checked=spheres;
 $('sphere-exception').disabled=Boolean(sphereBlock);
 $('sphere-status').textContent=sphereBlock||'레시피와 별도로 설정합니다. 운전 후 변경은 다음 초기 장입에 적용됩니다.';
 const preview=[spheres?'이물질 장입 · 공급 A·B에 지름 40 mm 구 각 1개':'',
  appliedRecipe?.exception_test||!spheres?exceptionPreview(appliedRecipe?.exception_test):''].filter(Boolean).join(' · ');
 if(!exceptionRun&&spheres){$('batch-start').disabled=true;$('start-reason').textContent='정상 실행을 하려면 예외 상황 시험에서 40 mm 구를 끄세요.';}
 $('execution-preview').textContent=exceptionRun?(fresh?preview:'현재 적용값 미확인'):'';
 $('batch-start').textContent=exceptionRun?'예외 상황 실행':'자동 배치 시작';
 if(exceptionRun){
  const blocked=operationReason('batch_start')||((fresh?w?.exception_start_reason:undefined)??'예외 시험 작업자 지원 미확인');
  $('batch-start').disabled=Boolean(blocked);
  $('start-reason').textContent=blocked||'예외 상황 실행 가능 · 적용된 조건을 확인한 뒤 시작하세요.';
 }
 const r=fresh?w?.recovery:w?.recovery?{...w.recovery,plan_confirmed:false,checked:false,reason:'최신 상태 확인 필요 · 연결과 데이터 갱신을 확인하세요.',movement_summary:'이전 확인값은 오래된 상태입니다. 최신 연결 후 상태 확인하세요.',materials:(w.recovery.materials??[]).map(m=>({...m,already_passed_kg:null,transit_kg:null,additional_supply_kg:null,remaining_transfer_kg:null}))}:null;let title=r?.checked?'재개 가능 · 현재 배치 확인 완료':r?.plan_confirmed?'배치 상태 확인 완료 · 재개 계획':r?.pending?'수동 조치 / 배치 상태 확인':r?.abandoned?'배치 포기 · 이력 보존':'정지 후 남은 양 재개';if(['requested','closing','pausing'].includes(b?.stop_stage))title='정지 확인 중';if(b?.stop_stage==='failed')title='전체 정지 실패 · 재시도 필요';$('recovery-panel').hidden=!r?.pending&&!r?.abandoned&&!['requested','closing','pausing','failed'].includes(b?.stop_stage);$('recovery-title').textContent=fresh?title:'정지·재개 상태 미확인';$('recovery-reason').textContent=!fresh?'연결과 최신 작업자 응답을 확인하세요.':b?.stop_stage==='failed'||['requested','closing','pausing'].includes(b?.stop_stage)?b.stop_reason:r?.pending?r.reason:r?.abandoned?'이전 배치를 재개하지 않습니다. 새 배치는 초기화와 시작 조건 확인이 필요합니다.':'전체 정지 후 보존된 배치가 있으면 상태를 확인합니다.';
 if(r?.pending&&!r.checked){
  $('batch-resume').disabled=true;
  const reason=$('batch-resume-reason');
  if(r.reason&&!reason.textContent.includes(r.reason))reason.textContent=[reason.textContent,r.reason].filter(Boolean).join(' · ');
 }
 const foreign=fresh&&r?.pending&&ctx.packet.envelope.control.operator_warnings?.find(a=>a.kind==='foreign');
 if(foreign){
  $('batch-resume-reason').textContent=foreign.observation+' · '+foreign.action;
  if(!['failed','requested','closing','pausing'].includes(b?.stop_stage))$('recovery-reason').textContent=foreign.observation;
 }
 $('movement-summary').textContent=r?.movement_summary??'배치 상태 확인 후 남은 양이 표시됩니다.';$('recovery-materials').replaceChildren(...(r?.materials??[]).map(m=>{const tr=make('tr');for(const x of [m.label,mass(m.already_passed_kg),mass(m.transit_kg),mass(m.additional_supply_kg),mass(m.remaining_transfer_kg)])tr.append(make('td',x));return tr;}));$('abandon-description').textContent=`대상 배치: ${w?.batch_id||'없음'}. 기록과 이미 투입된 원료는 보존하고 이 배치의 재개를 종료합니다.`;
 const select=files.find(f=>f.file_id===$('recipe-files').value);$('overwrite-target').textContent='덮어쓸 대상: '+(select?.name??'목록에서 선택하세요.');
 $('recipe-list').disabled=!!operationReason('recipe_list');$('recipe-load').disabled=!!operationReason('recipe_load')||!select;$('recipe-copy').disabled=locked||!w;$('recipe-library-reason').textContent=[select?'선택 파일 · '+select.name:'저장 레시피 미선택',operationReason('recipe_load')||select?.error].filter(Boolean).join(' · ');
 $('charge-reason').textContent='원료 준비에서 처음 담을 양을, 배치 목표에서 이번에 보낼 양을 정하세요.';
 const saveName=value('name');
 const nameOK=saveName.length>0&&saveName.trim()===saveName&&saveName.length<=80;
 fields.get('name').err.textContent=nameOK?'':'파일 저장 시 이름을 입력하세요.';
 const err=operationReason('recipe_apply')||v.error;$('recipe-apply').disabled=!!err;$('recipe-save-new').disabled=!!operationReason('recipe_save')||!!v.error||!nameOK;$('recipe-action-reason').textContent=err||'전체 검증 후 적용 · 재고와 입자 분해능은 시작 시 다시 확인';
 const overwriteWhy=operationReason('recipe_save')||v.error||(!nameOK?'저장할 이름을 확인하세요.':'')||(!loaded||loaded.file_id!==select?.file_id?'대상 레시피를 먼저 불러와 버전을 확인하세요.':!$('overwrite-confirm').checked?'대상 이름을 확인하고 덮어쓰기 확인란을 선택하세요.':'');$('recipe-overwrite').disabled=!!overwriteWhy;$('overwrite-reason').textContent=overwriteWhy;
 $('recipe-feedback').textContent=feedback;$('batch-feedback').textContent=!fresh?'현재 배치 상태 미확인 · 최신 작업자 응답을 기다리세요.':completed&&!['requested','closing','pausing','failed'].includes(b.stop_stage)?'배치 완료 · 최종 도착량과 계산 적용 RPM을 확인하세요. 이전 요청 결과는 명령 이력에 보존됩니다.':feedback;
}
function view(settings){$('recipe-panel').hidden=!settings;for(const e of document.querySelectorAll('.workspace,.request-panel,.results,.manual-toolbar,#batch-operation,#charge-panel,#charge-scale'))e.hidden=settings;if(settings)$('recipe-panel').scrollIntoView({block:'start'});else $('batch-operation').scrollIntoView({block:'start'});}
function targets(){view(true);render();}
function review(){reviewingStart=true;$('charge-panel').open=false;view(false);render();}
$('show-recipes').onclick=targets;
$('confirm-charge').onclick=targets;
$('start-settings').onclick=()=>{
 const w=webContext().packet?.envelope?.control?.batch_workflow;
 const key=w?.start_input;
 if($('start-settings').textContent==='① 초기 장입 확인'||key==='charge'){$('show-charge').click();return;}
 targets();
 const target=/^(count|target)-([a-f])$/.exec(key);
 const slot=target&&slots.find(k=>value('hopper-'+k)===target[2]);
 const field=fields.get(target?target[1]+'-'+slot:key)?.input||((editing||loadedDraft)?$('recipe-apply'):null);
 if(field&&!field.disabled){field.focus({preventScroll:true});field.scrollIntoView({block:'center'});}
};
for(const id of ['show-process','return-process'])$(id).onclick=review;
$('recipe-list').onclick=()=>send('recipe_list');$('recipe-load').onclick=()=>send('recipe_load',{file_id:$('recipe-files').value});$('recipe-files').onchange=()=>{$('overwrite-confirm').checked=false;render();};$('overwrite-confirm').onchange=$('abandon-confirm').onchange=render;
$('recipe-copy').onclick=()=>{try{const r=JSON.parse(webContext().packet.envelope.control.batch_workflow.applied_json);fill(r);feedback='현재 적용값 복사 · 편집값만 변경';render();}catch(e){feedback=e.message;}};
const config=()=>{const w=webContext().packet?.envelope?.control?.batch_workflow;return {recipe_revision:w?.recipe_revision,recipe_fingerprint:w?.recipe_fingerprint};};
$('show-charge').onclick=()=>{view(false);$('open-charge').click();};
$('recipe-charge').onclick=()=>{view(false);$('open-charge').click();};
$('recipe-apply').onclick=()=>{const v=validation();if(!v.error)send('recipe_apply',{...config(),recipe_json:JSON.stringify(v.r)});};$('recipe-save-new').onclick=()=>{const v=validation();if(!v.error)send('recipe_save',{recipe_json:JSON.stringify({...v.r,name:value('name')})});};$('recipe-overwrite').onclick=()=>{const v=validation();if(!v.error&&loaded&&$('overwrite-confirm').checked)send('recipe_save',{recipe_json:JSON.stringify({...v.r,name:value('name')}),...loaded,confirm:true});};
$('sphere-exception').onchange=()=>{const enabled=$('sphere-exception').checked;if(enabled)$('execution-mode').value='exception';send(enabled?'sphere_on':'sphere_off');};
$('execution-mode').onchange=()=>{if($('execution-mode').value==='normal'&&$('sphere-exception').checked&&!$('sphere-exception').disabled)send('sphere_off');else render();};
$('batch-start').onclick=()=>send('batch_start',{...config(),execution_mode:$('execution-mode').value});for(const [id,k]of [['batch-check','batch_check'],['batch-resume','batch_resume'],['batch-abandon','batch_abandon']])$(id).onclick=()=>{const w=webContext().packet?.envelope?.control?.batch_workflow;send(k,{batch_id:w?.batch_id,check_token:w?.recovery?.check_token,confirm:k==='batch_abandon'&&$('abandon-confirm').checked});};
$('diameter-review').onchange=render;
fill(emptyRecipe());document.addEventListener('process-control',render);render();
