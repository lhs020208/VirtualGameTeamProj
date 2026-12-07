import './transfer-pressure.mjs';
import './batch.mjs';
import './charge.mjs';
import {updateManual} from './manual.mjs';
import {BrowserCursor,displayMetric,operatorNumber,operatorText} from './protocol.mjs';
const $=id=>document.getElementById(id),cursor=new BrowserCursor();let packet=null,selected='receiver',unavailable='',controller=null,stopped=false,timer;
const labels={discharge_air:'배출 보조 공기 유량',vacuum_isolated:'상부 진공관',vacuum_active:'진공 이젝터',target:'목표량',final:'확정 계량량',connector_mass:"선택 공급 연결부 잔량",connector_particles:"선택 공급 연결부 입자 수",valve_requested:'밸브 요청 상태',valve_applied:'밸브 실제 적용 상태',mass:'현재 모델 질량',load_cell:'가상 로드셀',particles:'현재 입자 수',initial_particles:'초기 장입 입자 수',pressure_requested:'호퍼 요청 압력',pressure_applied:'호퍼 적용 압력 설정',weigher_pressure_applied:'칭량호퍼 적용 압력 설정',valve_before:'밸브 직전 압력 · 모델 추정',valve_after:'밸브 직후 압력 · 모델 추정',valve_difference:'밸브 앞뒤 구간 차압 · 모델 추정 (직전 − 직후)',flow:'계산 이송 유량',purge_requested:'연결부 공기 요청',purge_applied:'연결부 공기 실제 적용',purge_pressure_requested:'연결부 공기 요청 압력',purge_pressure_applied:'연결부 공기 적용 압력',purge_flow:'하류 독립 공기 유량',rpm_target:'목표 RPM',rpm_applied:'계산 적용 RPM'};
const unknown={value:null,unit:'kg',validity:'unknown',source:'모델 계산값',reason:'확정 상태 수신 대기'};
const blank=()=>[...Array.from({length:6},(_,i)=>({id:`supply-${String.fromCharCode(97+i)}`,kind:'supplier',label:`공급 ${String.fromCharCode(65+i)}`,metrics:{mass:unknown}})),...['weigher','receiver','mixer'].map((kind,i)=>({id:kind,kind,label:['칭량호퍼 WH101','수취호퍼 RH-201','혼합기 MX-301'][i],metrics:{mass:unknown}}))];
function el(tag,cls,text){const e=document.createElement(tag);if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e;}
function show(m,key){
 if(key==='load_cell'&&m?.unit==='kg'&&m.validity==='valid'&&Number.isFinite(m.value))return {text:operatorNumber(m.value*1000),unit:'g'};
 return displayMetric(m,{mass:m?.unit==='kg',key});}
