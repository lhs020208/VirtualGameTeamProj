// Replay the native-reviewed, web-unapproved envelope exported by ProcessUI.OperatingReadout.SharedSnapshot.
import assert from 'node:assert/strict';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import path from 'node:path';
import {chromium} from 'playwright';
import {startServer} from '../server.mjs';

const directory=path.resolve(process.env.PROCESS_WEB_REPORT??'../../Saved/OperatorMeteringUI');
const frame=async name=>JSON.parse(await readFile(path.join(directory,'frames',name+'.json'),'utf8'));
const reviewed=await frame('observer');
const unreviewed=await frame('trip');
const next=await frame('closing');
const hint='원료 D · D 연결부 → WH-101 · 남은 2개';
const app=await startServer({port:0,ingestPort:0,writeLink:false});
app.store.mock=true;
const browser=await chromium.launch({channel:process.env.PROCESS_WEB_BROWSER_CHANNEL||undefined,headless:true});
const page=await browser.newPage({viewport:{width:1280,height:720}});
const commands=[],computePreview=[];
page.on('request',r=>{if(['/api/command','/api/acquire'].includes(new URL(r.url()).pathname))commands.push(r.url());});
let current=unreviewed,publication=0,timer;
function publish(){
 const e=structuredClone(current);
 e.publication_sequence=String(++publication);
 app.store.accept(e);
 app.control.ingest(e);
}
function stream(){publish();timer=setInterval(publish,250);}
const wait=fn=>page.waitForFunction(fn,hint,{timeout:10000});
try{
 stream();
 await page.goto('http://127.0.0.1:'+app.webPort);
 await page.waitForFunction(expected=>document.querySelector('#movement-summary').textContent===expected,unreviewed.control.batch_workflow.recovery.movement_summary);
 current=reviewed;publish();
 await wait(h=>document.querySelector('#movement-summary').textContent===h);
 assert.ok(await page.locator('#batch-resume').isDisabled());
 assert.equal(reviewed.control.batch_workflow.recovery.check_token,'');
 await page.locator('#movement-summary').scrollIntoViewIfNeeded();
 await mkdir(path.join(directory,'mock'),{recursive:true});
 await page.screenshot({path:path.join(directory,'mock','observer.png')});
 await page.reload();
 await wait(h=>document.querySelector('#movement-summary').textContent===h);
 assert.ok(await page.locator('#batch-resume').isDisabled());
 for(const [name,expected] of [['compute-before','배치 상태 확인을 누르세요.'],['compute-after','자동 투입 대기 · A 연결부 → WH-101 · 남은 1개'],['compute-moved','정지 후 원료 위치 또는 입자 목록 변경']]){
  current=await frame(name);publish();
  await page.waitForFunction(text=>document.querySelector('#movement-summary').textContent.includes(text),expected);
  assert.ok(await page.locator('#batch-resume').isDisabled());
  assert.equal(current.control.batch_workflow.recovery.check_token,'');
  computePreview.push({name,display:await page.locator('#movement-summary').innerText(),sequence:current.snapshot.sequence,canResume:false});
  if(name==='compute-after')await page.screenshot({path:path.join(directory,'mock','compute-after.png')});
 }
 clearInterval(timer);
 await wait(()=>document.querySelector('#movement-summary').textContent.includes('오래된 상태')&&document.querySelector('#batch-resume').disabled);
 // A reset invalidates the old batch even when a delayed reviewed publication follows it.
 current=structuredClone(next);
 const epoch=String(BigInt(reviewed.snapshot.epoch)+1n);
 function resetEpoch(o){if(o&&typeof o==='object'){if(Object.hasOwn(o,'epoch'))o.epoch=epoch;for(const child of Object.values(o))resetEpoch(child);}}
 resetEpoch(current);
 stream();
 await wait(h=>document.querySelector('#recovery-panel').hidden&&!document.querySelector('#movement-summary').textContent.includes(h));
 assert.throws(()=>app.store.accept({...reviewed,publication_sequence:String(++publication)}),/이전 실행|세대/);
 assert.ok(await page.locator('#batch-resume').isDisabled());
 assert.deepEqual(commands,[]);
 await writeFile(path.join(directory,'observer-browser.json'),JSON.stringify({hint,commands,computePreview,checks:['unreviewed','observer without web check','refresh','stale connection','reset','late old epoch rejected']},null,2));
 console.log('PASS read-only recovery movement, authority, refresh, stale and reset');
}finally{clearInterval(timer);await browser.close();await app.close();}
