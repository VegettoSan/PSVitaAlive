import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {DatabaseSync} from "node:sqlite";
import {Script} from "node:vm";
import {buildAccounts,ORIGIN,PREFIX} from "../production/accounts-worker.mjs";
import {script} from "../production/accounts-panel.mjs";

const pepper="c".repeat(64),file=path=>readFileSync(new URL(path,import.meta.url),"utf8");
const cfg=JSON.parse(file("../production/wrangler.accounts.json.example"));
function fixture(rankingCache,beforeRanking,ratingCache){
 const sqlite=new DatabaseSync(":memory:");
 sqlite.exec("PRAGMA foreign_keys=ON");
 for(const f of ["../migrations/0001_initial.sql","../migrations/0002_comment_replies.sql","../production/accounts-schema.sql","../production/accounts-reply-notices.sql"])sqlite.exec(file(f));
 sqlite.exec(`INSERT INTO apps(id,title_id,active,catalog_revision) VALUES('first-app','FIRSTAPP1',1,'unit-test'),
  ('second-app','SECNDAPP2',1,'unit-test'),('inactive-app','INACTAPP3',0,'unit-test');
  INSERT INTO app_stats(app_id) SELECT id FROM apps;`);
 let readCount=0,aggregateCount=0,failFacts=false;
 const db={prepare(text){return {bind(...args){return {async all(){
  readCount++;
  if(text.includes("max(r.user_id=?) AS mine"))aggregateCount++;
  if(beforeRanking&&text.includes("WITH vote AS"))await beforeRanking();
  if(failFacts&&text.includes('SELECT a.id,s.downloads_completed'))throw Error('Receipt facts unavailable');
  return {success:true,results:sqlite.prepare(text).all(...args)};
 }}}}},async batch(items){
  sqlite.exec("BEGIN");
  try{const data=[];for(const i of items)data.push(await i.all());sqlite.exec("COMMIT");return data;}
  catch(error){sqlite.exec("ROLLBACK");throw error;}
 }};
 const lib={
  async generateRegistrationOptions(o){
   assert.equal(o.rpID,"accounts.vegettosandev.com");assert.equal(o.authenticatorSelection.userVerification,"required");
   return {challenge:crypto.randomUUID(),user:{id:Buffer.from(o.userID).toString("base64url")}};
  },
  async verifyRegistrationResponse(o){
   assert.equal(o.expectedOrigin,ORIGIN);assert.equal(o.expectedRPID,"accounts.vegettosandev.com");
   assert.equal(o.requireUserVerification,true);
   return {verified:o.response.challenge===o.expectedChallenge,registrationInfo:{credential:{id:o.response.id,publicKey:new Uint8Array([1,2,3]),counter:0}}};
  }
 };
 const app=buildAccounts({passkeyLibrary:lib,validateSticker:async id=>id==="vita_ok",rankingCache,ratingCache});
 const env={...cfg.vars,ACCOUNTS_ENABLED:"true",ACCOUNTS_PASSKEY_PEPPER:pepper,ACCOUNTS_DB:db};
 const req=(path,init={},config=env,origin=ORIGIN)=>app.fetch(new Request(origin+path,init),config);
 const call=(path,method,body,headers={},config=env)=>req(PREFIX+path,{method,headers:{
   ...headers,...(body===undefined?{}:{"Content-Type":"application/json"})},body:body===undefined?undefined:JSON.stringify(body)},config);
 const browser=(path,method,body,cookie="",config=env)=>call(path,method,body,{Origin:ORIGIN,...(cookie?{Cookie:cookie}:{})},config);
 const short=response=>response.headers.getSetCookie()[0].split(";")[0];
 async function register(id="credential123"){
  const config={...env,ACCOUNTS_ENROLLMENT_OPEN:"true"};
  const start=await browser("passkeys/register/options","POST",{nickname:"Fixture"},"",config);
  assert.equal(start.status,200);
  const {options}=await start.json();
  const finish=await browser("passkeys/register/verify","POST",{response:{id,challenge:options.challenge},label:"Test phone"},short(start),config);
  assert.equal(finish.status,201);assert.equal((await finish.json()).recovery_codes.length,6);assert.match(short(finish),/^__Host-psva_session=/);
  return short(finish);
 }
 async function link(cookie){
  const start=await call("device/start","POST");assert.equal(start.status,201);
  const pair=await start.json();assert.equal(pair.verification_uri,"/account/");
  assert.equal((await browser("device/approve","POST",{user_code:pair.user_code},cookie)).status,200);
  const exchange=await call("device/exchange","POST",{device_code:pair.device_code});assert.equal(exchange.status,201);
  return await exchange.json();
 }
 return {sqlite,req,env,call,browser,short,register,link,readCount:()=>readCount,aggregateCount:()=>aggregateCount,failFacts:()=>{failFacts=true;}};
}

test("production config and origin fail closed before querying D1; there are no trial routes",async()=>{
 const t=fixture();
 try{
  assert.deepEqual(cfg.vars,{ACCOUNTS_ENABLED:"false",ACCOUNTS_ENROLLMENT_OPEN:"false",ACCOUNTS_WRITES_OPEN:"false",ACCOUNTS_DOWNLOADS_ENABLED:"false"});
  assert.equal(cfg.workers_dev,false);assert.equal(cfg.preview_urls,false);
  for(const [config,host] of [[cfg.vars,ORIGIN],[{...t.env,DB:{}},ORIGIN],[{...t.env,BETA_DB:{}},ORIGIN],[t.env,"https://other.example"]]){
   assert.equal((await t.req(PREFIX+"health",{},config,host)).status,404);
  }
  for(const path of ["/v1/beta/health","/v1/beta/download-trial","/v1/accounts/download-trial","/v1/accounts/internal/review-pilot","/beta/"]){
   assert.equal((await t.req(path)).status,404);
  }
  assert.equal(t.readCount(),0);
  const health=await t.req(PREFIX+"health");
  assert.equal(health.status,200);
  // Keep the protocol-1 Vita preflight byte-for-byte compatible with shipped VPKs.
  assert.equal(await health.text(),'{"service":"PSVitaAlive Accounts","protocol":1}');
  const tables=t.sqlite.prepare("SELECT name FROM sqlite_master WHERE type='table'").all().map(x=>x.name);
  for(const table of ["beta_scope","beta_oauth_challenges","beta_download_trial","download_events"]){
   // 0001's dormant download_events may exist; no trigger, writer or fixtures there.
   if(table==="download_events"){assert.equal(t.sqlite.prepare("SELECT count(*) AS n FROM download_events").get().n,0);continue;}
   assert.ok(!tables.includes(table));
  }
  const page=await t.req("/account/?title_id=FIRSTAPP1");
  assert.equal(page.status,200);assert.match(await page.text(),/id="enroll" hidden/);
  assert.equal((await t.req("/account/?next=https://other.example")).status,404);
  new Script(script);
 }finally{t.sqlite.close();}
});

