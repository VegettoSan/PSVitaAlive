import {DatabaseSync} from "node:sqlite";
import {readFileSync,readdirSync} from "node:fs";
import {test} from "node:test";
import {Script} from "node:vm";
import {script as browserScript} from "../beta/panel.mjs";
import assert from "node:assert/strict";
import {buildBeta} from "../beta/worker.mjs";
import {canonicalRecovery,codeDigest,recoveryCodes} from "../beta/recovery.mjs";
const here=new URL("../migrations/",import.meta.url);
const origin="https://passkeys-beta.example";
const prefix="/v1/beta/passkeys/";
const pepper="f".repeat(64),invite="9".repeat(64);
function create(){
 const d=new DatabaseSync(":memory:");d.exec("PRAGMA foreign_keys=ON");
 for(const file of readdirSync(here).filter(x=>x.endsWith(".sql")).sort())d.exec(readFileSync(new URL(file,here),"utf8"));
 for(const f of ["schema.sql","passkeys.sql"])d.exec(readFileSync(new URL("../beta/"+f,import.meta.url),"utf8"));
 const db={prepare(q){return {bind(...args){return {all:async()=>({success:true,results:d.prepare(q).all(...args)})}}}},batch:async stmts=>{
  d.exec("BEGIN");try{const result=[];for(const s of stmts)result.push(await s.all());d.exec("COMMIT");return result;}
  catch(e){d.exec("ROLLBACK");throw e;}
 }};
 const lib={
  generateRegistrationOptions:async x=>{
   assert.equal(x.authenticatorSelection.userVerification,"required");assert.equal(x.rpID,"passkeys-beta.example");
   return {...x,user:{id:Buffer.from(x.userID).toString("base64url")},challenge:crypto.randomUUID()};
  },
  verifyRegistrationResponse:async x=>{
   assert.equal(x.expectedOrigin,origin);assert.equal(x.expectedRPID,"passkeys-beta.example");
   assert.equal(x.requireUserVerification,true);
   return {verified:x.response.challenge===x.expectedChallenge,
    registrationInfo:{credential:{id:x.response.id,publicKey:new Uint8Array([1,2,3]),counter:0}}};
  },
  generateAuthenticationOptions:async()=>({challenge:crypto.randomUUID()}),
  verifyAuthenticationResponse:async x=>{
   assert.equal(x.requireUserVerification,true);assert.equal(x.expectedOrigin,origin);assert.equal(x.expectedRPID,"passkeys-beta.example");
   return {verified:x.response.challenge===x.expectedChallenge,authenticationInfo:{newCounter:x.credential.counter+1}};
  }
 };
 const app=buildBeta({passkeyLibrary:lib,githubFetch:()=>{throw Error("GitHub must never be called in passkey mode");}});
 const env={BETA_DB:db,BETA_ACCOUNT_WRITES:"true",BETA_AUTH_MODE:"passkey",BETA_ORIGIN:origin,BETA_PASSKEY_PEPPER:pepper};
 const req=(path,init={},config=env)=>app.fetch(new Request(origin+path,init),config);
 const post=(path,payload={},cookies="",o=origin)=>req(prefix+path,{method:"POST",headers:{
  Origin:o,"Content-Type":"application/json",...(cookies?{Cookie:cookies}:{})},body:JSON.stringify(payload)});
 const get=(path,cookies)=>req(prefix+path,{headers:{Cookie:cookies}});
 const short=r=>r.headers.getSetCookie()[0].split(";")[0];
 async function register(mode,payload,cred,auth="",label="Main phone",challengeOverride){
  const option=await post(mode+"/options",payload,auth);assert.equal(option.status,200);
  const {options}=await option.json(),ticket=short(option);
  const request={response:{id:cred,challenge:challengeOverride??options.challenge},label};
  const res=await post("register/verify",request,[ticket,auth].filter(Boolean).join("; "));
  return {res,userHandle:options.user.id,ticket,request};
 }
 async function signIn(id,userHandle){
  const start=await post("login/options");assert.equal(start.status,200);
  const {options}=await start.json(),ticket=short(start);
  const payload={response:{id,challenge:options.challenge,response:{userHandle}}};
  const signed=await post("login/verify",payload,ticket);
  assert.equal((await post("login/verify",payload,ticket)).status,401);
  return signed;
 }
 async function allow(){
  d.prepare("INSERT INTO beta_passkey_invites(hash,expires_at) VALUES(?,unixepoch()+1000)").run(await codeDigest(pepper,"invite",invite));
 }
 return {d,env,req,post,get,short,register,signIn,allow};
}
test("six readable 60-bit recovery codes normalize and never include ambiguous letters",async()=>{
 const pack=recoveryCodes();
 assert.equal(new Set(pack).size,6);
 for(const code of pack){
  assert.match(code,/^[0-9A-HJKMNP-TV-Z]{4}(?:-[0-9A-HJKMNP-TV-Z]{4}){2}$/);
  assert.equal(canonicalRecovery(code.toLowerCase()),code.replaceAll("-",""));
 }
 assert.equal(canonicalRecovery("OlO1-abcD-EFgh"),"0101ABCDEFGH");
 assert.equal(canonicalRecovery("AAAA-BBBB-CCCU"),null);
 assert.notEqual(await codeDigest(pepper,"invite","ABCDEFGHJKMN"),await codeDigest(pepper,"recovery","ABCDEFGHJKMN"));
});
test("one account can register several passkeys and pair more than one Vita, without GitHub",async()=>{
 const t=create();try{
  await t.allow();
  const page=await t.req("/beta/");assert.match(await page.text(),/<section id="passkey-login">/);
  assert.equal((await t.req("/v1/beta/auth/github/start",{method:"POST",headers:{Origin:origin}})).status,404);
  assert.equal((await t.post("register/options",{invite,nickname:"Vegeta"},"","https://other.example")).status,404);
  const a=await t.register("register",{invite,nickname:"Vegeta"},"first_credential");
  assert.equal(a.res.status,201);
  const body=await a.res.json(), fromFirst=t.short(a.res);
  assert.equal(body.recovery_codes.length,6);assert.equal(a.res.headers.get("Cache-Control"),"no-store");
  assert.ok(!JSON.stringify(t.d.prepare("SELECT * FROM beta_passkey_recovery").all()).includes(body.recovery_codes[0]));
  assert.equal((await t.get("list",fromFirst)).status,200);
  const b=await t.register("add",{},"second_credential",fromFirst,"Second phone");
  assert.equal(b.res.status,200);assert.equal((await b.res.json()).recovery_codes,undefined);
  const fromSecond=await t.signIn("second_credential",a.userHandle);
  assert.equal(fromSecond.status,200);
  const second=t.short(fromSecond), list=(await (await t.get("list",second)).json()).items;
  assert.equal(list.length,2);
  const linked=[];
  for(let i=0;i<2;i++){
   const post=await t.req("/v1/beta/device/start",{method:"POST"});
   const pair=await post.json();
   assert.equal((await t.req("/v1/beta/device/approve",{method:"POST",
     headers:{Cookie:second,Origin:origin,"Content-Type":"application/json"},body:JSON.stringify({user_code:pair.user_code})})).status,200);
   const exchange=()=>t.req("/v1/beta/device/exchange",{method:"POST",
     headers:{"Content-Type":"application/json"},body:JSON.stringify({device_code:pair.device_code})});
   const session=await exchange();assert.equal(session.status,201);assert.equal((await exchange()).status,409);
   linked.push((await session.json()).device_id);
  }
  assert.notEqual(linked[0],linked[1]);
  const devices=await t.req("/v1/beta/devices",{headers:{Cookie:second}});
  assert.equal((await devices.json()).items.length,2);
  assert.equal((await t.req("/v1/beta/devices/"+linked[0],{method:"DELETE",headers:{Cookie:second,Origin:origin}})).status,200);
  const remains=await t.req("/v1/beta/devices",{headers:{Cookie:second}});
  assert.deepEqual((await remains.json()).items.map(x=>x.id),[linked[1]]);
  assert.equal((await t.post("revoke",{id:"first_credential"},second)).status,200);
  assert.equal((await t.get("list",fromFirst)).status,401);
  assert.equal((await t.post("revoke",{id:"second_credential"},second)).status,409);
  assert.equal(t.d.prepare("SELECT count(*) AS n FROM users").get().n,1);
 }finally{t.d.close();}
});
test("a recovery code is consumed only after proof, resets trusted credentials and issues fresh codes once",async()=>{
 const t=create();try{
  await t.allow();
  const a=await t.register("register",{invite,nickname:"Piccolo"},"old_credential");
  const original=t.short(a.res),pack=(await a.res.json()).recovery_codes;
  await t.d.exec("UPDATE sessions SET created_at=unixepoch()-301");
  assert.equal((await t.post("add/options",{},original)).status,401);
  const invalid=await t.register("recover",{code:pack[0]},"failed_credential","","Primary","wrong-challenge");
  assert.equal(invalid.res.status,401);
  const b=await t.register("recover",{code:pack[0]},"new_credential");
  assert.equal(b.res.status,201);
  const fresh=(await b.res.json()).recovery_codes;
  assert.notDeepEqual(fresh,pack);
  assert.equal((await t.post("recover/options",{code:pack[0]})).status,401);
  assert.equal((await t.post("recover/options",{code:pack[1]})).status,401);
  assert.equal((await t.get("list",original)).status,401);
  const active=t.d.prepare("SELECT id FROM beta_passkey_credentials WHERE revoked_at IS NULL").all().map(x=>x.id);
  assert.deepEqual(active,["new_credential"]);
  assert.equal(t.d.prepare("SELECT count(*) AS n FROM users").get().n,1);
 }finally{t.d.close();}
});

