// CPU envelopes from ProcessUI.ChargeSetup.OperatorParity. Only the relay peer is simulated.
import assert from 'node:assert/strict';
import path from 'node:path';
import {readFile,writeFile,mkdir} from 'node:fs/promises';
import {chromium} from 'playwright';
import {startServer} from '../server.mjs';
const dir=path.resolve(process.env.PROCESS_WEB_REPORT??'../../Saved/ChargeSetupValidation'),frames={};
for(const key of ['idle','short','zero','load','removed','finish','cancel','one','stale','empty'])
 frames[key]=JSON.parse(await readFile(path.join(dir,'frames',key+'.json'),'utf8'));
await mkdir(path.join(dir,'screens'),{recursive:true});
const browser=await chromium.launch({headless:true,channel:process.env.PROCESS_WEB_BROWSER_CHANNEL||undefined,args:['--disable-gpu','--no-sandbox']});
const results=[];
try{
 for(const viewport of [{width:1280,height:720},{width:1920,height:1080}]){
  const server=await startServer({port:0,ingestPort:0,writeLink:false});server.store.mock=true;
  const page=await browser.newPage({viewport});page.setDefaultTimeout(9000);
  const requests=[],errors=[],acks=new Map();
  page.on('pageerror',e=>errors.push(e.message));
  page.on('request',r=>{if(r.url().endsWith('/api/command'))requests.push(r.postDataJSON());});
  let stage='idle',publication=0,appliedCharge;
  const recipe=frames.idle.control.batch_workflow.applied_json;
  const advance={scale_zero:'zero',scale_load:'load',scale_remove:'removed',scale_finish:'finish',scale_cancel:'cancel',particle_charge:'empty'};
  function publish(){
   const e=structuredClone(frames[stage]);e.publication_sequence=String(++publication);
   if(stage==='empty'&&appliedCharge){
    // A successful charge rebinds the actor. Its original request receipt
    // remains in control.results while the lease and run identifier change.
    e.run_id='charge-test-after-rebind';e.publisher_id='cpu-test:'+e.run_id;
    const flow=e.control.batch_workflow;
    flow.supplier_diameters_mm=appliedCharge.diameters_mm;
    flow.charge_comparison[3]=flow.charge_comparison[3].replace('장입 지름 4 mm','장입 지름 '+appliedCharge.diameters_mm[3]+' mm');
   }
   e.snapshot.sequence=e.snapshot.controller_observed_sequence=String(publication);
   for(const scoped of [e.control.mix_rpm,e.control.transfer_pressure])if(scoped)scoped.sequence=e.snapshot.sequence;
   const f=server.control.frame(e);e.control.lease_id=f.lease_id||'';e.control.owner=f.lease_id?'web':'unreal';
   for(const c of f.commands){
    let data={};
    if(c.kind==='recipe_list')data={files:[{file_id:'cpu-recipe',name:'CPU D 60',file_version:'1',error:''}]};
    else if(c.kind==='recipe_load')data={file_id:'cpu-recipe',file_version:'1',recipe_json:recipe};
    else if(advance[c.kind]){stage=advance[c.kind];if(c.kind==='particle_charge')appliedCharge=c;}
    else throw Error('unexpected command '+c.kind);
    acks.set(c.request_id,{request_id:c.request_id,epoch:c.epoch,status:'applied',message:'모의 처리 완료',data});
   }
   e.control.results=[...acks.values()];server.store.accept(e);server.control.ingest(e);
  }
  const timer=setInterval(publish,130);
  const wait=(id,txt)=>page.waitForFunction(([id,t])=>document.getElementById(id)?.textContent.includes(t),[id,txt],{timeout:9000});
  const compare=async key=>{
   const w=frames[key].control.batch_workflow;await wait('charge-rows',w.charge_comparison[3]);
   await wait('scale-status',w.scale_status);
  };
  const capture=async(name,selector)=>{
   await page.locator(selector).evaluate(e=>e.scrollIntoView({block:'center'}));
   const stop=await page.locator('#global-stop').boundingBox();
   assert.ok(stop&&stop.y>=0&&stop.y+stop.height<=viewport.height);
   assert.ok(await page.locator('#mock-badge').isVisible());
   await page.screenshot({path:path.join(dir,'screens',name+'-'+viewport.width+'x'+viewport.height+'.png')});
  };
  try{
   publish();await page.goto('http://127.0.0.1:'+server.webPort);
   await page.click('#acquire');await wait('owner','웹 · 이 화면');
   await page.click('#show-recipes');await page.click('#recipe-list');
   await page.selectOption('#recipe-files','cpu-recipe');await page.click('#recipe-load');
   await page.waitForFunction(()=>document.querySelector('#recipe-name').value==='CPU D 60');
   await page.click('#recipe-charge');await compare('idle');
   const footer=page.locator('#charge-apply'),list=page.locator('#charge-rows');
   const top=await footer.boundingBox();
   await list.evaluate(e=>e.scrollTop=e.scrollHeight);
   const bottom=await footer.boundingBox();assert.equal(top.y,bottom.y);
   for(const button of [footer,page.locator('#global-stop')]){
    assert.ok(await button.evaluate(e=>{const r=e.getBoundingClientRect();return e.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2));}));
   }
   const input=page.locator('#charge-count-D');assert.equal(await input.inputValue(),'100');
   assert.equal(await page.locator('#charge-diameter-B').inputValue(),'3');
   assert.equal(await page.locator('#charge-diameter-D').inputValue(),'4');
   await input.fill('40');await wait('charge-total','편집 합계 40개 · 적용 합계 100개');
   await page.waitForTimeout(500);assert.equal(await input.inputValue(),'40');
   await input.fill('1.5');assert.ok(await page.locator('#charge-apply').isDisabled());
   await page.reload();await page.click('#open-charge');await compare('idle');assert.equal(await input.inputValue(),'100');
   assert.deepEqual(requests.map(c=>c.kind),['recipe_list','recipe_load']);
   if(await page.locator('#owner').innerText()!=='웹 · 이 화면')await page.click('#acquire');
   await wait('owner','웹 · 이 화면');stage='short';await compare(stage);await wait('start-reason','목표 60개 / 현재 40개');
   await capture('charge-target','#charge-count-D');
   const beforeExpand=requests.length;
   await page.click('#charge-scale > summary');
   assert.ok(await page.locator('#scale-advance').isVisible());
   assert.equal(requests.length,beforeExpand);
   for(const next of ['zero','load','removed','finish']){
    await page.click('#scale-advance');await compare(next);
    if(next==='load'){await page.waitForFunction(()=>!document.querySelector('#scale-advance').disabled);await capture('scale-100g','#scale-status');}
   }
   await page.click('#scale-cancel');await compare('cancel');
   stage='one';await compare('one');assert.ok(await page.locator('#scale-advance').isDisabled());
   stage='stale';await wait('scale-status','최신');assert.ok(await page.locator('#scale-advance').isDisabled());
   // New run after disconnection. A lease must be acquired again before a reset.
   stage='idle';await page.reload();
   await page.click('#open-charge');await compare('idle');await page.click('#acquire');await wait('owner','웹 · 이 화면');
   await page.click('#charge-clear');await wait('charge-total','편집 합계 0개 · 적용 합계 100개');
   await page.locator('#charge-diameter-D').fill('20');
   assert.ok(await page.locator('#charge-apply').isDisabled());
   await page.locator('#charge-diameter-D').fill('3.5');
   await page.click('#charge-apply');await wait('charge-apply-reason','적용 완료');await wait('charge-total','적용 합계 0개');
   await page.click('#acquire');await wait('owner','웹 · 이 화면');await wait('start-reason','전체 0개');
   assert.deepEqual(requests.filter(c=>c.kind==='particle_charge').map(c=>c.counts),[[0,0,0,0,0,0]]);
   assert.deepEqual(requests.filter(c=>c.kind==='particle_charge').map(c=>c.diameters_mm),[[4,3,4,3.5,4,4]]);
   assert.deepEqual(errors,[]);results.push({viewport,commands:requests.map(c=>c.kind)});
  }finally{clearInterval(timer);await page.close();await server.close();}
 }
 await writeFile(path.join(dir,'browser-results.json'),JSON.stringify(results,null,2));console.log('PASS two viewport mock charge/scale workflows');
}finally{await browser.close();}