test("new enrollment needs explicit opt-in both before and after the passkey challenge",async()=>{
 const t=fixture();
 try{
  assert.equal((await t.browser("passkeys/register/options","POST",{nickname:"Fixture"})).status,403);
  let start=await t.browser("passkeys/register/options","POST",{nickname:"Fixture"},"",{...t.env,ACCOUNTS_ENROLLMENT_OPEN:"true"});
  assert.equal(start.status,200);const {options}=await start.json();
  assert.equal((await t.browser("passkeys/register/verify","POST",{response:{id:"credential123",challenge:options.challenge},label:"Phone"},t.short(start))).status,401);
  assert.equal(t.sqlite.prepare("SELECT count(*) AS n FROM users").get().n,0);
  const cookie=await t.register();
  assert.ok(await t.link(cookie));
 }finally{t.sqlite.close();}
});

test("active app reads and precise comment and rating writes stay scoped to Accounts",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(),link=await t.link(cookie),auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const payload={body:"Test comment",parent_id:null,request_id:crypto.randomUUID()};
  assert.equal((await t.call("apps/first-app/comments","POST",payload,auth)).status,503);
  assert.equal((await t.call("apps/first-app/comments","POST",payload,auth,open)).status,201);
  assert.equal((await t.call("apps/inactive-app/rating","PUT",{score:3.5},auth,open)).status,404);
  assert.equal((await t.call("apps/first-app/rating","PUT",{score:3.5},auth,open)).status,200);
  assert.equal((await t.call("apps/second-app/rating","PUT",{score:5},auth,open)).status,200);
  const s=await (await t.call("apps/first-app/stats","GET",undefined,auth)).json();
  assert.deepEqual([s.my_rating,s.average_rating,s.ratings_count,s.comments_count],[3.5,3.5,1,1]);
  const remote=await t.call("apps/first-app/stats","GET",undefined,{Origin:"https://vegettosan.github.io"});
  assert.equal(remote.status,200);assert.equal(remote.headers.get("Access-Control-Allow-Origin"),"https://vegettosan.github.io");
  assert.equal(remote.headers.get("Access-Control-Allow-Credentials"),null);assert.equal(Object.hasOwn(await remote.json(),"my_rating"),false);
  const ready=await t.call("apps/first-app/stats","GET",undefined,{Cookie:"other_cookie=1"});
  assert.equal(ready.status,200);
  assert.equal(Object.hasOwn(await ready.json(),"my_rating"),false);
  assert.equal((await t.call("apps/first-app/stats","GET",undefined,{Authorization:"Bearer "+"a".repeat(64)})).status,401);
  assert.equal((await t.call("apps/first-app/stats","GET",undefined,{Origin:"https://vegettosan.github.io",...auth})).status,404);
  const comments=await (await t.call("apps/first-app/comments","GET",undefined)).json();
  assert.equal(comments.items[0].author_rating,3.5);
  const second=await (await t.call("apps/second-app/stats","GET",undefined)).json();
  assert.deepEqual([second.average_rating,second.comments_count],[5,0]);
 }finally{t.sqlite.close();}
});

test("Vita can answer a stable Accounts comment and read the reply",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(), link=await t.link(cookie);
  const auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const path="apps/first-app/comments";
  const post=(route,body,parent_id)=>t.call(route,"POST",{body,parent_id,request_id:crypto.randomUUID()},auth,open);
  const root=await post(path,"Synthetic production root",null);
  assert.equal(root.status,201);
  const {id}=await root.json();
  assert.match(id,/^comment-[a-f0-9]{64}$/);
  assert.equal((await post("apps/second-app/comments","Wrong application",id)).status,409);
  const reply=await post(path,"Synthetic production reply",id);
  assert.equal(reply.status,201);
  const child=await reply.json();
  assert.equal((await post(path,"Nested reply is not supported",child.id)).status,409);
  const read=await t.call("comments/"+id+"/replies","GET",undefined);
  assert.equal(read.status,200);
  const page=await read.json();
  assert.equal(page.items.length,1);
  assert.equal(page.items[0].body,"Synthetic production reply");
 }finally{t.sqlite.close();}
});

test("catalog rankings are complete, sparse, public and use exact half-star averages",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(),link=await t.link(cookie),auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true",ACCOUNTS_DOWNLOADS_ENABLED:"true"};
  assert.equal((await t.call("catalog-rankings","GET",undefined,auth)).status,404);
  assert.equal((await t.call("catalog-rankings","GET",undefined,{Origin:"https://other.example"})).status,404);
  assert.equal(await (await t.call("catalog-rankings","GET")).text(),"PSVA-RANKINGS-1\n");
  assert.equal((await t.call("apps/first-app/rating","PUT",{score:3.5},auth,open)).status,200);
  assert.equal((await t.call("apps/second-app/download-events","POST",{event_id:crypto.randomUUID()},auth,open)).status,201);
  const ranked=await t.call("catalog-rankings","GET",undefined,{Origin:"https://vegettosan.github.io"});
  assert.equal(ranked.status,200);
  assert.equal(ranked.headers.get("Access-Control-Allow-Origin"),"https://vegettosan.github.io");
  assert.equal(await ranked.text(),"PSVA-RANKINGS-1\nfirst-app\t350\t1\t0\nsecond-app\t0\t0\t1\n");
 }finally{t.sqlite.close();}
});

