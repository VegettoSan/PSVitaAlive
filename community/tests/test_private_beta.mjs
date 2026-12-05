import {DatabaseSync} from "node:sqlite";
import {readFileSync,readdirSync} from "node:fs";
import {test} from "node:test";
import assert from "node:assert/strict";
import {buildBeta} from "../beta/worker.mjs";
import publicReader from "../src/worker.js";
const migrations=new URL("../migrations/",import.meta.url);
const origin="https://community-beta.example";
const p="/v1/beta/";
const hdr={"Content-Type":"application/json",Origin:origin};
const providerToken="github_generated_token_example";
const betaConfig={BETA_ACCOUNT_WRITES:"true", BETA_AUTH_MODE:"github-lab", BETA_ORIGIN:origin,GITHUB_CLIENT_ID:"exampleClient123",
 GITHUB_CLIENT_SECRET:"synthetic_server_secret_only"};
const json=Response.json;
function setup(){
 const sqlite=new DatabaseSync(":memory:");sqlite.exec("PRAGMA foreign_keys=ON");
 for(const f of readdirSync(migrations).filter(x=>x.endsWith(".sql")).sort())sqlite.exec(readFileSync(new URL(f,migrations),"utf8"));
 sqlite.exec(readFileSync(new URL("../beta/schema.sql",import.meta.url),"utf8"));
 sqlite.exec(`INSERT INTO apps(id,title_id,active,catalog_revision) VALUES('test-port','TESTPORT1',1,'beta-test'),('other-port','TESTPORT2',1,'beta-test');
 INSERT INTO app_stats(app_id,downloads_completed) VALUES('test-port',8),('other-port',9); INSERT INTO beta_invites(subject) VALUES('111'),('222');`);
 const wrap=(text,args)=>({text,args,all:async()=>({success:true,results:sqlite.prepare(text).all(...args)})});
 const db={prepare(text){return {bind(...args){return wrap(text,args);}}},async batch(stmts){
  sqlite.exec("BEGIN");try{const r=[];for(const st of stmts)r.push(await st.all());sqlite.exec("COMMIT");return r;}
  catch(e){sqlite.exec("ROLLBACK");throw e;}
 }};
 let githubCalls=0,sub=111,expectedChallenge="";
 const app=buildBeta({githubFetch:async(url,init)=>{
  githubCalls++;
  if(url.endsWith("/access_token")){
   assert.equal(init.body.get("redirect_uri"),origin+p+"auth/github/callback");
   assert.equal(init.body.get("client_secret"),betaConfig.GITHUB_CLIENT_SECRET);
   assert.match(init.body.get("code_verifier"),/^[a-f0-9]{64}$/);
   const hash=await crypto.subtle.digest("SHA-256",new TextEncoder().encode(init.body.get("code_verifier")));
   assert.equal(Buffer.from(hash).toString("base64url"),expectedChallenge);
   return json({access_token:providerToken});
  }
  assert.equal(url,"https://api.github.com/user");
  assert.equal(init.headers.Authorization,"Bearer "+providerToken);
  return json({id:sub,login:"vita-user-"+sub,email:"private@example.test"});
 }});
 const env={...betaConfig,BETA_DB:db};
 function request(path,params={},config=env){return app.fetch(new Request(origin+path,params),config);}
 function send(path,method,input,credential={}){return request(p+path,{method,headers:{...hdr,...credential},body:JSON.stringify(input)});}
 async function login(subject=111){
  sub=subject;
  const start=await request(p+"auth/github/start",{method:"POST",headers:{Origin:origin}});
  assert.equal(start.status,303);const u=new URL(start.headers.get("Location"));
  assert.equal(u.origin,"https://github.com");assert.equal(u.searchParams.get("scope"),"");
  expectedChallenge=u.searchParams.get("code_challenge");
  assert.equal(u.searchParams.get("code_challenge_method"),"S256");
  const loginCookie=start.headers.getSetCookie()[0];
  assert.match(loginCookie,/^__Host-psva_beta_login=.*; HttpOnly; Secure; SameSite=Lax/);
  const callback=p+"auth/github/callback?state="+u.searchParams.get("state")+"&code=temporary-code";
  assert.equal((await request(callback,{headers:{Cookie:loginCookie.split(";")[0].replace(/\.[a-f0-9]+$/,".bad")}})).status,401);
  const r=await request(callback,{headers:{Cookie:loginCookie.split(";")[0]}});
  assert.equal((await request(callback,{headers:{Cookie:loginCookie.split(";")[0]}})).status,401);
  if(subject===999){assert.equal(r.status,403);return null;}
  assert.equal(r.status,303);assert.equal(r.headers.get("Location"),"/beta/");
  const cookie=r.headers.getSetCookie().find(c=>c.startsWith("__Host-psva_beta_session"));
  assert.match(cookie,/; HttpOnly; Secure; SameSite=Strict/);
  assert.ok(!r.headers.getSetCookie().join(";").includes(providerToken));
  return cookie.split(";")[0];
 }
 async function device(cookie){
  const started=await request(p+"device/start",{method:"POST"});assert.equal(started.status,201);const pair=await started.json();
  const info={device_code:pair.device_code};
  // Native device fetches have no Origin header at all.
  const exchange=()=>request(p+"device/exchange",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(info)});
  assert.equal((await exchange()).status,202);
  assert.equal((await send("device/approve","POST",{user_code:pair.user_code},{Cookie:cookie,Origin:"https://other.example"})).status,401);
  assert.equal((await send("device/approve","POST",{user_code:pair.user_code},{Cookie:cookie})).status,200);
  assert.equal((await send("device/approve","POST",{user_code:pair.user_code},{Cookie:cookie})).status,409);
  const together=await Promise.all([exchange(),exchange()]);
  assert.deepEqual(together.map(r=>r.status).sort(),[201,409]);
  const linked=await together.find(r=>r.status===201).json();
  assert.notEqual(sqlite.prepare("SELECT token_hash FROM sessions JOIN beta_session_context USING(token_hash) WHERE public_id=?").get(linked.device_id).token_hash,linked.session_token);
  return linked;
 }
 const native=(path,method,body,bearer,extra={})=>request(p+path,{method,headers:{Authorization:"Bearer "+bearer,"Content-Type":"application/json",...extra},body:body===undefined?undefined:JSON.stringify(body)});
 return {sqlite,db,env,request,send,login,device,native,calls:()=>githubCalls};
}
test("disabled, public or different origins cannot enter the beta or access D1",async()=>{
 const t=setup();
 try{
  assert.equal((await t.request("/beta/",{},{...t.env,BETA_ACCOUNT_WRITES:"false",BETA_DB:{prepare(){throw Error("unexpected");}}})).status,404);
  assert.equal((await t.request(p+"device/start",{method:"POST"},{...t.env,DB:t.db})).status,404);
  assert.equal((await t.request("/beta/",{},{...t.env,BETA_ORIGIN:"https://api-psvitaalive.vegettosandev.com"})).status,404);
  const page=await t.request("/beta/");assert.equal(page.status,200);
  assert.match(page.headers.get("Content-Security-Policy"),/frame-ancestors 'none'/);
  assert.equal(page.headers.get("Cache-Control"),"no-store");
 }finally{t.sqlite.close();}
});
test("GitHub login requires state, PKCE and explicit invitation; private fields are never persisted",async()=>{
 const t=setup();
 try {
  assert.equal((await t.request(p+"auth/github/start",{method:"POST",headers:{Origin:"https://other.example"}})).status,404);
  assert.equal(await t.login(999),null);
  assert.equal(t.sqlite.prepare("SELECT count(*) AS n FROM users").get().n,0);
  const cookie=await t.login();
  const users=t.sqlite.prepare("SELECT provider_subject,display_name FROM users").all();
  assert.equal(users.length,1);assert.equal(users[0].provider_subject,"111");
  assert.ok(!JSON.stringify(users).includes("@"));
  assert.equal((await t.request(p+"devices",{headers:{Cookie:cookie}})).status,200);
  assert.equal((await t.send("auth/logout","POST",{}, {Cookie:cookie})).status,200);
  assert.equal((await t.request(p+"devices",{headers:{Cookie:cookie}})).status,401);
  assert.equal(t.calls(),4);
 }finally{t.sqlite.close();}
});
test("device approval is cross-site safe, one-use and revocable",async()=>{
 const t=setup();
 try{
  const cookie=await t.login(), link=await t.device(cookie);
  const list=await (await t.request(p+"devices",{headers:{Cookie:cookie}})).json();
  assert.equal(list.items[0].id,link.device_id);
  const escaped=await t.request(p+"apps/test-port/stats",{headers:{Authorization:"Bearer "+link.session_token,Origin:origin}});
  assert.equal(escaped.status,401);
  assert.equal((await t.native("apps/test-port/stats","GET",undefined,link.session_token)).status,200);
  assert.equal((await t.request(p+"devices/"+link.device_id,{method:"DELETE",headers:{Cookie:cookie,Origin:origin}})).status,200);
  assert.equal((await t.native("apps/test-port/stats","GET",undefined,link.session_token)).status,401);
 }finally{t.sqlite.close();}
});
test("same Vita session persists only owned comments, direct replies, one editable rating and a report",async()=>{
 const t=setup();
 try{
  const first=await t.device(await t.login(111)), second=await t.device(await t.login(222));
  const a=(path,m,body)=>t.native(path,m,body,first.session_token);
  const b=(path,m,body)=>t.native(path,m,body,second.session_token);
  const comment={body:"Synthetic comment",request_id:crypto.randomUUID(),parent_id:null};
  const r=await a("apps/test-port/comments","POST",comment);
  assert.equal(r.status,201);const {id}=await r.json();
  assert.equal((await a("apps/test-port/comments","POST",comment)).status,200);
  assert.equal((await a("apps/test-port/comments","POST",{...comment,body:"different"})).status,409);
  const body={body:"Synthetic direct reply",parent_id:id,request_id:crypto.randomUUID()};
  assert.equal((await b("apps/other-port/comments","POST",body)).status,409);
  const reply=await b("apps/test-port/comments","POST",body);assert.equal(reply.status,201);
  assert.equal((await a("apps/test-port/comments","POST",{...body,parent_id:(await reply.json()).id,request_id:crypto.randomUUID()})).status,409);
  assert.equal((await b("comments/"+id,"PATCH",{body:"not my comment"})).status,404);
  assert.equal((await a("comments/"+id,"PATCH",{body:"Edited by author"})).status,200);
  assert.equal((await a("apps/test-port/rating","PUT",{score:4})).status,200);
  assert.equal((await a("apps/test-port/rating","PUT",{score:5})).status,200);
  assert.equal((await b("apps/test-port/rating","PUT",{score:4})).status,200);
  assert.equal((await b("comments/"+id+"/report","POST",{reason:"test report"})).status,201);
  assert.equal((await b("comments/"+id+"/report","POST",{reason:"duplicate"})).status,409);
  const activityA=await (await a("me/activity","GET")).json();
  const activityB=await (await b("me/activity","GET")).json();
  assert.equal(typeof activityA.display_name,"string");
  assert.deepEqual([activityA.comments_count,activityA.rated_apps_count],[1,1]);
  assert.deepEqual([activityB.comments_count,activityB.rated_apps_count],[1,1]);
  assert.equal((await a("me/activity?user_id=222","GET")).status,404);
  assert.equal((await t.native("me/activity","GET",undefined,"0".repeat(64))).status,401);
  const stats=await (await a("apps/test-port/stats","GET")).json();
  assert.equal(stats.comments_count,2);assert.equal(stats.ratings_count,2);assert.equal(stats.average_rating,4.5);
  assert.equal(stats.downloads_completed,8);
  const visible=await (await a("apps/test-port/comments?limit=2","GET")).json();
  assert.equal(visible.items[0].body,"Edited by author");
  assert.equal(visible.items[0].reply_count,1);
  assert.equal(visible.items[0].author_rating,undefined); // older Vita clients
  const opt={"X-PSVA-Comment-Rating":"1"};
  const withRating=async (path)=> (await t.native(path,"GET",undefined,first.session_token,opt)).json();
  const enriched=await withRating("apps/test-port/comments?limit=2");
  assert.equal(enriched.items[0].author_rating,5);
  assert.equal((await withRating("comments/"+id+"/replies?limit=2")).items[0].author_rating,4);
  const ownReply=await a("apps/test-port/comments","POST",{
   body:"Author follows up on their own comment", parent_id:id, request_id:crypto.randomUUID()
  });
  assert.equal(ownReply.status,201);
  const {id:ownId}=await ownReply.json();
  assert.ok((await withRating("comments/"+id+"/replies?limit=10")).items.some(row=>row.id===ownId));
  await b("apps/other-port/rating","PUT",{score:2});
  const other={body:"No vote for this app",parent_id:null,request_id:crypto.randomUUID()};
  assert.equal((await a("apps/other-port/comments","POST",other)).status,201);
  assert.equal((await withRating("apps/other-port/comments")).items[0].author_rating,undefined);
  t.sqlite.exec("UPDATE users SET status='blocked' WHERE provider_subject='111'");
  assert.equal((await a("apps/test-port/stats","GET")).status,401);
  const next=await (await b("apps/test-port/stats","GET")).json();
  assert.equal(next.comments_count,0);assert.equal(next.ratings_count,1);
  assert.equal(next.downloads_completed,8);
  assert.equal((await b("auth/logout","POST")).status,200);
  assert.equal((await b("me/activity","GET")).status,401);
 }finally{t.sqlite.close();}
});

