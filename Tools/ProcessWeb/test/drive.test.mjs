import test from 'node:test';
import assert from 'node:assert/strict';
import {BrowserCursor,validateEnvelope} from '../public/protocol.mjs';
import {startServer} from '../server.mjs';
import {mockEnvelope,metric} from '../mock.mjs';
import {driveEnvelope} from './drive-fixture.mjs';

test('native drive payload crosses HTTP ingest, state API and browser validator without rounding',async t=>{
  const app=await startServer({port:0,ingestPort:0,writeLink:false});
  t.after(()=>app.close());
  const send=e=>fetch('http://127.0.0.1:'+app.ingestPort+'/v1/state',{method:'POST',
    headers:{authorization:'Bearer '+app.token},body:JSON.stringify(e)});
  const read=async()=> (await fetch('http://127.0.0.1:'+app.webPort+'/api/state')).json();
  const browser=new BrowserCursor();
  const legacy=mockEnvelope(1);
  assert.equal((await send(legacy)).status,200);
  assert.ok(browser.accept(await read()));
  const e=driveEnvelope(2,'opening');
  e.snapshot.equipment[0].metrics.valve_power=metric(null,'W','','unknown');
  assert.equal((await send(e)).status,200);
  const packet=await read();
  assert.ok(browser.accept(packet));
  assert.deepEqual(packet.envelope,e);
  assert.equal(e.snapshot.equipment.filter(d=>d.metrics.valve_energy).length,8);
  const bad=driveEnvelope(3);
  bad.snapshot.equipment[0].metrics.valve_energy.unit='kWh';
  assert.equal((await send(bad)).status,422);
  assert.throws(()=>validateEnvelope(bad));
  for(const invalid of [Infinity,NaN,'0',null]){
    const corrupt=driveEnvelope(3);
    corrupt.snapshot.equipment.at(-1).metrics.contact_torque.value=invalid;
    assert.throws(()=>validateEnvelope(corrupt));
    assert.equal((await send(corrupt)).status,422);
  }
  assert.equal((await send(legacy)).status,422);
  assert.deepEqual((await read()).envelope,e);
});