test("completed native downloads use their own gate, scope, budget, and idempotency",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(),link=await t.link(cookie),auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_DOWNLOADS_ENABLED:"true"},data={event_id:crypto.randomUUID()};
  const route=app=>"apps/"+app+"/download-events";
  assert.equal((await t.call(route("first-app"),"POST",data,auth)).status,503);
  assert.equal((await t.browser(route("first-app"),"POST",data,cookie,open)).status,401);
  assert.equal((await t.call(route("inactive-app"),"POST",data,auth,open)).status,404);
  assert.equal((await t.call(route("first-app"),"POST",{event_id:"invalid"},auth,open)).status,400);
  const first=await t.call(route("first-app"),"POST",data,auth,open);
  assert.equal(first.status,201);assert.deepEqual(await first.json(),{downloads_completed:1});
  const conflict=await t.call(route("second-app"),"POST",data,auth,open);assert.equal(conflict.status,409);
  t.sqlite.exec("UPDATE accounts_download_budget SET spent=2000 WHERE bucket='total'");
  const retry=await t.call(route("first-app"),"POST",data,auth,open);
  assert.equal(retry.status,200);assert.deepEqual(await retry.json(),{downloads_completed:1});
  assert.equal((await t.call(route("first-app"),"POST",{event_id:crypto.randomUUID()},auth,open)).status,429);
  assert.equal((await (await t.call("apps/first-app/stats","GET",undefined)).json()).downloads_completed,1);
  assert.equal((await (await t.call("apps/second-app/stats","GET",undefined)).json()).downloads_completed,0);
  assert.equal((await t.call("auth/logout","POST",undefined,auth)).status,200);
  assert.equal((await t.call(route("first-app"),"POST",data,auth,open)).status,401);
 }finally{t.sqlite.close();}
});