test("beta v3 preserves old votes and reads exact half stars without changing legacy clients",async()=>{
 const t=setup();
 try{
  const first=await t.device(await t.login(111)),second=await t.device(await t.login(222));
  const beta3={"X-PSVA-Comment-Rating":"3"},beta2={"X-PSVA-Comment-Rating":"2"};
  const request=(link,path,method,body,extra=beta3)=>t.native(path,method,body,link.session_token,extra);
  const a=(path,method="GET",body,extra)=>request(first,path,method,body,extra);
  const b=(path,method="GET",body,extra)=>request(second,path,method,body,extra);
  const stats="apps/test-port/stats",rate="apps/test-port/rating",comments="apps/test-port/comments";
  assert.equal((await b(rate,"PUT",{score:4},{})).status,200);
  const schema=readFileSync(new URL("../beta/ratings-half.sql",import.meta.url),"utf8");
  t.sqlite.exec(schema);t.sqlite.exec(schema);
  let data=await (await a(stats)).json();
  assert.deepEqual([data.ratings_count,data.average_rating,data.my_rating],[1,4,null]);
  assert.deepEqual(data.rating_histogram_half,[0,0,0,0,0,0,0,1,0,0]);
  for(const score of [0,0.75,5.5,"3.5"])
   assert.equal((await a(rate,"PUT",{score})).status,400);
  assert.equal((await a(rate,"PUT",{score:0.5},beta2)).status,400);
  let response=await a(rate,"PUT",{score:0.5});
  assert.equal(response.status,200);assert.deepEqual(await response.json(),{score:0.5});
  data=await (await a(stats)).json();
  assert.deepEqual([data.ratings_count,data.average_rating,data.my_rating],[2,2.25,0.5]);
  assert.deepEqual(data.rating_histogram,[1,0,0,1,0]);
  assert.deepEqual(data.rating_histogram_half,[1,0,0,0,0,0,0,1,0,0]);
  assert.equal((await a(rate,"PUT",{score:3.5})).status,200);
  response=await a(comments,"POST",{body:"Synthetic rating",parent_id:null,request_id:crypto.randomUUID()});
  assert.equal(response.status,201);const {id}=await response.json();
  assert.equal((await a(comments,"POST",{body:"Synthetic reply",parent_id:id,request_id:crypto.randomUUID()})).status,201);
  data=await (await a(stats)).json();
  assert.deepEqual([data.ratings_count,data.average_rating,data.my_rating],[2,3.75,3.5]);
  assert.deepEqual(data.rating_histogram_half,[0,0,0,0,0,0,1,1,0,0]);
  assert.equal((await (await a(comments)).json()).items[0].author_rating,3.5);
  assert.equal((await (await a("comments/"+id+"/replies")).json()).items[0].author_rating,3.5);
  assert.equal((await (await a(comments,"GET",undefined,beta2)).json()).items[0].author_rating,4);
  const legacy=await (await a(stats,"GET",undefined,beta2)).json();
  assert.equal(legacy.average_rating,4);
  assert.ok(!Object.hasOwn(legacy,"rating_histogram_half"));
  assert.equal((await b("apps/other-port/stats")).status,200);
  assert.equal((await t.request(p+stats,{headers:beta3})).status,401);
  // An older client edits the same compatibility bucket; the old fraction
  // must be discarded rather than resurrected on a subsequent v3 read.
  assert.equal((await a(rate,"PUT",{score:4},{})).status,200);
  data=await (await a(stats)).json();
  assert.deepEqual([data.ratings_count,data.average_rating,data.my_rating],[2,4,4]);
  assert.equal(t.sqlite.prepare("SELECT COUNT(*) AS total FROM beta_exact_ratings").get().total,0);
 }finally{t.sqlite.close();}
});
test("pagination v2 is authenticated, scoped, exact across cursors, and opt-in",async()=>{
 const t=setup();
 try{
  const device=await t.device(await t.login()), v2={"X-PSVA-Comment-Rating":"2"};
  const get=(path,extra={})=>t.native(path,"GET",undefined,device.session_token,extra);
  const user=t.sqlite.prepare("SELECT id FROM users WHERE provider_subject='111'").get().id;
  t.sqlite.exec("INSERT INTO users(id,provider,provider_subject,display_name,status) VALUES('blocked','github','blocked','Blocked','blocked')");
  const seed=t.sqlite.prepare("INSERT INTO comments(id,app_id,user_id,parent_comment_id,body,status) VALUES(?,?,?,?,'Synthetic pagination fixture',?)");
  for(let i=0;i<15;i++)seed.run("root-"+i,"test-port",user,null,"visible");
  seed.run("hidden-root","test-port",user,null,"hidden");
  seed.run("blocked-root","test-port","blocked",null,"visible");
  seed.run("visible-reply","test-port",user,"root-0","visible");
  seed.run("visible-reply-b","test-port",user,"root-0","visible");
  seed.run("unrelated-reply","test-port",user,"root-1","visible");
  seed.run("hidden-reply","test-port",user,"root-0","hidden");
  seed.run("blocked-reply","test-port","blocked","root-0","visible");
  t.sqlite.prepare("INSERT INTO ratings(app_id,user_id,score) VALUES('test-port',?,4)").run(user);
  const rootPath="apps/test-port/comments?limit=10";
  assert.equal((await t.request(p+rootPath,{headers:v2})).status,401);
  const first=await (await get(rootPath,v2)).json();
  assert.equal(first.total_count,15);
  assert.equal(first.items.length,10);
  assert.ok(first.next_cursor);
  assert.equal(first.items[0].author_rating,4);
  const second=await (await get(rootPath+"&cursor="+first.next_cursor,v2)).json();
  assert.equal(second.total_count,15);
  assert.equal(second.items.length,5);
  assert.equal(second.next_cursor,null);
  assert.equal(new Set([...first.items,...second.items].map(x=>x.id)).size,15);
  const replies=await (await get("comments/root-0/replies?limit=1",v2)).json();
  assert.equal(replies.total_count,2);
  assert.equal(replies.items.length,1);
  const more=await (await get("comments/root-0/replies?limit=1&cursor="+replies.next_cursor,v2)).json();
  assert.equal(more.total_count,2);
  assert.equal(more.items.length,1);
  assert.equal(more.next_cursor,null);
  const empty=await (await get("apps/other-port/comments",v2)).json();
  assert.deepEqual(empty,{app_id:"other-port",items:[],next_cursor:null,total_count:0});
  assert.equal((await get("comments/no-such-root/replies",v2)).status,404);
  assert.equal((await get("comments/hidden-root/replies",v2)).status,404);
  const oldRating=await (await get(rootPath,{"X-PSVA-Comment-Rating":"1"})).json();
  const legacy=await (await get(rootPath)).json();
  const publicPage=await (await publicReader.fetch(new Request(origin+"/v1/"+rootPath,{headers:v2}),{DB:t.db})).json();
  assert.deepEqual(Object.keys(oldRating),["app_id","items","next_cursor"]);
  assert.equal(oldRating.items[0].author_rating,4);
  assert.deepEqual(Object.keys(legacy),["app_id","items","next_cursor"]);
  assert.equal(legacy.items[0].author_rating,undefined);
  assert.deepEqual(publicPage,legacy);
 }finally{t.sqlite.close();}
});

