import assert from 'node:assert/strict';
import {chromium} from 'playwright';
import {startServer} from '../server.mjs';
import {exampleRecipe} from '../mock-batch.mjs';
import {grainKg} from '../public/recipes.mjs';

const app=await startServer({port:0,mock:true,scenario:'batch'});
const browser=await chromium.launch({headless:true,channel:process.env.PROCESS_WEB_BROWSER_CHANNEL||undefined});
try {
 const original=exampleRecipe();
 original.name='호퍼별 지름 환산 시험';
 original.version=5;
 original.particle_settings=Object.fromEntries([...'abcdef'].map(k=>['supply-'+k,{
  diameter_mm:k==='a'?2:4,target_basis:k==='a'?'count':'mass',target_count:k==='a'?3:0
 }]));
 original.materials[0].target_kg=3*grainKg(2);
 original.materials[0].tolerance_kg=0;
 const store=app.mockPeer.store;
 const file=store.save(JSON.stringify(original));
 const before=store.load(file.file_id);
 const page=await browser.newPage();
 await page.goto('http://127.0.0.1:'+app.webPort);
 await page.click('#acquire');
 await page.waitForFunction(()=>document.querySelector('#owner').textContent==='웹 · 이 화면');
 await page.click('#show-recipes');
 await page.click('#recipe-list');
 await page.selectOption('#recipe-files',file.file_id);
 await page.click('#recipe-load');
 await page.waitForFunction(()=>document.querySelector('#recipe-name').value==='호퍼별 지름 환산 시험');
 assert.equal(app.mockPeer.revision,0);
 assert.equal(await page.locator('#recipe-count-a').inputValue(),'3');
 assert.equal(Number(await page.locator('#recipe-target-a').inputValue()),3*grainKg(4)*1000);
 assert.equal(await page.locator('#recipe-apply').isDisabled(),true);
 await page.check('#diameter-review');
 await page.click('#recipe-apply');
 await page.waitForFunction(()=>document.querySelector('#applied-summary').textContent.includes('호퍼별 지름 환산 시험'));
 const b=page.locator('#recipe-target-b'),n=page.locator('#recipe-count-b');
 await b.fill('0.125');
 assert.equal(Number(await n.inputValue()),Math.round(.000125/grainKg(3)));
 await n.fill('5');
 assert.equal(Number(await b.inputValue()),5*grainKg(3)*1000);
 const applied=app.mockPeer.config;
 assert.equal(applied.particle_settings['supply-a'].target_count,3);
 assert.equal(applied.materials[0].target_kg,3*grainKg(4));
 assert.equal(applied.materials[1].target_kg,original.materials[1].target_kg);
 assert.deepEqual(store.load(file.file_id),before);
 console.log('PASS: count and mass basis preserved, explicit review before apply, saved recipe unchanged.');
} finally {
 await browser.close();
 await app.close();
}