test("targeted web composer uses the canonical app only and respects the write gate",async()=>{
 const t=fixture();
 try{
  const path="/account/?title_id=FIRSTAPP1&app_id=first-app";
  assert.match(await (await t.req(path)).text(),/data-compose="off"/);
  const cfg={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  assert.match(await (await t.req(path,{},cfg)).text(),/data-compose="on"/);
  assert.equal((await t.req(path+"&app_id=second-app",{},cfg)).status,404);
  const cookie=await t.register();
  const d={body:"From the official web portal",parent_id:null,request_id:crypto.randomUUID()};
  assert.equal((await t.browser("apps/first-app/comments","POST",d,cookie,cfg)).status,201);
  assert.equal((await t.browser("apps/first-app/rating","PUT",{score:3.5},cookie,cfg)).status,200);
  assert.equal((await (await t.call("apps/first-app/stats","GET",undefined)).json()).average_rating,3.5);
  const page=await (await t.call("apps/first-app/comments","GET",undefined)).json();
  assert.equal(page.items[0].body,d.body);
  assert.equal((await t.call("apps/first-app/comments","POST",d,
   {Origin:"https://vegettosan.github.io",Cookie:cookie},cfg)).status,401);
 }finally{t.sqlite.close();}
});

test("stickers are opt-in on reads, gated on writes and bound to the same comment",async()=>{
 const t=fixture();
 try{
  const session=await t.register(), device=await t.link(session);
  const headers={Authorization:"Bearer "+device.session_token};
  const endpoint="apps/first-app/comments", writing={...t.env,ACCOUNTS_WRITES_OPEN:"true"}, base={request_id:crypto.randomUUID(),body:"comment with sticker",parent_id:null};
  assert.equal((await t.call(endpoint,"POST",{...base,sticker_id:"vita_ok"},headers,writing)).status,400);
  // A newly deployed dormant Worker must accept opt-in reads before schema rollout.
  assert.equal((await t.call(endpoint+"?stickers=1","GET",undefined,headers,t.env)).status,200);
  t.sqlite.exec(file("../production/accounts-stickers.sql"));
  const env={...writing,ACCOUNTS_STICKERS_ENABLED:"true"};
  assert.equal((await t.call(endpoint,"POST",{...base,sticker_id:"missing"},headers,env)).status,400);
  assert.equal((await t.call(endpoint,"POST",{...base,sticker_id:null},headers,env)).status,400);
  assert.equal((await t.call(endpoint,"POST",{...base,body:" "},headers,env)).status,400);
  assert.equal((await t.call(endpoint,"POST",{...base,sticker_id:"vita_ok"},{},env)).status,401);
  const root=await t.call(endpoint,"POST",{...base,sticker_id:"vita_ok"},headers,env);
  assert.equal(root.status,201);
  const {id}=await root.json();
  assert.equal((await t.call(endpoint,"POST",{...base,sticker_id:"vita_ok"},headers,env)).status,200);
  assert.equal((await t.call(endpoint,"POST",base,headers,env)).status,409);
  const reply={...base,parent_id:id,request_id:crypto.randomUUID()};
  assert.equal((await t.call(endpoint,"POST",{...reply,sticker_id:"vita_ok"},headers,env)).status,201);
  const normal=await (await t.call(endpoint,"GET",undefined,{},env)).json();
  assert.equal(Object.hasOwn(normal.items[0],"sticker_id"),false);
  const opt=await (await t.call(endpoint+"?stickers=1&limit=1","GET",undefined,{},env)).json();
  assert.equal(opt.items[0].sticker_id,"vita_ok");
  const replies=await (await t.call("comments/"+id+"/replies?stickers=1","GET",undefined,{},env)).json();
  assert.equal(replies.items[0].sticker_id,"vita_ok");
  assert.equal((await t.call(endpoint+"?stickers=1&stickers=1","GET",undefined,{},env)).status,400);
  assert.equal((await t.browser("comments/"+id,"PATCH",{body:"edited"},session,env)).status,200);
  assert.equal(t.sqlite.prepare("SELECT sticker_id FROM comments WHERE id=?").get(id).sticker_id,"vita_ok");
 }finally{t.sqlite.close();}
});

test("Accounts allows sticker-only roots and replies without exposing a placeholder to new readers",async()=>{
 const t=fixture();
 try{
  t.sqlite.exec(file("../production/accounts-stickers.sql"));
  const session=await t.register(),device=await t.link(session);
  const headers={Authorization:"Bearer "+device.session_token};
  const env={...t.env,ACCOUNTS_WRITES_OPEN:"true",ACCOUNTS_STICKERS_ENABLED:"true"};
  const endpoint="apps/first-app/comments";
  const parent=await t.call(endpoint,"POST",{body:"Parent",parent_id:null,request_id:crypto.randomUUID()},headers,env);
  assert.equal(parent.status,201);
  const {id}=await parent.json();
  const only={body:"",parent_id:null,request_id:crypto.randomUUID(),sticker_id:"vita_ok"};
  const sticker=await t.call(endpoint,"POST",only,headers,env);
  assert.equal(sticker.status,201);
  const stickerId=(await sticker.json()).id;
  assert.equal((await t.call(endpoint,"POST",only,headers,env)).status,200);
  assert.equal((await t.call(endpoint,"POST",{...only,body:"[Sticker]"},headers,env)).status,409);
  let page=await (await t.call(endpoint+"?stickers=1","GET",undefined,{},env)).json();
  assert.equal(page.items.find(x=>x.id===stickerId).body,"");
  page=await (await t.call(endpoint,"GET",undefined,{},env)).json();
  assert.equal(page.items.find(x=>x.id===stickerId).body,"[Sticker]");
  assert.equal((await t.call(endpoint,"POST",{...only,parent_id:id,request_id:crypto.randomUUID()},headers,env)).status,201);
  const stickerReplies=await (await t.call("comments/"+id+"/replies?stickers=1","GET",undefined,{},env)).json();
  assert.ok(stickerReplies.items.some(x=>x.body===""&&x.sticker_id==="vita_ok"));
  assert.equal((await t.browser("comments/"+stickerId,"PATCH",{body:"Text after sticker"},session,env)).status,200);
  assert.equal(t.sqlite.prepare("SELECT sticker_only FROM comments WHERE id=?").get(stickerId).sticker_only,0);

 }finally{t.sqlite.close();}
});

test("Vita, PSP, PS1 and homebrew preserve independent feedback for the same slug",async()=>{
 const t=fixture();
 try{
  t.sqlite.exec(`INSERT INTO apps(id,title_id,catalog_revision) VALUES
  ('psvita.first-app','catalog:psvita.first-app','test'),
  ('psp.first-app','catalog:psp.first-app','test'),
  ('ps1.first-app','catalog:ps1.first-app','test');
  INSERT INTO app_stats(app_id) SELECT id FROM apps WHERE title_id LIKE 'catalog:%';`);
  const cookie=await t.register(),link=await t.link(cookie);
  const auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true",ACCOUNTS_DOWNLOADS_ENABLED:"true"};
  const vote=await t.call("apps/ps1.first-app/rating","PUT",{score:.5},auth,open);
  assert.equal(vote.status,200);
  const comment=await t.call("apps/psp.first-app/comments","POST",{
   body:"A scoped PSP comment",parent_id:null,request_id:crypto.randomUUID()
  },auth,open);
  assert.equal(comment.status,201);
  for(const [app,ratings,comments] of [["psvita.first-app",0,0],["psp.first-app",0,1],["ps1.first-app",1,0],["first-app",0,0]]){
   const r=await t.call("apps/"+app+"/stats","GET",undefined,{},open);
   assert.equal(r.status,200);
   const value=await r.json();
   assert.deepEqual([value.ratings_count,value.comments_count],[ratings,comments]);
  }
  assert.equal((await t.call("apps/psp.first-app/download-events","POST",{event_id:crypto.randomUUID()},auth,open)).status,404);
  assert.doesNotMatch(await (await t.call("catalog-rankings","GET",undefined,{},open)).text(),/ps1\.first-app/);
 }finally{t.sqlite.close();}
});

test("version 2 summary covers all catalog kinds and comment-only entries without changing v1",async()=>{
 const t=fixture();
 try{
  t.sqlite.exec(`INSERT INTO apps(id,title_id,catalog_revision) VALUES
   ('psp.first-app','catalog:psp.first-app','test'),('ps1.first-app','catalog:ps1.first-app','test');
   INSERT INTO app_stats(app_id) SELECT id FROM apps WHERE title_id LIKE 'catalog:%';
   UPDATE app_stats SET downloads_completed=2 WHERE app_id='first-app';
   UPDATE app_stats SET comments_count=99 WHERE app_id='inactive-app';`);
  const cookie=await t.register(),link=await t.link(cookie);
  const auth={Authorization:"Bearer "+link.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const v2="catalog-rankings?v=2";
  assert.equal((await t.call(v2,"GET",undefined,auth)).status,404);
  assert.equal((await t.call(v2,"GET",undefined,{Cookie:cookie})).status,404);
  assert.equal((await t.call(v2+"&v=2","GET")).status,404);
  assert.equal((await t.call("catalog-rankings?v=3","GET")).status,404);
  assert.equal((await t.call("apps/ps1.first-app/rating","PUT",{score:4.5},auth,open)).status,200);
  assert.equal((await t.call("apps/psp.first-app/comments","POST",{
   body:"PSP comment",parent_id:null,request_id:crypto.randomUUID()},auth,open)).status,201);
  assert.equal(await (await t.call("catalog-rankings","GET")).text(),"PSVA-RANKINGS-1\nfirst-app\t0\t0\t2\n");
  const summary=await t.call(v2,"GET",undefined,{Origin:"https://vegettosan.github.io"});
  assert.equal(summary.headers.get("Access-Control-Allow-Origin"),"https://vegettosan.github.io");
  assert.equal(summary.headers.get("Cache-Control"),"public, max-age=180");
  assert.equal(await summary.text(),
   "PSVA-RANKINGS-2\nfirst-app\t0\t0\t2\t0\nps1.first-app\t450\t1\t0\t0\npsp.first-app\t0\t0\t0\t1\n");
 }finally{t.sqlite.close();}
});

test("native comment and rating receipts expose confirmed totals only when opted in",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(),link=await t.link(cookie);
  const auth={Authorization:"Bearer "+link.session_token};
  const opted={...auth,"X-PSVA-Mutation-Stats":"1"};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const path="apps/first-app/", post=(body,parent_id=null)=>({body,parent_id,request_id:crypto.randomUUID()});
  const old=await (await t.call(path+"comments","POST",post("Legacy comment"),auth,open)).json();
  assert.deepEqual(Object.keys(old).sort(),["created","id"]);
  const payload=post("Native comment");
  const create=await t.call(path+"comments","POST",payload,opted,open);
  assert.equal(create.status,201);
  const {id,comments_count}=await create.json();
  assert.equal(comments_count,2);
  const reply=await t.call(path+"comments","POST",post("Native reply",id),opted,open);
  assert.equal(reply.status,201);
  const canonical=await (await t.call(path+"stats","GET",undefined,auth,open)).json();
  assert.equal((await reply.json()).comments_count,canonical.comments_count);
  const retry=await t.call(path+"comments","POST",payload,opted,open);
  assert.equal(retry.status,200);
  assert.deepEqual(await retry.json(),{id,created:false,comments_count:canonical.comments_count});
  const vote=await t.call(path+"rating","PUT",{score:4.5},opted,open);
  assert.equal(vote.status,200);
  assert.equal(vote.headers.get("Cache-Control"),"no-store");
  const voted=await vote.json();
  const {score,...receiptStats}=voted;
  assert.equal(score,4.5);
  assert.deepEqual(receiptStats,await (await t.call(path+"stats","GET",undefined,auth,open)).json());
  assert.deepEqual([voted.my_rating,voted.average_rating,voted.ratings_count],[4.5,4.5,1]);
  assert.deepEqual(await (await t.call(path+"rating","PUT",{score:5},auth,open)).json(),{score:5});
  t.failFacts();
  const fallback=await t.call(path+"rating","PUT",{score:3},opted,open);
  assert.equal(fallback.status,200);
  assert.deepEqual(await fallback.json(),{score:3});
  const fallbackComment=await t.call(path+"comments","POST",post("Saved despite optional facts read"),opted,open);
  assert.equal(fallbackComment.status,201);
  assert.deepEqual(Object.keys(await fallbackComment.json()).sort(),["created","id"]);
 }finally{t.sqlite.close();}
});