test("served panel JavaScript can be parsed in a browser host",()=>{
 assert.doesNotThrow(()=>new Script(browserScript));
});

test("QR enrollment is closed by default and its isolated slot is single use",async()=>{
 const t=create();
 try{
  const start=await t.req("/v1/beta/device/start",{method:"POST"});
  const pair=await start.json(),data={nickname:"Vita Tester",user_code:pair.user_code};
  assert.equal((await t.post("qr/options",data)).status,409);
  t.env.BETA_QR_SIGNUP_UNTIL=String(Math.floor(Date.now()/1000)+600);
  assert.equal((await t.post("qr/options",data,"","https://other.example")).status,404);
  assert.equal((await t.post("qr/options",{...data,user_code:pair.device_code})).status,401);
  assert.equal((await t.post("qr/options",{...data,user_code:"AAAAAAAAAA"})).status,401);
  const otherPair=await (await t.req("/v1/beta/device/start",{method:"POST"})).json();
  const second=await t.post("qr/options",{...data,user_code:otherPair.user_code});
  const secondOptions=(await second.json()).options;
  assert.equal(second.status,200);
  const a=await t.register("qr",data,"qr_credential");
  assert.equal(a.res.status,201);
  const session=t.short(a.res);
  assert.equal((await a.res.json()).recovery_codes.length,6);
  assert.equal((await t.post("register/verify",{label:"other",response:{id:"other_credential",challenge:secondOptions.challenge}},t.short(second))).status,401);
  assert.equal((await t.post("qr/options",{...data,user_code:otherPair.user_code})).status,401);
  const exchange=()=>t.req("/v1/beta/device/exchange",{method:"POST",
   headers:{"Content-Type":"application/json"},body:JSON.stringify({device_code:pair.device_code})});
  assert.equal((await exchange()).status,202); // Registration never approves a console silently.
  assert.equal((await t.req("/v1/beta/device/approve",{method:"POST",
   headers:{Cookie:session,Origin:origin,"Content-Type":"application/json"},body:JSON.stringify({user_code:pair.user_code})})).status,200);
  assert.equal((await exchange()).status,201);
  assert.equal(t.d.prepare("SELECT count(*) AS n FROM users").get().n,1);
 }finally{t.d.close();}
});