function textValue(m){const v=show(m);return `${v.text}${v.unit?' '+v.unit:''}`;}
const valveDriveFields = {
 valve_angle:'실제 밸브 각도', valve_power:'소비전력', valve_torque:'구동 토크', valve_energy:'누적 에너지'
};
const mixerDriveFields = {
 rpm_target:'목표 RPM', rpm_applied:'실제 RPM',
 motor_power:'소비전력', motor_torque:'구동 토크', contact_torque:'접촉 토크', motor_energy:'누적 에너지', motor_trip:'과부하 상태'
};
function unavailableReading(){
 if(unavailable || packet?.connection.status==='disconnected')return '연결 끊김';
 if(packet?.data_stale || packet?.envelope?.snapshot?.validity==='stale')return '오래된 값';
 if(packet?.envelope?.snapshot?.validity!=='valid')return '미확인';
 return '';
}
function driveReading(metrics,key){
 const missing=unavailableReading();
 if(missing)return missing;
 const {text,unit}=show(metrics[key],key);
 if(metrics[key]?.validity!=='valid' || !unit)return text;
 return unit==='°' ? text+unit : text+' '+unit;
}
function valveCaption(e){
 const missing=unavailableReading();
 if(missing)return '현재 위치 미확인';
 if(e.valve_caption)return e.valve_caption;
 const m=e.metrics;
 // Older drive snapshots carry the worker's endpoint confirmation in the angle reason.
 const legacy=m.valve_angle?.validity==='valid'?m.valve_angle.reason:'';
 const position=e.valve_position??({'열림':'open','닫힘':'closed','과부하 정지':'tripped'})[legacy];
 if(position==='tripped')return '과부하 정지';
 if(position==='closed')return m.valve_requested?.validity==='valid'&&m.valve_requested.value===1?'열기 요청 · 현재 닫힘':'닫힘';
 if(position==='open')return m.valve_requested?.validity==='valid'&&m.valve_requested.value===0?'닫기 요청 · 현재 열림':'완전 열림';
 if(!m.valve_angle && !position)return show(m.valve_applied).text;
 if(m.valve_angle?.validity!=='valid')return show(m.valve_angle).text;
 const request=m.valve_requested;
 let motion='회전 중';
 if(position==='opening' || position==='closing')motion=position==='opening'?'여는 중':e.metered_closing===true?'계량을 위해 닫는 중':'닫는 중';
 else if(request?.validity==='valid')motion=request.value?'여는 중':'닫는 중';
 return motion+' '+driveReading(m,'valve_angle');
}
function renderDrive(e){
 const panel=$('drive-values'),fields=e?.kind==='mixer'?mixerDriveFields:valveDriveFields;
 const rows=Object.entries(fields).map(([key,label])=>{
  const row=el('div','drive-reading');
  row.dataset.metric=key;
  row.append(el('dt','',label),el('dd','',driveReading(e?.metrics??{},key)));
  return row;
 });
 panel.replaceChildren(...rows);
}
// Acknowledgement belongs to this view. There is no command transport on this path.
const readWarnings=new Set();
let warningLayout='';
function currentWarnings(){return packet?.envelope?.control?.operator_warnings??[];}
function renderWarnings(){
 const warnings=currentWarnings(),stale=!!unavailableReading();
 const panel=$('operator-warnings'),ids=new Set(warnings.map(w=>w.occurrence));
 for(const id of readWarnings)if(!ids.has(id))readWarnings.delete(id);
 const layout=JSON.stringify([warnings,stale,[...readWarnings]]);
 if(warningLayout===layout)return;
 warningLayout=layout;
 panel.hidden=!warnings.length;
 panel.replaceChildren(...warnings.map(w=>{
  const row=el('div','process-warning');
  const open=el('button','warning-link',(stale?'마지막 확인 · ':'공정 경고 · ')+w.label+' · '+operatorText(w.observation));
  open.type='button';
  open.onclick=()=>{
   if($('recipe-panel')&&!$('recipe-panel').hidden)$('show-process').click();
   selected=w.equipment;render();
   $('detail-title').scrollIntoView({block:'nearest'});
  };
  const ack=el('button','warning-ack',readWarnings.has(w.occurrence)?'읽음':'경고 확인');
  ack.type='button';ack.disabled=readWarnings.has(w.occurrence);
  ack.onclick=()=>{readWarnings.add(w.occurrence);renderWarnings();};
  row.append(open,ack,el('p','',stale?'현재 상태 미확인 · 최신 작업자 응답을 확인하세요.':operatorText(w.state+' · '+w.action)));
  return row;
 }));
}
// Keep the exact editable DOM value. An unfocused field may paint a shorter equivalent.
function refreshNumericPreviews(){
 for(const input of document.querySelectorAll('input[inputmode="decimal"],input[inputmode="numeric"]')){
  let wrap=input.parentElement;
  if(!wrap.classList.contains('numeric-preview')){
   if(document.activeElement===input)continue;
   const container=el('span','numeric-preview');
   input.before(container);container.append(input,el('span','rounded-value'));wrap=container;
  }
  const raw=input.value.trim(),n=Number(raw),out=wrap.lastElementChild;
  const value=raw&&Number.isFinite(n)?operatorNumber(n):'';
  out.textContent=value;out.setAttribute('aria-hidden','true');
  wrap.classList.toggle('shortened',!!value&&value!==raw);
 }
}
let lastTrial;
function renderTrial(s){
 const env=packet?.envelope,w=env?.control?.batch_workflow,v=w?.trial_view;
 const fresh=packet?.connection?.status==='connected'&&!unavailableReading();
 const bound=packet?.connection?.status==='connected'&&s;
 if(lastTrial&&bound&&(lastTrial.run!==env.run_id||lastTrial.view.epoch!==s.epoch||
    (w&&lastTrial.view.batch_id!==w.batch_id)))lastTrial=null;
 const matched=v&&s&&v.epoch===s.epoch&&v.sequence===s.sequence&&v.batch_id===w.batch_id&&
    Number.isFinite(v.sim_s)&&Array.isArray(v.labels)&&Array.isArray(v.result)&&Array.isArray(v.normal)&&
    v.labels.length===v.result.length&&(v.normal.length===0||v.normal.length===v.result.length);
 const live=fresh&&matched;
 // A reload can receive the relay's last publication while the producer is offline.
 if(matched&&(live||!lastTrial))lastTrial={run:env.run_id,view:v};
 const h=lastTrial?.view;
 $('trial-headline').hidden=!h;
 const focus=h&&[h.equipment,'weigher','supply-'+'abcdef'[h.supplier]].includes(selected);
 $('trial-details').hidden=!focus;
 if(!h)return;
 const last='현재 상태 미확인 · 마지막 관측 '+operatorNumber(h.sim_s)+' 해석초';
 $('trial-headline').textContent=live?h.headline:last;
 if(!focus)return;
 $('trial-info').textContent=live?h.details:last;
 $('trial-events').textContent=h.timeline;
 $('trial-proof').textContent=h.proof;
 $('trial-compare-note').textContent=h.comparison_note;
 const comparison=h.normal.length>0;
 const row=(tag,values)=>{const r=el('tr');for(const value of values)r.append(el(tag,'',value));return r;};
 $('trial-columns').replaceChildren(row('th',['계량 결과',...(comparison?['정상 실행']:[]),h.mode==='exception'?'예외 실행':'정상 실행']));
 $('trial-rows').replaceChildren(...h.labels.map((label,i)=>row('td',[label,...(comparison?[h.normal[i]]:[]),h.result[i]])));
}
function render(){
 const s=packet?.envelope?.snapshot,old=!!unavailable||packet?.data_stale||s?.validity==='stale';document.body.classList.toggle('data-old',!!s&&old);
 $('mock-badge').hidden=!packet?.mock;
 const cs=unavailable?'disconnected':packet?.connection.status??'waiting';const connected=cs==='connected';
 $('connection').className='badge '+(connected?'connected':['disconnected','ambiguous'].includes(cs)?'disconnected':'waiting');
 $('connection').textContent=connected?'통신 연결':cs==='disconnected'?'연결 끊김':cs==='ambiguous'?'대상 확인 필요':'연결 대기';
 const stopTitle={requested:'전체 정지 요청됨',closing:'전체 정지 확인 중',pausing:'계산 일시정지 확인 중',failed:'전체 정지 실패 · 재시도 필요'}[s?.batch.stop_stage];
 const standby=connected&&!old&&s?.validity==='valid'&&s.awaiting_operation_start&&!s.batch.active&&s.batch.stop_stage==='none';
 const manualTitle=s?.batch.stage==='idle'&&s.execution==='running'?'계산 실행 중 · 자동 배치 대기':null;
 const startupTitle=standby?'설정 대기 · 운전 시작 전':s?.execution==='initializing'?'설비 준비 중':null;
 $('stage').textContent=connected&&!old&&s?.execution==='initializing'?'설비 준비 중':s&&unavailableReading()?'현재 단계 미확인':s?(stopTitle??startupTitle??manualTitle??s.batch.label??s.batch.stage):'언리얼 연결 대기';
 $('stage-reason').textContent=s&&unavailableReading()?'연결과 최신 작업자 응답을 확인하세요.':s?(stopTitle?s.batch.stop_reason:standby?'자동 배치는 ① 초기 장입 확인부터 시작하세요. 수동 운전은 레시피 없이 시작할 수 있습니다.':s.batch.dose_status||s.batch.reason):'지정된 해석 Actor의 확정 상태가 도착하면 표시합니다.';
 $('simulation-time').textContent=s&&s.simulation_seconds!==null?new Intl.NumberFormat('ko-KR',{maximumFractionDigits:3}).format(s.simulation_seconds):'—';
 const execution={running:'계산 실행 중',paused:'계산 일시정지',initializing:'설비 준비 중',pauserequested:'일시정지 확인 중',resumerequested:'재개 확인 중',fault:'계산 오류',unavailable:'계산 상태 미확인'};
 $('execution').textContent=s?(startupTitle??execution[s.execution]??s.execution)+(packet?.simulation_progress==='not_advancing'?' · 해석 시간 진행 미확인':''):'계산 상태 미확인';
 $('owner').textContent=s?'언리얼 · 웹은 조회 전용':'언리얼 · 조회 연결 대기';
 const error=s?.error||((s?.validity==='error'||s?.execution==='fault')?'작업자 데이터 오류 · 상세 사유 미제공':'');let title=unavailable||packet?.connection.reason||'언리얼 연결 대기',action=packet?.connection.next_action||'로컬 서버와 대상 레벨 연결 설정을 확인하세요.';
 if(connected&&!error&&!old){title=s?.execution==='paused'?'통신 정상 · 계산 일시정지':'확정 스냅샷 조회 중';action='장비를 선택하고 제어권을 가져온 뒤 명시적인 조작 버튼을 사용하세요. 조회·선택은 장비를 움직이지 않습니다.';}
 if(connected&&s&&s.validity!=='valid'&&!old&&!error){title='통신 정상 · 공정 데이터 확인 중';action='데이터 유효성: '+s.validity+' · 언리얼의 작업자 상태와 초기화를 확인하세요.';}
 if(old){title=unavailable||'오래된 데이터 · 현재 상태 아님';action='마지막 수신값입니다. 언리얼 연결과 스냅샷 갱신을 확인하세요.';}
 if(error&&connected&&!old){title=s?.error||s?.validity==='error'||s?.execution==='fault'?'계산 오류':'현재 차단 사유';action=error;}
 $('notice').className='notice '+(error&&!old?'fault':old||cs==='ambiguous'?'warn':connected?'live':'');$('notice-title').textContent=title;$('notice-action').textContent=action;
 renderWarnings();
 const eq=s?.equipment??blank();if(!eq.some(e=>e.id===selected))selected=eq[0]?.id;renderDiagram(eq);renderDetail(eq.find(e=>e.id===selected),s);renderTrial(s);updateManual(packet,selected,unavailable);
 $('regions').replaceChildren(...(s?.regions??[{id:'transfer-pipe',label:'칭량–수취 배관',metrics:{mass:unknown}}]).map(r=>{const d=el('div','region');d.append(el('span','',r.label),el('strong','',textValue(r.metrics.mass)));return d;}));
 const materials=s?.batch.materials??[];
 const lines=unavailableReading()?['WH-101 계량 결과 미확인']:materials.map(m=>m.weighing_line).filter(Boolean);
 $('weighing-results').replaceChildren(...lines.map(line=>el('p','',line)));
 $('material-results').replaceChildren(...(s?.batch.materials??[]).map(m=>{const tr=el('tr');tr.append(el('td','',m.label),...['target','final','receiver','mixer'].map(k=>el('td','',unavailableReading()?'미확인':textValue(m.metrics[k]))));return tr;}));
 if(!s)$('material-results').append(el('tr','', '확정 배치 데이터 수신 대기'));
 $('block-reason').textContent=unavailableReading()?'현재 상태 미확인':s?.batch.block_reason?`현재 차단 사유 · ${s.batch.block_reason}`:s?.batch.stop_reason&&s.batch.stop_stage!=='none'?s.batch.stop_reason:'';
 refreshNumericPreviews();
 for(const id of ['stage-reason','block-reason','equipment-summary','start-reason','movement-summary','recovery-reason','scale-status','stop-detail','pressure-phase-note','transfer-pressure-status','warning-detail']){
  const node=$(id);if(!node)continue;const compact=operatorText(node.textContent);if(node.textContent!==compact)node.textContent=compact;
 }
 const hb=packet?.connection.heartbeat_age_ms;$('transport-note').textContent=unavailable?'로컬 연결 재시도 중':packet?`로컬 조회 정상 · ${hb===null?'언리얼 하트비트 대기':`마지막 하트비트 ${operatorNumber(hb/1000)}초 전`}`:'로컬 서버 조회 준비 중';
}
function intervention(id){
 return !unavailableReading()&&packet?.connection?.status==='connected'?packet.envelope.control?.manual_interventions?.[id]:null;
}
function showInterventions(card,ids){
 const lines=ids.map(id=>intervention(id)?.card).filter(Boolean);
 const prior=card.querySelector('.intervention');
 if(!lines.length){prior?.remove();return;}
 const row=prior??el('div','intervention');
 row.textContent=lines.join('\n');
 if(!prior)card.append(row);
}
function renderSuppliers(suppliers,eq){
 const grid=$('supplier-cards');
 grid.style.gridTemplateColumns=`repeat(${Math.max(1,suppliers.length)},minmax(0,1fr))`;
 const existing=new Map([...grid.children].map(b=>[b.dataset.equipment,b]));
 const cards=suppliers.map(e=>{
  const suffix=e.id.slice('supply-'.length),letter=suffix.toUpperCase();
  const inlet=eq.find(v=>v.kind==='inlet'&&v.id==='inlet-'+suffix);
  const card=existing.get(e.id)??el('button','device supplier-card');
  card.type='button';card.dataset.equipment=e.id;
  card.setAttribute('aria-pressed',String(e.id===selected));
  card.classList.toggle('has-warning',!unavailableReading()&&currentWarnings().some(w=>w.equipment===e.id||w.equipment===inlet?.id));
  const missing=unavailableReading(),mass=e.metrics.mass,count=e.metrics.particles;
  const reading=el('div','device-data',missing||textValue(mass));
  if(!missing&&count?.validity==='valid'&&count.value>0&&mass?.validity==='valid'&&mass.value>0&&mass.value<.00001)
   reading.append(el('small','',count.value+'개 남음'));
  const valveRow=(label,valve)=>{
   const caption=valve?valveCaption(valve):'현재 위치 미확인';
   const open=['열림','열림 확인','완전 열림'].includes(caption);
   const closed=['닫힘','닫힘 확인'].includes(caption);
   const row=el('div','device-state supplier-valve');
   row.append(el('i','dot '+(open?'live':closed?'closed':'uncertain')),el('strong','',label),document.createTextNode(' · '+caption));
   return row;
  };
  card.replaceChildren(el('div','device-name',e.label),reading,
   valveRow(letter+' 출구(V101'+letter+')',e),valveRow('칭량 '+letter+' 입구(V102'+letter+')',inlet));
  showInterventions(card,[e.id,inlet?.id]);
  card.onclick=()=>{selected=e.id;render();};
  return card;
 });
 if(cards.length!==grid.children.length||cards.some((b,i)=>b!==grid.children[i]))grid.replaceChildren(...cards);
}
function renderDiagram(eq){
 const container=$('diagram'),sup=eq.filter(e=>e.kind==='supplier');
 container.style.minWidth=Math.max(640,sup.length*144)+'px';
 const width=container.clientWidth;
 renderSuppliers(sup,eq);
 // The pipe canvas begins below the tallest supply card, including wrapped labels.
 const compact=innerWidth<=1350,bar=32,hy=compact?58:70,hh=(compact?84:108)+44*Math.max(0,...[["weigher"],["receiver","receiver-inlet"]].map(ids=>ids.reduce((n,id)=>n+(intervention(id)?.card?.split("\n").length??0),0))),my=hy+hh+56,mh=compact?88:100,H=my+mh+12;
 $('diagram-routes').style.height=H+'px';
 const svg=$('pipes');svg.style.height=H+'px';svg.setAttribute('viewBox',`0 0 ${width} ${H}`);svg.setAttribute('preserveAspectRatio','none');
 const wx=width*.29,rx=width*.76,cardWidth=Math.min(174,width*.24),positions=new Map();let lines=[];
 const receiver=eq.find(e=>e.kind==='receiver');
 const current=packet?.connection.status==='connected'&&!unavailableReading();
 const route=$('receiver-mixer-route');
 Object.assign(route.style,{right:(width-rx+12)+'px',top:(hy+hh+4)+'px'});
 $('receiver-outlet-position').textContent='BV272 '+((current&&receiver?.valve_caption)||'현재 위치 미확인');
 $('receiver-air-state').textContent=(current&&receiver?.discharge_air_caption)||'배출 공압 미확인';
 const supplyX=new Map(sup.map((e,i)=>[e.id,(i+.5)*width/sup.length]));
 for(const x of supplyX.values())lines.push(`M ${x} 0 V ${bar}`);
 if(sup.length){lines.push(`M ${width/(2*sup.length)} ${bar} H ${width-width/(2*sup.length)}`,`M ${wx} ${bar} V ${hy}`);}
 for(const [kind,x,y,h] of [['weigher',wx,hy,hh],['receiver',rx,hy,hh],['mixer',rx,my,mh]]){const e=eq.find(e=>e.kind===kind);if(e)positions.set(e.id,{x,y,w:cardWidth,h});}
 lines.push(`M ${wx+cardWidth/2} ${hy+hh/2} H ${rx-cardWidth/2}`,`M ${rx} ${hy+hh} V ${my}`);
 for(const inlet of eq.filter(e=>e.kind==='inlet')){
  const receiver=inlet.id==='receiver-inlet';
  const supply=sup.find(e=>inlet.id==='inlet-'+e.id.slice(-1));
  if(!receiver&&!supply)continue;
  const x=receiver?(wx+rx)/2:supplyX.get(supply.id);
  positions.set(inlet.id,{x,y:receiver?hy+hh/2-14:2,w:receiver?76:70,h:26});
 }
 svg.replaceChildren(...lines.map(d=>{const p=document.createElementNS('http://www.w3.org/2000/svg','path');p.setAttribute('d',d);return p;}));
 const focused=document.activeElement?.dataset.equipment,existing=new Map([...$('equipment').children].map(n=>[n.dataset.equipment,n]));const nodes=eq.filter(e=>positions.has(e.id)).map(e=>{
 const p=positions.get(e.id),b=existing.get(e.id)??el('button','device');b.type='button';b.dataset.equipment=e.id;b.setAttribute('aria-pressed',String(e.id===selected));b.setAttribute('aria-label',`${e.label} 상태 상세`);Object.assign(b.style,{left:p.x+'px',top:p.y+'px',width:p.w+'px',height:p.h+'px'});
 b.classList.toggle('has-warning',!unavailableReading() && currentWarnings().some(w=>w.equipment===e.id));
 if(e.kind==='inlet'){
  b.classList.add('inline-valve');b.textContent=e.valve_name?.split(' · ')[0]??e.label;
  const state=valveCaption(e);
  if(e.id==='receiver-inlet'&&!['열림 확인','닫힘 확인','열림','닫힘','완전 열림'].includes(state))b.append(el('small','inlet-motion',state));
  b.title=e.label+' · '+(unavailableReading()||e.valve_caption||'현재 위치 미확인');
  b.onclick=()=>{selected=e.id;render();};return b;
 }
 const missing=unavailableReading();
 const v=missing?{text:missing,unit:''}:show(e.kind==='mixer'?e.metrics.rpm_applied:e.kind==='weigher'&&e.metrics.load_cell?.validity==='valid'?e.metrics.load_cell:e.metrics.mass,e.kind==='weigher'&&e.metrics.load_cell?.validity==='valid'?'load_cell':undefined),value=el('div','device-data',(e.kind==='weigher'?(e.metrics.load_cell?.validity==='valid'?'로드셀 ':'모델 '):'')+v.text);value.append(el('small','',v.unit));const name=b.querySelector('.device-name')??el('div','device-name');name.textContent=e.label;const oldValue=b.querySelector('.device-data');if(oldValue)oldValue.replaceChildren(...value.childNodes);else b.append(value);if(!name.parentElement)b.prepend(name);
 if(e.kind==='mixer'){
  const arrival=b.querySelector('.feed-arrival')??el('div','feed-arrival');
  arrival.textContent='이번 이송 도착량 '+((current&&e.feed_arrival_caption)||'미확인');
  if(!arrival.parentElement)b.append(arrival);
 }
 if(e.kind==='receiver'&&!missing&&e.metrics.particles?.validity==='valid'){
  const count=b.querySelector('.device-state')??el('div','device-state');
  count.textContent=e.metrics.particles.value+'개';
  if(!count.parentElement)b.append(count);
 }else if(e.kind==='receiver')b.querySelector('.device-state')?.remove();
 if(e.kind==='weigher'){const caption=valveCaption(e),open=['열림','열림 확인','완전 열림'].includes(caption);
 const state=b.querySelector('.device-state')??el('div','device-state');state.className='device-state'+(open?' is-open':'');state.replaceChildren(el('i','dot '+(open?'live':caption==='닫힘'?'closed':'uncertain')),document.createTextNode(caption));if(!missing&&e.kind==='weigher'&&e.metrics.particles?.validity==='valid')state.append(document.createTextNode(' · '+e.metrics.particles.value+'개'));else if(!missing&&e.metrics.particles?.validity==='valid'&&e.metrics.particles.value>0&&e.metrics.mass?.value>0&&e.metrics.mass.value<.00001)state.append(document.createTextNode(` · ${e.metrics.particles.value}개 남음`));b.append(state);}
 if(e.kind==='weigher'||e.kind==='receiver')showInterventions(b,e.kind==='weigher'?[e.id]:[e.id,'receiver-inlet']);
 b.onclick=()=>{selected=e.id;render();};return b;});
 if(nodes.length!==$('equipment').children.length||nodes.some((n,i)=>n!==$('equipment').children[i]))$('equipment').replaceChildren(...nodes);if(focused)nodes.find(n=>n.dataset.equipment===focused)?.focus({preventScroll:true});
}
function renderDetail(e,s){
 $('detail-title').textContent=e?.label??'장비 상세';
 const stale=unavailable||packet?.data_stale||s?.validity!=='valid';
 const operator=$('intervention-detail');
 operator.textContent=intervention(e?.id)?.detail??'';
 operator.hidden=!operator.textContent;
 const detail=$('warning-detail');
 const selectedWarnings=currentWarnings().filter(w=>w.equipment===e?.id);
 detail.hidden=!selectedWarnings.length;
 detail.textContent=selectedWarnings.map(w=>(unavailableReading()?'마지막 확인 · ':'')+w.label+' · '+w.observation+
  (w.diagnostic?' · '+w.diagnostic:'')+(Number.isFinite(w.first_seconds)?' · 최초 '+operatorNumber(w.first_seconds)+' 해석초 · '+w.occurrence:'')).join('\n');
 const route=$('hopper-pressure-route');
 route.hidden=!(e?.kind==='supplier'||e?.id==='weigher'||e?.id==='receiver');
 const routes=packet?.connection.status==='connected'&&!unavailableReading()?packet.envelope?.control?.batch_workflow?.hopper_pressure_routes:null;
 route.textContent=route.hidden?'':routes?.[e.id]??'현재 적용 압력 · 미확인 / 호퍼 사이 차압 · 미확인 / 계산 유량 · 미확인';
 const headline=$('equipment-summary');
 renderDrive(e);
 const dose=$('dose-detail');
 const materials=(s?.batch?.materials??[]).filter(m=>e?.id==='weigher'||m.id===e?.id);
 const notes=materials.map(m=>m.weighing_detail).filter(Boolean);
 if(s?.batch?.dose_detail&&(e?.id==='weigher'||e?.id===s.batch.dose_supplier))notes.push(s.batch.dose_detail);
 $('weighing-audit').hidden=!(e?.id==='weigher'||e?.kind==='supplier');
 dose.textContent=unavailableReading()||!notes.length?'계량 상세 미확인':notes.join('\n');
 headline.hidden=!['supplier','mixer','receiver'].includes(e?.kind);
 if(e?.kind==='receiver'){
  headline.textContent=(!unavailableReading()&&packet?.connection.status==='connected'&&e.discharge_air_caption)||'배출 공압 미확인';
 }else if(e?.kind==='mixer'){
  headline.textContent='목표 '+driveReading(e.metrics,'rpm_target')+' · 실제 '+driveReading(e.metrics,'rpm_applied');
 }else if(!headline.hidden){
  const stage=s?.batch?.label||s?.batch?.stage||'시작 전';
  const val=k=>stale?'미확인':textValue(e.metrics[k]);
  headline.textContent=(packet?.envelope?.control?.batch_workflow?.charge_comparison?.['abcdef'.indexOf(e.id.slice(-1))]??'')+' · '+`${e.role||'역할 미확인'} · ${stage} · 목표 ${val('target')} · 확정 ${val('final')}`;
 }$('detail-note').textContent=e?.kind==='supplier'?'호퍼 압력은 적용 경계 설정입니다. 밸브 앞뒤 압력과 구간 차압은 모델 추정값이며 센서 측정값이 아닙니다.':'질량은 현재 구역의 모델 계산량입니다. 적용 압력은 경계 설정이며 계산 RPM은 작업자가 확인한 값입니다.';
 const previous=new Map([...$('detail-values').children].map(n=>[n.dataset.metric,n]));
 const rows=Object.entries(e?.metrics??{}).filter(([k])=>!(k in valveDriveFields || k in mixerDriveFields || k==='rpm_target' || k==='rpm_applied')).map(([k,m])=>{const d=previous.get(k)??el('div','metric');d.dataset.metric=k;const v=unavailableReading()?{text:k==='pressure_applied'?'압력 적용 미확인':'미확인',unit:''}:show(m,k),dt=d.querySelector('dt')??el('dt'),dd=d.querySelector('dd')??el('dd');dt.textContent=labels[k]??k;dd.className=m.validity==='valid'?'':'uncertain-text';dd.replaceChildren(document.createTextNode(v.text),el('small','',v.unit));if(!dt.parentElement)d.append(dt,dd);let reason=d.querySelector('p');if(m.reason&&!unavailableReading()){if(!reason){reason=el('p');d.append(reason);}reason.textContent=m.reason;}else reason?.remove();return d;});
 if(rows.length!==$('detail-values').children.length||rows.some((n,i)=>n!==$('detail-values').children[i]))$('detail-values').replaceChildren(...rows);
 const env=packet?.envelope,identity={레벨:env?.level??'미연결',Actor:env?.actor??'미연결','실제 Actor 경로':s?.actual_actor_path??'미확인','실행 ID':env?.run_id??'미확인','초기화 세대':s?.epoch??'미확인','스냅샷 순서':s?.sequence??'미확인','데이터 유효성':s?.validity??'미확인'};
 $('intervention-history').textContent=(env?.control?.manual_intervention_history??[]).join('\n');
 $('warning-history').textContent=(env?.control?.operator_warning_history??[]).join('\n');
 $('identity').replaceChildren(...Object.entries(identity).map(([k,v])=>{const d=el('div');d.append(el('dt','',k),el('dd','',v));return d;}));
}
async function poll(){
 if(stopped)return;controller=new AbortController();const timeout=setTimeout(()=>controller?.abort(),1800);
 try{const r=await fetch('/api/state',{signal:controller.signal,cache:'no-store',credentials:'omit'});if(!r.ok)throw Error(`로컬 조회 오류 (${r.status})`);const p=await r.json();if(!cursor.accept(p))throw Error('이전 실행 또는 역전된 상태 메시지 거부');packet=p;unavailable='';}
 catch(e){unavailable=e.name==='AbortError'?'로컬 서버 응답 시간 초과':e.message==='Failed to fetch'?'로컬 서버 연결 끊김':e.message;}
 finally{clearTimeout(timeout);controller=null;if(!stopped){render();timer=setTimeout(poll,250);}}
}
window.addEventListener('pagehide',()=>{stopped=true;clearTimeout(timer);controller?.abort();});window.addEventListener('pageshow',()=>{if(stopped){stopped=false;poll();}});
new ResizeObserver(()=>{if(packet)renderDiagram(packet.envelope?.snapshot?.equipment??blank());}).observe($('diagram-scroll'));
render();poll();