test("compact comment pages omit unused counts and author ratings; Vita can omit just totals after the first page",async()=>{
 const t=fixture();
 try{
  t.sqlite.exec(file("../production/accounts-stickers.sql"));
  const session=await t.register(),device=await t.link(session);
  const signed={Authorization:"Bearer "+device.session_token};
  const store={Origin:"https://vegettosan.github.io"};
  const env={...t.env,ACCOUNTS_WRITES_OPEN:"true",ACCOUNTS_STICKERS_ENABLED:"true"};
  const root="apps/first-app/comments";
  const publish=async(body,parent_id=null,sticker_id)=>{
   const response=await t.call(root,"POST",{body,parent_id,request_id:crypto.randomUUID(),...(sticker_id?{sticker_id}:{})},signed,env);
   assert.equal(response.status,201);
   return (await response.json()).id;
  };
  assert.equal((await t.call("apps/first-app/rating","PUT",{score:4.5},signed,env)).status,200);
  const parent=await publish("Thread");
  await publish("Second root");
  await publish("First reply",parent);
  await publish("",parent,"vita_ok");
  const hidden=await publish("Hidden",parent);
  t.sqlite.prepare("UPDATE comments SET status='hidden' WHERE id=?").run(hidden);
  for(const endpoint of [root,"comments/"+parent+"/replies"]){
   const initial=t.readCount();
   const ordinary=await t.call(endpoint+"?limit=1&stickers=1","GET",undefined,store,env);
   const ordinaryReads=t.readCount()-initial;
   assert.equal(ordinary.status,200);
   const first=await ordinary.json();
   assert.equal(first.total_count,2);
   assert.equal(first.items[0].author_rating,4.5);
   const before=t.readCount();
   const result=await t.call(endpoint+"?limit=1&stickers=1&view=compact","GET",undefined,store,env);
   const compactReads=t.readCount()-before;
   assert.equal(result.status,200);
   assert.equal(result.headers.get("Access-Control-Allow-Origin"),store.Origin);
   assert.equal(result.headers.get("Access-Control-Allow-Credentials"),null);
   assert.equal(result.headers.get("Cache-Control"),"no-store");
   const compact=await result.json();
   const {total_count,...noTotal}=first;
   assert.deepEqual(compact,{...noTotal,items:noTotal.items.map(({author_rating,...item})=>item)});
   assert.equal(ordinaryReads,compactReads,"ordinary pages include ratings without another D1 call");
   assert.ok(first.next_cursor);
   const base=endpoint+"?limit=1&stickers=1&cursor="+first.next_cursor;
   const standardSecond=await (await t.call(base,"GET",undefined,signed,env)).json();
   const leanSecond=await (await t.call(base+"&total=omit","GET",undefined,signed,env)).json();
   const {total_count:standardTotal,...standardRest}=standardSecond;
   assert.equal(standardTotal,2);
   assert.deepEqual(leanSecond,standardRest);
   assert.equal(leanSecond.items[0].author_rating,4.5);
   const compactSecond=await (await t.call(base+"&view=compact","GET",undefined,store,env)).json();
   assert.deepEqual(compactSecond,{...standardRest,items:standardRest.items.map(({author_rating,...item})=>item)});
  }
  for(const suffix of ["view=bad","view=compact&view=compact","total=omit","cursor=abc&total=include",
    "cursor=abc&total=omit&total=omit","cursor=abc&view=compact&total=omit",
    "cursor=abc&cursor=def&total=omit"]){
   assert.equal((await t.call(root+"?"+suffix,"GET",undefined,{},env)).status,400,suffix);
  }
  assert.equal((await t.call("apps/first-app/stats?view=compact","GET",undefined,{},env)).status,404);
  assert.equal((await t.call(root+"?view=compact","GET",undefined,{...store,Authorization:"Bearer "+"a".repeat(64)},env)).status,404);
  assert.equal((await t.call("comments/"+hidden+"/replies?view=compact","GET",undefined,store,env)).status,404);
 }finally{t.sqlite.close();}
});

test("only public V1 and V2 snapshots share edge-cached bodies; no cookie or CORS reuse",async()=>{
 const data=new Map();
 const t=fixture({
  async match(req){return data.get(req.url)?.clone();},
  async put(req,res){data.set(req.url,res.clone());}
 });
 const route=PREFIX+"catalog-rankings";
 const start=t.readCount();
 const v1=await t.req(route);
 assert.equal(v1.status,200);
 assert.equal((await v1.text()).split("\n")[0],"PSVA-RANKINGS-1");
 assert.equal(t.readCount()-start,2); // scope check and aggregate
 const hitStart=t.readCount();
 const hit=await t.req(route,{headers:{Origin:"https://vegettosan.github.io"}});
 assert.equal(hit.status,200);
 assert.equal(hit.headers.get("Access-Control-Allow-Origin"),"https://vegettosan.github.io");
 assert.equal(t.readCount()-hitStart,1); // still checks production scope
 const beforeV2=t.readCount();
 const v2=await t.req(route+"?v=2");
 assert.equal(t.readCount()-beforeV2,1); // V1 already populated V2.
 assert.equal((await v2.text()).split("\n")[0],"PSVA-RANKINGS-2");
 assert.equal(data.size,2);
 const denied=await t.req(route,{headers:{Cookie:"session=not-public"}});
 assert.equal(denied.status,404);
 assert.equal((await t.req(route)).headers.get("Access-Control-Allow-Origin"),null);
 const stats=await t.req(PREFIX+"apps/first-app/stats");
 assert.equal(stats.status,200);
 assert.equal(data.size,2);
 const off=await t.req(route,{}, {...t.env,ACCOUNTS_ENABLED:"false"});
 assert.equal(off.status,404);
});
test("snapshot cache errors do not break either supported version",async()=>{
 const t=fixture({async match(){throw Error("not available");},async put(){throw Error("storage unavailable");}});
 for(const [suffix,expected] of [["","PSVA-RANKINGS-1"],["?v=2","PSVA-RANKINGS-2"]]){
  const v=await t.req(PREFIX+"catalog-rankings"+suffix);
  assert.equal(v.status,200);assert.equal((await v.text()).split("\n")[0],expected);
 }
});