test("expired pairing between browser start and passkey verification does not consume QR enrollment",async()=>{
 const t=create();
 try{
  t.env.BETA_QR_SIGNUP_UNTIL=String(Math.floor(Date.now()/1000)+600);
  const pair=await (await t.req("/v1/beta/device/start",{method:"POST"})).json();
  const options=await t.post("qr/options",{nickname:"Vita Tester",user_code:pair.user_code});
  const {options:{challenge}}=await options.json();
  t.d.exec("UPDATE beta_device_challenges SET expires_at=unixepoch()-1");
  assert.equal((await t.post("register/verify",{label:"",response:{id:"expired_cred",challenge}},t.short(options))).status,401);
  assert.equal(t.d.prepare("SELECT count(*) AS n FROM users").get().n,0);
  assert.equal(t.d.prepare("SELECT count(*) AS n FROM beta_passkey_invites").get().n,0);
 }finally{t.d.close();}
});

test("a linked Vita can rotate only its own recovery pack; web and revoked sessions cannot",async()=>{
 const t=create();
 try{
  await t.allow();
  const created=await t.register("register",{invite,nickname:"Rotation Tester"},"rotation_credential");
  const web=t.short(created.res),old=(await created.res.json()).recovery_codes;
  const start=await t.req("/v1/beta/device/start",{method:"POST"});
  const pair=await start.json();
  assert.equal((await t.req("/v1/beta/device/approve",{method:"POST",
    headers:{Cookie:web,Origin:origin,"Content-Type":"application/json"},body:JSON.stringify({user_code:pair.user_code})})).status,200);
  const exchange=await t.req("/v1/beta/device/exchange",{method:"POST",
    headers:{"Content-Type":"application/json"},body:JSON.stringify({device_code:pair.device_code})});
  const {session_token}=await exchange.json(), path="/v1/beta/me/recovery-codes";
  const headers={Authorization:"Bearer "+session_token};
  const rotate=(extras={})=>t.req(path,{method:"POST",headers,...extras});
  assert.equal((await t.req(path,{method:"POST"})).status,401);
  assert.equal((await rotate({headers:{Cookie:web,Origin:origin}})).status,404);
  assert.equal((await rotate({body:"{}"})).status,400);
  assert.equal((await rotate({headers:{...headers,Origin:origin}})).status,401);
  const r=await rotate();
  assert.equal(r.status,201);assert.equal(r.headers.get("Cache-Control"),"no-store");
  const {recovery_codes:fresh}=await r.json();
  assert.equal(fresh.length,6);assert.equal(new Set(fresh).size,6);
  assert.equal((await rotate()).status,429);
  assert.equal((await t.post("recover/options",{code:old[0]})).status,401);
  assert.equal((await t.post("recover/options",{code:fresh[0]})).status,200);
  const available=t.d.prepare("SELECT hash FROM beta_passkey_recovery WHERE used_at IS NULL AND revoked_at IS NULL").all();
  assert.equal(available.length,6);assert.ok(available.some(r=>r.hash.length===64));
  assert.ok(!JSON.stringify(available).includes(fresh[0]));
  assert.equal((await t.req("/v1/beta/auth/logout",{method:"POST",headers})).status,200);
  assert.equal((await rotate()).status,401);
 }finally{t.d.close();}
});

