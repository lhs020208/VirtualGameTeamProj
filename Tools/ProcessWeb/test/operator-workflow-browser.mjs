import assert from 'node:assert/strict';
import {mkdir} from 'node:fs/promises';
import path from 'node:path';
import {chromium} from 'playwright';
import {startServer} from '../server.mjs';
import {mockEnvelope} from '../mock.mjs';

const out=path.resolve(process.env.PROCESS_WEB_REPORT??'../../Saved/OperatorWorkflow');
await mkdir(out,{recursive:true});
const browser=await chromium.launch({headless:true,channel:process.env.PROCESS_WEB_BROWSER_CHANNEL||undefined});
try {
 for(const viewport of [{width:1280,height:720},{width:1920,height:1080}]){
  const server=await startServer({port:0,ingestPort:0,writeLink:false});
  server.store.mock=true;
  const page=await browser.newPage({viewport});
  const commands=[],errors=[];
  page.on('pageerror',error=>errors.push(error.message));
  page.on('request',r=>{if(r.url().endsWith('/api/command'))commands.push(r.postDataJSON());});
  let sequence=0,epoch=1;
  const publish=()=>{
   const frame=mockEnvelope(++sequence);frame.snapshot.epoch=String(epoch);
   frame.control.operator_warnings=epoch===1?[{kind:'guard',occurrence:'d-guard',equipment:'supply-d',label:'공급 D 출구 V101D',observation:'닫힘 보호 작동',action:'장비 상세에서 입자가 빠져나갔는지 확인하세요.',state:'전체 정지 진행 중',diagnostic:''}]:[];
   server.store.accept(frame);
  };
  publish();const timer=setInterval(publish,250);
  try{
   await page.goto('http://127.0.0.1:'+server.webPort);
   await page.locator('#show-charge').click();
   assert(await page.locator('#charge-count-D').isVisible());
   await page.locator('#show-recipes').click();
   await page.locator('#recipe-rpm').scrollIntoViewIfNeeded();
   for(const selector of ['#global-stop','.warning-ack']){
    const rect=await page.locator(selector).boundingBox();
    assert(rect&&rect.y>=0&&rect.y+rect.height<=viewport.height,selector);
   }
   await page.locator('.warning-ack').click();
   assert.equal(await page.locator('.warning-ack').textContent(),'읽음');
   await page.locator('.warning-link').click();
   assert.equal(await page.locator('#detail-title').textContent(),'공급 D');
   await page.screenshot({path:path.join(out,'warning-'+viewport.width+'.png')});
   epoch++;
   await page.locator('#operator-warnings').waitFor({state:'hidden'});
   assert.deepEqual(commands,[]);assert.deepEqual(errors,[]);
   console.log(viewport.width,'warning visible over settings, read-only acknowledgement, correct equipment selection and epoch reset');
  }finally{clearInterval(timer);await page.close();await server.close();}
 }
}finally{await browser.close();}