test("same-isolate misses share one aggregate across both public ranking formats",async()=>{
 const t=fixture({async match(){return undefined;},async put(){}},
  ()=>new Promise(resolve=>setTimeout(resolve,35)));
 try{
  const route=PREFIX+"catalog-rankings",before=t.readCount(),store="https://vegettosan.github.io";
  const [first,second,other]=await Promise.all([t.req(route),t.req(route,{headers:{Origin:store}}),t.req(route+"?v=2")]);
  assert.equal(await first.text(),"PSVA-RANKINGS-1\n");
  assert.equal(await second.text(),"PSVA-RANKINGS-1\n");
  assert.equal(await other.text(),"PSVA-RANKINGS-2\n");
  assert.equal(first.headers.get("Access-Control-Allow-Origin"),null);
  assert.equal(second.headers.get("Access-Control-Allow-Origin"),store);
  assert.equal(t.readCount()-before,4); // 3 scope checks and just 1 aggregate.
 }finally{t.sqlite.close();}
});

test("failed coalesced lookup releases the lease for another reader",async()=>{
 let tries=0;
 const t=fixture({async match(){return undefined;},async put(){}},async()=>{
  if(++tries===1){await new Promise(resolve=>setTimeout(resolve,25));throw Error("temporary D1 error");}
 });
 try{
  const route=PREFIX+"catalog-rankings";
  const [first,second]=await Promise.all([t.req(route),t.req(route)]);
  assert.deepEqual([first.status,second.status],[503,200]);
  assert.equal(await second.text(),"PSVA-RANKINGS-1\n");
  assert.equal(tries,2);
 }finally{t.sqlite.close();}
});

test("a stalled leader cannot block another ranking reader",async()=>{
 let releaseLeader,entered,tries=0;
 const pause=new Promise(resolve=>{releaseLeader=resolve;});
 const started=new Promise(resolve=>{entered=resolve;});
 const t=fixture({async match(){return undefined;},async put(){}},async()=>{
  if(++tries===1){entered();await pause;}
 });
 const route=PREFIX+"catalog-rankings";
 const leader=t.req(route);
 try{
  await started;
  const next=await t.req(route);
  assert.equal(next.status,200);
  assert.equal(await next.text(),"PSVA-RANKINGS-1\n");
  assert.equal(tries,2);
 }finally{
  releaseLeader();
  await leader;
  t.sqlite.close();
 }
});

test("rating summary cache shares only public counts; vote receipt and viewer stay fresh",async()=>{
 const items=new Map();
 const cache={async match(key){return items.get(key.url)?.clone();},
  async put(key,res){items.set(key.url,res.clone());},async delete(key){return items.delete(key.url);}};
 const t=fixture(undefined,undefined,cache);
 try{
  const stats="apps/first-app/stats",vote="apps/first-app/rating";
  const cookie=await t.register(),link=await t.link(cookie),other=await t.register("other-credential");
  const auth={Authorization:"Bearer "+link.session_token,"X-PSVA-Mutation-Stats":"1"};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  assert.equal((await t.call(vote,"PUT",{score:4.5},auth,open)).status,200);
  const count=t.aggregateCount();
  const native=await t.call(stats,"GET",undefined,auth);
  assert.equal(native.headers.get("Cache-Control"),"no-store");
  assert.equal((await native.json()).my_rating,4.5);
  const otherData=await (await t.call(stats,"GET",undefined,{Cookie:other})).json();
  assert.equal(otherData.my_rating,null);
  const publicData=await (await t.call(stats,"GET")).json();
  assert.ok(!Object.hasOwn(publicData,"my_rating"));
  assert.equal(publicData.average_rating,4.5);
  assert.equal(t.aggregateCount()-count,1);
  for(const res of items.values()){
   const payload=await res.clone().json();
   assert.deepEqual(Object.keys(payload.summary).sort(),["average_rating","rating_histogram","rating_histogram_half","ratings_count"]);
  }
  const receipt=await (await t.call(vote,"PUT",{score:5},auth,open)).json();
  assert.equal(receipt.my_rating,5);assert.equal(receipt.average_rating,5);
  assert.equal(items.size,0);
  assert.equal((await (await t.call(stats,"GET",undefined,auth)).json()).average_rating,5);
  // Fresh application counts are loaded separately from the cached histogram.
  t.sqlite.exec("UPDATE app_stats SET downloads_completed=123,comments_count=7 WHERE app_id='first-app'");
  const now=t.aggregateCount(),fresh=await (await t.call(stats,"GET")).json();
  assert.equal(fresh.downloads_completed,123);assert.equal(fresh.comments_count,7);
  assert.equal(t.aggregateCount(),now);
 }finally{t.sqlite.close();}
});

test("rating cache failure falls back to the exact D1 result",async()=>{
 const blocked=async()=>{throw Error("cache unavailable");};
 const t=fixture(undefined,undefined,{match:blocked,put:blocked,delete:blocked});
 try{
  const cookie=await t.register(),link=await t.link(cookie);
  const auth={Authorization:"Bearer "+link.session_token,"X-PSVA-Mutation-Stats":"1"};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const res=await t.call("apps/first-app/rating","PUT",{score:2.5},auth,open);
  assert.equal(res.status,200);assert.equal((await res.json()).my_rating,2.5);
  const fresh=await t.call("apps/first-app/stats","GET");
  assert.equal(fresh.status,200);assert.equal((await fresh.json()).average_rating,2.5);
 }finally{t.sqlite.close();}
});

test("ranking reuses the edge result for five minutes without extending client cache headers",async()=>{
 const snapshots=new Map();
 let edgeRemaining;
 const t=fixture({
  async put(key,res){snapshots.set(key.url,res.clone());},
  async match(key){
   const hit=snapshots.get(key.url);
   if(!hit)return undefined;
   if(edgeRemaining===undefined)return hit.clone();
   const headers=new Headers(hit.headers);
   headers.set("X-PSVA-Edge-Expires",String(Date.now()+edgeRemaining));
   return new Response(hit.clone().body,{headers});
  }
 });
 try{
  const path=PREFIX+"catalog-rankings";
  const initial=await t.req(path);
  assert.equal(initial.headers.get("Cache-Control"),"public, max-age=180");
  for(const hit of snapshots.values()){
   assert.equal(hit.headers.get("Cache-Control"),"public, max-age=300");
   assert.ok(Number(hit.headers.get("X-PSVA-Edge-Expires"))-Date.now()>290000);
  }
  const before=t.readCount();
  const hit=await t.req(path+"?v=2");
  assert.equal(hit.headers.get("Cache-Control"),"public, max-age=180");
  assert.equal(hit.headers.get("X-PSVA-Edge-Expires"),null);
  assert.equal(t.readCount()-before,1);
  edgeRemaining=24000;
  const nearExpiry=await t.req(path);
  assert.match(nearExpiry.headers.get("Cache-Control"),/^public, max-age=2[0-4]$/);
 }finally{t.sqlite.close();}
});

