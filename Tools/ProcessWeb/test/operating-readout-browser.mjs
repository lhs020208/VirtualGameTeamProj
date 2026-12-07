// Replay envelopes exported by ProcessUI.OperatingReadout.SharedSnapshot with -OperatingReadoutExport.
import assert from 'node:assert/strict';
import {readFile,mkdir,writeFile} from 'node:fs/promises';
import path from 'node:path';
import {chromium} from 'playwright';
import {startServer} from '../server.mjs';

const out=path.resolve(process.env.PROCESS_WEB_REPORT??'../../Saved/OperatorMeteringUI');
await mkdir(path.join(out,'screens'),{recursive:true});
const frames={};
for(const name of ['closing','residual','stable','final','stopping','trip','resume','foreign','stale','count-exact','mass-in-range','count-rejected','unpaired']){
 frames[name]=JSON.parse(await readFile(path.join(out,'frames',name+'.json'),'utf8'));
}
const browser=await chromium.launch({headless:true,channel:process.env.PROCESS_WEB_BROWSER_CHANNEL||undefined,args:['--disable-gpu','--no-sandbox']});
const results=[];
try{
 for(const viewport of [{width:1280,height:720},{width:1920,height:1080}]){
  const app=await startServer({port:0,ingestPort:0,writeLink:false});
  app.store.mock=true;
  const page=await browser.newPage({viewport});
  const errors=[],commands=[];
  page.on('pageerror',e=>errors.push(e.message));
  page.on('request',r=>{if(new URL(r.url()).pathname==='/api/command')commands.push(r.postDataJSON());});
  let name='closing',publication=0;
  function publish(){
   const packet=structuredClone(frames[name]);
   packet.publication_sequence=String(++publication);
   // Only the isolated browser session lease is simulated. The batch, device
   // readings, admission reasons and movement texts are the exported UE data.
   const lease=app.control.frame(packet).lease_id;
   packet.control.lease_id=lease||'';
   packet.control.owner=lease?'web':'unreal';
   app.store.accept(packet);app.control.ingest(packet);
  }
  const timer=setInterval(publish,350);
  const wait=(selector,needle)=>page.waitForFunction(([s,v])=>document.querySelector(s)?.textContent.includes(v),[selector,needle]);
  const select=n=>{name=n;publish();};
  async function capture(kind,selector){
   await page.locator(selector).scrollIntoViewIfNeeded();
   const stop=await page.locator('#global-stop').boundingBox();
   assert.ok(stop&&stop.y>=0&&stop.y+stop.height<=viewport.height,'stop stays in viewport');
   assert.ok(await page.locator('#mock-badge').isVisible());
   await page.screenshot({path:path.join(out,'screens',kind+'-'+viewport.width+'x'+viewport.height+'.png')});
  }
  try{
   publish();await page.goto('http://127.0.0.1:'+app.webPort);
   await wait('#stage-reason','D 밸브 닫는 중 · 2°');
   await page.locator('#acquire').click();
   await wait('#owner','웹 · 이 화면');
   await page.locator('[data-equipment="supply-d"]').click();
   await wait('#dose-detail','닫기 요청 후 추가 통과량');
   for(const scenario of ['residual','stable','final']){
    select(scenario);await wait('#stage-reason',frames[scenario].snapshot.batch.dose_status);
    await wait('#dose-detail',frames[scenario].snapshot.batch.dose_detail);
    if(scenario==='residual')await capture('weighing-wait','#stage-reason');
   }
   for(const id of ['weigher','receiver']){
    const card=page.locator('[data-equipment="'+id+'"]');
    assert.match(await card.locator('.device-data').innerText(),/g/);
    assert.match(await card.locator('.device-state').innerText(),/닫힘/);
   }
   select('stopping');await wait('#stop-detail','혼합기 감속 중 · 실제 2.1 RPM');
   await wait('#stop-detail','밸브 7/8개 닫힘');await capture('stopping','#stop-detail');
   select('trip');await wait('#stop-detail','과부하 정지 · 실제 0 RPM');
   select('resume');await wait('#movement-summary','원료 D · D 연결부 → WH-101 · 남은 12개');
   await page.waitForFunction(()=>!document.querySelector('#batch-resume').disabled);
   await capture('resume','#batch-resume');
   select('foreign');await wait('#recovery-reason','WH-101');
   assert.ok(await page.locator('#batch-resume').isDisabled());
   select('stale');await wait('#stop-detail','정지 상태 미확인');
   await wait('#weighing-results','미확인');
   for(const id of ['#stage','#stage-reason','#stop-detail','#recovery-reason','#batch-feedback','#block-reason']){
    assert.doesNotMatch(await page.locator(id).textContent(),/정지 완료|배치 완료/);
   }
   for(const state of ['count-exact','count-rejected','mass-in-range','unpaired']){
    select(state);
    const row=frames[state].snapshot.batch.materials.find(m=>m.id==='supply-d');
    await wait('#weighing-results',row.weighing_line);
    assert.equal(await page.locator('#weighing-results').innerText(),row.weighing_line);
    if(state==='count-rejected')await capture('weighing-rejected','#weighing-results');
   }
   assert.deepEqual(errors,[]);assert.deepEqual(commands,[]);
   results.push({viewport,frames:Object.keys(frames),deviceCommands:commands.length});
  }finally{clearInterval(timer);await page.close();await app.close();}
 }
 await writeFile(path.join(out,'browser-results.json'),JSON.stringify(results,null,2));
 console.log('PASS: CPU worker envelopes replayed in both browser sizes, six mock captures');
}finally{await browser.close();}
