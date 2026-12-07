import {webContext,sendCommand,reason} from './manual.mjs';
import {operatorNumber} from './protocol.mjs';
import {validDiameter} from './recipes.mjs';
import {commandLabels} from './commands.mjs';

const el=id=>document.getElementById(id);
const steps=new Set(['scale_zero','scale_load','scale_remove','scale_finish']);
let identity='',sending=false,receipt='',expected=null,feedback='';
const inputs=[],diameters=[],comparisons=[],touched=new Set();
const decimal=text=>/^[+]?(?:\d+(?:\.\d*)?|\.\d+)(?:e[+-]?\d+)?$/i.test(text.trim())?Number(text):NaN;
function field(letter,isCount){
 const group=document.createElement('div'),label=document.createElement('label'),input=document.createElement('input');
 const title=isCount?'처음 담을 개수':'입자 지름';
 group.className='charge-field';input.type='text';input.inputMode=isCount?'numeric':'decimal';
 input.id='charge-'+(isCount?'count-':'diameter-')+letter;input.autocomplete='off';
 label.htmlFor=input.id;label.textContent=title;input.setAttribute('aria-label','공급 '+letter+' '+title);
 input.oninput=()=>{touched.add(input);feedback='';render();};
 function step(direction){
  const b=document.createElement('button');b.type='button';b.textContent=direction>0?'+':'−';
  b.setAttribute('aria-label',letter+' '+title+(direction>0?' 증가':' 감소'));
  b.onclick=()=>{const n=decimal(input.value);if(!Number.isFinite(n)){input.focus();return;}
   const next=isCount?n+direction:Number((n+direction*.1).toPrecision(15));
   if(isCount?Number.isInteger(next)&&next>=0&&next<=100000:validDiameter(next)){input.value=String(next);input.oninput();}
  };return b;
 }
 group.append(label,step(-1),input,step(1),isCount?'개':'mm');
 (isCount?inputs:diameters).push(input);return group;
}
for(const letter of 'ABCDEF'){
 const row=document.createElement('div'),name=document.createElement('strong'),summary=document.createElement('small');
 row.className='charge-row';name.textContent='공급 '+letter;summary.id='charge-comparison-'+letter;
 row.append(name,field(letter,true),field(letter,false),summary);el('charge-rows').append(row);comparisons.push(summary);
}
new ResizeObserver(([entry])=>document.documentElement.style.setProperty('--charge-header',entry.target.offsetHeight+'px')).observe(document.querySelector('header.top'));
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
 if(w&&changed){identity=key;touched.clear();if(!expected)feedback='';}
 const applied=inputs.map((_,i)=>{
  const m=s?.equipment.find(v=>v.id==='supply-'+'abcdef'[i])?.metrics.initial_particles;
  return w&&m?.validity==='valid'&&Number.isInteger(m.value)?m.value:null;
 });
 const mode=el('charge-mode');
 const sync=(input,value)=>{if(w&&(changed||(!touched.has(input)&&document.activeElement!==input))&&input.value!==String(value??''))input.value=value??'';};
 sync(mode,w?.simulation_mode);
 const sizes=w?.supplier_diameters_mm??[],errors=[];
 for(const [i,input] of inputs.entries()){
  const size=diameters[i],name='공급 '+'ABCDEF'[i];sync(input,applied[i]);sync(size,sizes[i]);
  const v=Number(input.value),mm=decimal(size.value);
  const countError=!/^\d+$/.test(input.value.trim())||v>100000;
  const sizeError=!validDiameter(mm);
  input.setAttribute('aria-invalid',String(!!w&&countError));size.setAttribute('aria-invalid',String(!!w&&sizeError));
  const dirty=!!w&&(v!==applied[i]||mm!==sizes[i]);
  const issue=[countError?'처음 담을 개수는 0~100,000 사이의 정수를 입력하세요.':'',sizeError?'입자 지름은 2 mm 이상 20 mm 미만을 입력하세요.':''].filter(Boolean).join(' ');
  if(w&&issue)errors.push(name+' · '+issue);
  input.setAttribute('aria-describedby',comparisons[i].id);size.setAttribute('aria-describedby',comparisons[i].id);
  comparisons[i].parentNode.dataset.dirty=String(dirty);
  comparisons[i].textContent=!w?'현재 장입 확인 대기':issue?name+' · '+issue:dirty?
   '미적용 · '+name+' 변경 예정 · '+applied[i]+' → '+v+'개 / '+operatorNumber(sizes[i])+' → '+operatorNumber(mm)+' mm':
   w.charge_comparison?.[i]??'현재 장입 확인 대기';
 }
 const counts=draft(),sum=a=>a.reduce((n,v)=>n+v,0)+'개';
 el('charge-total').textContent='편집 합계 '+(counts?sum(counts):'확인 필요')+' · 적용 합계 '+(applied.includes(null)?'미확인':sum(applied));
 const record=ctx.records.find(r=>r.request_id===receipt);
 if(expected&&w&&receipt){
  // Applying a charge rebinds the actor and may rotate run_id. The bridge
  // carries the original command receipt in the first new worker snapshots.
  const ack=e.control.results?.find(r=>r.request_id.toLowerCase()===receipt.toLowerCase()&&r.epoch===expected.epoch);
  const nextEpoch=BigInt(s.epoch)===BigInt(expected.epoch)+1n;
  const reloaded=e.run_id!==expected.run||s.epoch!==expected.epoch;
  if(ctx.packet.server_id!==expected.server||(reloaded&&(!nextEpoch||!ack))){
   expected=null;feedback='실행 변경 · 현재 장입값을 확인하세요.';
  }else if(ack?.status==='applied'&&nextEpoch&&applied.every(n=>n!=null)&&sizes.length===applied.length){
   const match=expected.counts.every((v,i)=>v===applied[i]&&Math.abs(expected.sizes[i]-sizes[i])<.000002)&&expected.mode===w.simulation_mode;
   feedback=match?'적용 완료 · 해석기에서 개수와 지름을 확인했습니다.':'장입 결과 불일치 · 호퍼별 적용값을 확인하세요.';
   if(match&&ack.message?.includes('저장에 실패'))feedback+=' '+ack.message;
   expected=null;
  }else if(['failed','rejected'].includes(ack?.status)||(!ack&&['rejected','failed','unknown'].includes(record?.status))){
   feedback=ack?.message||record.message;expected=null;
  }
 }
 const wait=sending||!!expected;
 const why=reason('plant','particle_charge',0)||errors[0]||'';
 el('charge-apply').disabled=!!(why||wait);
 mode.disabled=wait;
 el('charge-apply-reason').textContent=[expected?'적용 중 · 새 장입값 확인 중':feedback,why].filter(Boolean).join(' · ');
 const next=w?.scale_next,scaleWhy=steps.has(next)?reason('plant',next,0):'WH-101 최신 계량 확인 단계를 기다리세요.';
 el('scale-status').textContent=w?.scale_status??'WH-101 최신 입자 수·질량 확인 대기';
 el('scale-advance').textContent=steps.has(next)?commandLabels[next]:'빈 호퍼 0 g 확인';el('scale-advance').disabled=!!(scaleWhy||wait);
 el('scale-cancel').disabled=!!reason('plant','scale_cancel',0)||!!wait;
 el('scale-reason').textContent=scaleWhy||'선택 사항 · 배치 시작 조건은 유지됩니다.';
}
async function issue(kind,extra={}){
 if(sending)return;
 sending=true;render();
 try{const result=await sendCommand(kind,'plant',0,'none',extra);if(kind==='particle_charge'){receipt=result?.request_id??'';if(!receipt){expected=null;feedback='요청 미접수 · 현재 조작 조건을 확인하세요.';}}}
 finally{sending=false;render();}
}
el('charge-panel').addEventListener('toggle',()=>{
 if(el('charge-panel').open)el('charge-panel').scrollIntoView({block:'start'});
});
el('open-charge').onclick=()=>{el('charge-panel').open=true;el('charge-rows').scrollTop=0;el('charge-panel').scrollIntoView({block:'start'});};
el('charge-mode').onchange=()=>{touched.add(el('charge-mode'));render();};
el('charge-clear').onclick=()=>{for(const input of inputs){input.value='0';touched.add(input);}render();};
el('charge-apply').onclick=()=>{
 const {w,e,s}=state(),counts=draft();if(!w||!counts||el('charge-apply').disabled)return;
 receipt='';expected={server:webContext().packet.server_id,run:e.run_id,epoch:s.epoch,counts,sizes:diameters.map(input=>decimal(input.value)),mode:el('charge-mode').value};
 issue('particle_charge',{counts,diameters_mm:diameters.map(input=>Number(input.value)),...(el('charge-mode').value?{simulation_mode:el('charge-mode').value}:{}),recipe_revision:w.recipe_revision,recipe_fingerprint:w.recipe_fingerprint});
};
el('scale-advance').onclick=()=>{const {w}=state();if(steps.has(w?.scale_next)&&!el('scale-advance').disabled)issue(w.scale_next);};
el('scale-cancel').onclick=()=>issue('scale_cancel');
document.addEventListener('process-control',render);
render();