test("reply notices are opt-in, recipient-scoped, grouped and cursor-safe on native activity",async()=>{
 const t=fixture();
 try{
  const author=await t.link(await t.register()),publicName="Second Tester";
  const responder=await t.link(await t.register("second-credential"));
  const auth={Authorization:"Bearer "+author.session_token};
  const replyAuth={Authorization:"Bearer "+responder.session_token};
  const open={...t.env,ACCOUNTS_WRITES_OPEN:"true"};
  const req=(headers,env=t.env)=>t.call("me/activity","GET",undefined,headers,env);
  const notices=(cursor,account)=>({"X-PSVA-Reply-Cursor":cursor,...(account?{"X-PSVA-Reply-Account":account}:{})});
  const activity=async(headers)=>await (await req(headers)).json();
  const post=async(headers,app,body,parent_id=null,request_id=crypto.randomUUID())=>{
   const r=await t.call("apps/"+app+"/comments","POST",{body,parent_id,request_id},headers,open);
   assert.ok(r.status===200||r.status===201);
   return (await r.json()).id;
  };
  assert.equal((await req(notices("0"))).status,401);
  const start=await activity({...auth,...notices("0")});
  assert.equal(start.reply_notifications.cursor,"0");
  const account=start.reply_notifications.account_id;
  const second=(await activity({...replyAuth,...notices("0")})).reply_notifications.account_id;
  assert.notEqual(account,second);
  t.sqlite.prepare("UPDATE users SET display_name=? WHERE id=?").run(publicName,second);
  const root=await post(auth,"first-app","Private fixture body not part of notices");
  const other=await post(auth,"second-app","Other root");
  await post(auth,"first-app","Own reply never notifies",root);
  const duplicate=crypto.randomUUID();
  const visible=await post(replyAuth,"first-app","One visible reply",root,duplicate);
  assert.equal(await post(replyAuth,"first-app","One visible reply",root,duplicate),visible);
  await post(replyAuth,"first-app","Two visible replies",root);
  const hidden=await post(replyAuth,"first-app","Hidden reply",root);
  t.sqlite.prepare("UPDATE comments SET status='hidden' WHERE id=?").run(hidden);
  await post(replyAuth,"second-app","Other reply",other);
  let before=t.readCount();
  const legacy=await activity(auth),legacyReads=t.readCount()-before;
  assert.deepEqual(Object.keys(legacy),["display_name","comments_count","rated_apps_count"]);
  before=t.readCount();
  const r=await req({...auth,...notices("0",account)});
  assert.equal(r.headers.get("Cache-Control"),"no-store");
  const grouped=await r.json();
  assert.equal(t.readCount()-before,legacyReads);
  assert.deepEqual(grouped.reply_notifications.items,[
   {app_id:"second-app",comment_id:other,author_name:publicName,count:1},
   {app_id:"first-app",comment_id:root,author_name:publicName,count:2}
  ]);
  assert.equal(grouped.reply_notifications.more,false);
  const cursor=grouped.reply_notifications.cursor;
  assert.match(cursor,/^[1-9][0-9]*$/);
  assert.doesNotMatch(JSON.stringify(grouped),/fixture body|One visible|Two visible|Hidden reply/);
  assert.deepEqual((await activity({...auth,...notices(cursor,account)})).reply_notifications.items,[]);
  assert.deepEqual((await activity({...auth,...notices("9007199254740991",second)})).reply_notifications.items,
    grouped.reply_notifications.items);
  assert.deepEqual((await activity({...replyAuth,...notices("0",account)})).reply_notifications.items,[]);
  assert.equal(Object.hasOwn(await activity({...auth,...notices("9007199254740992",account)}),"reply_notifications"),false);
  t.sqlite.exec("UPDATE apps SET active=0 WHERE id='second-app'");
  const trimmed=await activity({...auth,...notices("0",account)});
  assert.deepEqual(trimmed.reply_notifications.items.map(x=>x.app_id),["first-app"]);
  t.sqlite.prepare("UPDATE comments SET status='hidden' WHERE id=?").run(root);
  assert.deepEqual((await activity({...auth,...notices("0",account)})).reply_notifications.items,[]);
  t.sqlite.exec("DROP TRIGGER accounts_reply_notice_after_insert; DROP TABLE accounts_reply_notice_events;");
  const rollout=await req({...auth,...notices("0",account)});
  assert.equal(rollout.status,200);
  assert.equal(Object.hasOwn(await rollout.json(),"reply_notifications"),false);
 }finally{t.sqlite.close();}
});

test("reply-notice inbox uses an indexed recipient range and bounds event reads",async()=>{
 const t=fixture();
 try{
  const owner=await t.link(await t.register()),second=await t.link(await t.register("bulk-credential"));
  const one={Authorization:"Bearer "+owner.session_token,"X-PSVA-Reply-Cursor":"0"};
  const two={Authorization:"Bearer "+second.session_token,"X-PSVA-Reply-Cursor":"0"};
  const snapshot=async(auth)=>(await (await t.call("me/activity","GET",undefined,auth)).json()).reply_notifications;
  const id1=(await snapshot(one)).account_id,id2=(await snapshot(two)).account_id;
  t.sqlite.prepare("INSERT INTO comments(id,app_id,user_id,body) VALUES('root','first-app',?,'Comment')").run(id1);
  const ins=t.sqlite.prepare("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES(?,'first-app',?,'Reply','root')");
  for(let i=0;i<105;i++)ins.run("bulk-"+i,id2);
  const result=await snapshot(one);
  assert.equal(result.more,true);
  assert.equal(result.cursor,"105");
  assert.equal(result.items.length,1);
  assert.equal(result.items[0].count,20);
  const plan=t.sqlite.prepare("EXPLAIN QUERY PLAN SELECT cursor,reply_id FROM accounts_reply_notice_events WHERE recipient_id=? AND cursor>? ORDER BY cursor DESC LIMIT 81").all(id1,0);
  assert.ok(plan.some(row=>/COVERING INDEX idx_accounts_reply_notice_inbox/.test(row.detail)));
  assert.equal(t.sqlite.prepare("SELECT count(*) AS n FROM accounts_reply_notice_events").get().n,105);
  assert.equal(await t.call("me/activity","GET",undefined,{...one,Origin:ORIGIN}).then(r=>r.status),401);
 }finally{t.sqlite.close();}
});