test("only a web moderator can resolve reports and audit visibility changes",async()=>{
 const t=setup();
 try{
  const a=await t.login(111), m=await t.login(222), c={Cookie:a}, mc={Cookie:m};
  const {id}=await (await t.send("apps/test-port/comments","POST",{body:"Synthetic moderation trial",parent_id:null,request_id:crypto.randomUUID()},c)).json();
  assert.equal((await t.send("comments/"+id+"/report","POST",{reason:"needs review"},mc)).status,201);
  assert.equal((await t.request(p+"moderation/reports",{headers:mc})).status,404);
  t.sqlite.exec("UPDATE users SET role='moderator' WHERE provider_subject='222'");
  const list=await (await t.request(p+"moderation/reports",{headers:mc})).json();
  assert.equal(list.items.length,1);
  const partner=await t.device(m);
  assert.equal((await t.native("moderation/comments/"+id,"POST",{action:"hide",reason:"no device moderator"},partner.session_token)).status,404);
  assert.equal((await t.send("moderation/comments/"+id,"POST",{action:"hide",reason:"synthetic reason"},mc)).status,200);
  assert.equal(t.sqlite.prepare("SELECT comments_count FROM app_stats WHERE app_id='test-port'").get().comments_count,0);
  assert.equal((await t.send("moderation/comments/"+id,"POST",{action:"hide",reason:"repeated"},mc)).status,409);
  assert.equal((await t.send("moderation/comments/"+id,"POST",{action:"restore",reason:"synthetic reason"},mc)).status,200);
  assert.equal(t.sqlite.prepare("SELECT comments_count FROM app_stats WHERE app_id='test-port'").get().comments_count,1);
  assert.equal((await t.send("moderation/reports/"+list.items[0].id,"POST",{action:"resolve",reason:"synthetic reason"},mc)).status,200);
  assert.equal((await (await t.request(p+"moderation/reports",{headers:mc})).json()).items.length,0);
  assert.deepEqual(t.sqlite.prepare("SELECT action FROM moderation_logs ORDER BY rowid").all().map(x=>x.action),["hide_comment","restore_comment","resolve_report"]);
 }finally{t.sqlite.close();}
});