test("Vita-only synthetic download trial is deduplicated and never updates app stats",async()=>{
 const t=create();
 try{
  t.d.exec(readFileSync(new URL("../beta/ratings-half.sql",import.meta.url),"utf8"));
  t.d.exec(readFileSync(new URL("../beta/download-trial.sql",import.meta.url),"utf8"));
  t.d.exec("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('dragon-ball-tap-battle','DBTB01178','test'); INSERT INTO app_stats(app_id,downloads_completed) VALUES ('dragon-ball-tap-battle',17);");
  await t.allow();
  const account=await t.register("register",{invite,nickname:"Trial tester"},"download_trial_credential");
  const web=t.short(account.res);
  const pair=await (await t.req("/v1/beta/device/start",{method:"POST"})).json();
  assert.equal((await t.req("/v1/beta/device/approve",{method:"POST",headers:{Cookie:web,Origin:origin,"Content-Type":"application/json"},body:JSON.stringify({user_code:pair.user_code})})).status,200);
  const {session_token}=await (await t.req("/v1/beta/device/exchange",{method:"POST",
   headers:{"Content-Type":"application/json"},body:JSON.stringify({device_code:pair.device_code})})).json();
  assert.match(session_token,/^[a-f0-9]{64}$/);
  const path="/v1/beta/download-trial", auth={Authorization:"Bearer "+session_token,"Content-Type":"application/json"};
  const trial={...t.env,BETA_NATIVE_DOWNLOAD_TRIAL:"true"};
  const event=crypto.randomUUID(), init={method:"POST",headers:auth,body:JSON.stringify({event_id:event})};
  assert.equal((await t.req(path,init)).status,404);
  assert.equal((await t.req(path,{...init,headers:{"Content-Type":"application/json",Origin:origin,Cookie:web}},trial)).status,401);
  assert.equal((await t.req(path,{...init,body:JSON.stringify({app_id:"some-real-app",event_id:event})},trial)).status,400);
  assert.equal(t.d.prepare("SELECT COUNT(*) AS total FROM beta_vita_download_trial").get().total,0);
  const stats=async config=>(await t.req("/v1/beta/apps/dragon-ball-tap-battle/stats",{headers:{...auth,"X-PSVA-Comment-Rating":"3"}},config)).json();
  assert.equal((await stats(trial)).downloads_completed,0);
  const jobs=await Promise.all([t.req(path,init,trial),t.req(path,init,trial)]);
  assert.deepEqual(jobs.map(x=>x.status).sort(),[200,201]);
  assert.deepEqual(await jobs[0].json(),{synthetic_test:true,downloads_completed:1});
  assert.equal((await stats(trial)).downloads_completed,1);
  assert.equal((await stats(t.env)).downloads_completed,17);
  assert.equal(t.d.prepare("SELECT COUNT(*) AS n FROM download_events").get().n,0);
  assert.equal((await t.req("/beta/?from=store-preview&title_id=DBTB01178")).status,200);
  assert.equal((await t.req("/beta/?from=bad")).status,404);
 }finally{t.d.close();}
});