test("shared reply markers survive relink and are bounded, owned and monotonic",async()=>{
 const t=fixture();
 try{
  const ownerCredential=await t.register(), owner=await t.link(ownerCredential);
  const other=await t.link(await t.register("shared-notices-second"));
  const ownerAuth={Authorization:"Bearer "+owner.session_token};
  const otherAuth={Authorization:"Bearer "+other.session_token};
  const flags={"X-PSVA-Reply-Protocol":"2","X-PSVA-Reply-Cursor":"0"};
  const activity=async(auth,more={})=>(await (await t.call("me/activity","GET",undefined,{...auth,...flags,...more})).json()).reply_notifications;
  const ack=(auth,cursor)=>t.call("reply-notices/seen","POST",{cursor},auth);
  const ownerId=(await activity(ownerAuth)).account_id, otherId=(await activity(otherAuth)).account_id;
  const insert=t.sqlite.prepare("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES(?,'first-app',?,'Reply',?)");
  insert.run("shared-root",ownerId,null);
  insert.run("other-root",otherId,null);
  for(let i=1;i<=22;i++)insert.run("shared-reply-"+i,otherId,"shared-root");
  insert.run("other-reply",ownerId,"other-root");
  const local={"X-PSVA-Reply-Cursor":"22","X-PSVA-Reply-Account":ownerId};
  const before=t.readCount();
  assert.equal((await t.call("me/activity","GET",undefined,ownerAuth)).status,200);
  const primaryReads=t.readCount()-before;
  const beforeShared=t.readCount(), first=await activity(ownerAuth,local);
  assert.equal(t.readCount()-beforeShared,primaryReads);
  assert.equal(first.protocol,2);
  assert.equal(first.seen_cursor,"0");
  assert.equal(first.cursor,"20");
  assert.equal(first.more,true);
  assert.equal(first.items[0].count,20);
  assert.equal((await ack({},first.cursor)).status,401);
  assert.equal((await ack(ownerAuth,"9007199254740992")).status,400);
  assert.equal((await ack(otherAuth,first.cursor)).status,200);
  assert.equal((await activity(otherAuth)).seen_cursor,"0");
  assert.equal((await ack(ownerAuth,first.cursor)).status,200);
  assert.equal((await ack(ownerAuth,"1")).status,200);
  const ownerSecond=await t.link(ownerCredential);
  const ownerSecondAuth={Authorization:"Bearer "+ownerSecond.session_token};
  const next=await activity(ownerSecondAuth);
  assert.equal(next.account_id,ownerId);
  assert.equal(next.seen_cursor,"20");
  assert.equal(next.cursor,"22");
  assert.equal(next.items[0].count,2);
  assert.equal((await ack(ownerSecondAuth,next.cursor)).status,200);
  assert.deepEqual((await activity(ownerAuth)).items,[]);
  assert.equal(t.sqlite.prepare("SELECT count(*) AS n FROM accounts_reply_notice_seen").get().n,1);
 }finally{t.sqlite.close();}
});

test("production Vita sessions remain valid after the old daily TTL and are still revocable",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register(),device=await t.link(cookie);
  assert.deepEqual(Object.keys(device).sort(),["device_id","expires_in","session_token"]);
  assert.equal(device.expires_in,86400); // Legacy Vita clients require this wire format.
  const auth={Authorization:"Bearer "+device.session_token};
  t.sqlite.exec("UPDATE sessions SET created_at=unixepoch()-172800 WHERE token_hash IN (SELECT token_hash FROM beta_session_context WHERE kind='vita')");
  const {expires_at}=t.sqlite.prepare("SELECT expires_at FROM sessions JOIN beta_session_context USING(token_hash) WHERE kind='vita'").get();
  assert.equal(expires_at,253402300799);
  assert.equal((await t.call("me","GET",undefined,auth)).status,200);
  assert.equal((await t.call("me/activity","GET",undefined,auth)).status,200);
  assert.equal((await t.browser("devices/"+device.device_id,"DELETE",undefined,cookie)).status,200);
  assert.equal((await t.call("me","GET",undefined,auth)).status,401);

  const again=await t.link(cookie);
  const authAgain={Authorization:"Bearer "+again.session_token};
  assert.equal((await t.call("auth/logout","POST",undefined,authAgain)).status,200);
  assert.equal((await t.call("me","GET",undefined,authAgain)).status,401);
  assert.equal((await t.browser("devices","GET",undefined,cookie)).status,200);
 }finally{t.sqlite.close();}
});

test("persistence migration keeps live Vita sessions only and never revives expired accounts",async()=>{
 const t=fixture();
 try{
  const cookie=await t.register();
  const live=await t.link(cookie),expired=await t.link(cookie),revoked=await t.link(cookie);
  const expires=(d,n)=>t.sqlite.prepare("UPDATE sessions SET created_at=unixepoch()-1000,expires_at=unixepoch()+? WHERE token_hash=(SELECT token_hash FROM beta_session_context WHERE public_id=?)").run(n,d.device_id);
  expires(live,600);expires(expired,-600);expires(revoked,600);
  const revoke=await t.browser("devices/"+revoked.device_id,"DELETE",undefined,cookie);
  assert.equal(revoke.status,200);
  const get=d=>t.sqlite.prepare("SELECT expires_at,revoked_at FROM sessions JOIN beta_session_context USING(token_hash) WHERE public_id=?").get(d.device_id);
  const web=()=>t.sqlite.prepare("SELECT expires_at,revoked_at FROM sessions JOIN beta_session_context USING(token_hash) WHERE kind='web'").all();
  const before={expired:get(expired),revoked:get(revoked),web:web()};
  const sql=file("../production/accounts-persistent-vita-sessions.sql");
  t.sqlite.exec(sql);t.sqlite.exec(sql);
  assert.equal(get(live).expires_at,253402300799);
  assert.deepEqual(get(expired),before.expired);
  assert.deepEqual(get(revoked),before.revoked);
  assert.deepEqual(web(),before.web);
 }finally{t.sqlite.close();}
});
