import {webContext,sendCommand,reason} from './manual.mjs';
import {validDiameter} from './recipes.mjs';
import {commandLabels,pending} from './commands.mjs';

const el=id=>document.getElementById(id);
const steps=new Set(['scale_zero','scale_load','scale_remove','scale_finish']);
let identity='',edited=false,sending=false,receipt='';
const inputs=[],diameters=[],comparisons=[];
for(const letter of 'ABCDEF'){
 const row=document.createElement('label'),input=document.createElement('input'),unit=document.createElement('span'),summary=document.createElement('span');
 input.type='text';input.inputMode='numeric';input.id='charge-count-'+letter;input.autocomplete='off';
 unit.textContent='개';row.append('처음 담을 개수',input,unit);input.setAttribute('aria-label','공급 '+letter+' 처음 담을 개수');
 input.oninput=()=>{edited=true;render();};
 const sizeRow=document.createElement('label'),size=document.createElement('input');
 size.type='text';size.inputMode='decimal';size.id='charge-diameter-'+letter;size.autocomplete='off';
 sizeRow.append('입자 지름',size,'mm');size.setAttribute('aria-label','공급 '+letter+' 입자 지름');size.oninput=()=>{edited=true;render();};diameters.push(size);
 const group=document.createElement('fieldset'),name=document.createElement('legend');name.textContent='공급 '+letter;
 group.append(name,row,sizeRow,summary);el('charge-rows').append(group);inputs.push(input);comparisons.push(summary);
}
function state(){
 const ctx=webContext(),e=ctx.packet?.envelope,s=e?.snapshot;
 const fresh=ctx.packet?.connection.status==='connected'&&!ctx.unavailable&&!ctx.packet?.data_stale&&s?.validity==='valid';
 return {ctx,e,s,w:fresh?e.control?.batch_workflow:null};
}
function draft(){
 const values=inputs.map(i=>/^\d+$/.test(i.value.trim())?Number(i.value):NaN);
 return values.every(n=>Number.isInteger(n)&&n>=0&&n<=100000)?values:null;
}
function render(){
 const {ctx,e,s,w}=state(),key=e&&s?e.run_id+'|'+s.epoch:'';
 const changed=key!==identity;
 if(changed){identity=key;edited=false;}
 const applied=inputs.map((_,i)=>{
  const m=s?.equipment.find(v=>v.id==='supply-'+'abcdef'[i])?.metrics.initial_particles;
  return w&&m?.validity==='valid'&&Number.isInteger(m.value)?m.value:null;
 });
 inputs.forEach((input,i)=>{
  if(changed||(!edited&&document.activeElement!==input))input.value=applied[i]??'';
  comparisons[i].textContent=w?.charge_comparison?.[i]??'현재 장입·재고·목표 확인 대기';
 });
 diameters.forEach((input,i)=>{if(changed||(!edited&&document.activeElement!==input))input.value=w?.supplier_diameters_mm?.[i]??'';});
 const mode=el('charge-mode');
 if(changed||!edited)mode.value=w?.simulation_mode??'';
 const whyMode=reason('plant','particle_charge',0);
 mode.disabled=!!whyMode;
 el('charge-model').textContent='호퍼별 지름과 처음 담을 개수를 정하세요. 이번에 보낼 양은 배치 레시피에서 설정하세요.';
 const sizes=diameters.map(input=>Number(input.value));
 const counts=draft(),sum=a=>a.reduce((n,v)=>n+v,0)+'개';
 el('charge-total').textContent='편집 합계 '+(counts?sum(counts):'확인 필요')+' · 적용 합계 '+(applied.includes(null)?'미확인':sum(applied));
 const record=ctx.records.find(r=>r.request_id===receipt);
 const wait=sending||record&&pending(record.status);
 const why=reason('plant','particle_charge',0)||(!sizes.every(validDiameter)?'각 호퍼 지름은 2 mm 이상 20 mm 미만입니다.':'')||(!counts?'호퍼별 0~100,000개 정수를 입력하세요.':'');
 el('charge-apply').disabled=!!(why||wait);
 el('charge-apply-reason').textContent=[why,record?.command?.kind==='particle_charge'?record.message:''].filter(Boolean).join(' · ');
 const next=w?.scale_next,scaleWhy=steps.has(next)?reason('plant',next,0):'WH-101 최신 계량 확인 단계를 기다리세요.';
 el('scale-status').textContent=w?.scale_status??'WH-101 최신 입자 수·질량 확인 대기';
 el('scale-advance').textContent=steps.has(next)?commandLabels[next]:'빈 호퍼 0 g 확인';el('scale-advance').disabled=!!(scaleWhy||wait);
 el('scale-cancel').disabled=!!reason('plant','scale_cancel',0)||!!wait;
 el('scale-reason').textContent=scaleWhy||'선택 사항 · 배치 시작 조건은 유지됩니다.';
}
async function issue(kind,extra={}){
 if(sending)return;
 sending=true;render();
 try{const result=await sendCommand(kind,'plant',0,'none',extra);receipt=result?.request_id??'';}
 finally{sending=false;render();}
}
el('open-charge').onclick=()=>{el('charge-panel').open=true;el('charge-panel').scrollIntoView({block:'start'});};
el('charge-mode').onchange=()=>{edited=true;render();};
el('charge-clear').onclick=()=>{edited=true;for(const input of inputs)input.value='0';render();};
el('charge-apply').onclick=()=>{
 const {w}=state(),counts=draft();if(w&&counts&&!el('charge-apply').disabled)issue('particle_charge',{counts,diameters_mm:diameters.map(input=>Number(input.value)),...(el('charge-mode').value?{simulation_mode:el('charge-mode').value}:{}),recipe_revision:w.recipe_revision,recipe_fingerprint:w.recipe_fingerprint});
};
el('scale-advance').onclick=()=>{const {w}=state();if(steps.has(w?.scale_next)&&!el('scale-advance').disabled)issue(w.scale_next);};
el('scale-cancel').onclick=()=>issue('scale_cancel');
document.addEventListener('process-control',render);
render();
