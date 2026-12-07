import test from 'node:test';
import assert from 'node:assert/strict';
import {validateCommand,fingerprint} from '../public/commands.mjs';
const command={command_version:1,request_id:'57244cfd-eb03-4ee1-bdfa-7affef79584d',run_id:'cpu',epoch:'1',lease_id:'cpu',value:0,unit:'none',equipment:'plant',kind:'particle_charge',recipe_revision:'1',recipe_fingerprint:'cpu',counts:[0,0,0,100,0,100000]};
test('charge has six bounded integers and retains the applied recipe identity',()=>{
 assert.ok(validateCommand(command));
 for(const bad of [[0],[...command.counts,0],...[100001,-1,0.5,'42',null,NaN,Infinity].map(v=>[v,0,0,0,0,0])])
  assert.throws(()=>validateCommand({...command,counts:bad}));
 assert.throws(()=>validateCommand({...command,recipe_revision:''}));
 assert.notEqual(fingerprint(command),fingerprint({...command,counts:[0,0,0,60,0,100000]}));
});

test('charge accepts six actual hopper sizes and fingerprints size-only changes',()=>{
 const sizes=[2,3,4,5,6,7];
 assert.ok(validateCommand({...command,diameters_mm:sizes}));
 assert.notEqual(fingerprint({...command,diameters_mm:sizes}),fingerprint({...command,diameters_mm:[2,3,4,4,6,7]}));
 for(const invalid of [null,[],[2,3,4],...[0,1.99,20,'4',NaN,Infinity].map(x=>[x,3,4,5,6,7])])
  assert.throws(()=>validateCommand({...command,diameters_mm:invalid}));
});
