import { DatabaseSync } from "node:sqlite";
import { readFile } from "node:fs/promises";
import { test } from "node:test";
import assert from "node:assert/strict";
import preview from "../preview/worker.mjs";

const schema = await readFile(new URL("../preview/schema.sql",import.meta.url),"utf8");
const root = "https://comment-preview.example";
const operator = "a".repeat(64); // Test-only fixture, not used for any deployment.
const confirmation = "MW4HE5RCNZ4WQS2D";
const code_sha256 = Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256",
  new TextEncoder().encode(confirmation))),x=>x.toString(16).padStart(2,"0")).join("");
const admin = "/v1/internal/comment-preview/";
const vita = "/v1/preview/vita-comment";
const roots = "/v1/apps/dragon-ball-tap-battle/comments";
const replies = "/v1/comments/psva-preview-root/replies";
const operatorInit = {method:"POST",headers:{Authorization:"Bearer "+operator}};
function setup() {
  const db=new DatabaseSync(":memory:");
  db.exec("PRAGMA foreign_keys=ON");
  db.exec(schema);
  const D1={
    prepare(sql){return {bind(...args){return {sql,args,
      all:async()=>({success:true,results:db.prepare(sql).all(...args)})}}}},
    async batch(queries) {
      db.exec("BEGIN");
      try {
        const results=queries.map(({sql,args})=>({success:true,results:db.prepare(sql).all(...args)}));
        db.exec("COMMIT");
        return results;
      } catch(e){db.exec("ROLLBACK");throw e;}
    }
  };
  const env={PREVIEW_DB:D1,PREVIEW_ORIGIN:root,PREVIEW_OPERATOR_TOKEN:operator};
  return {db,env, call:(path,init)=>preview.fetch(new Request(root+path,init),env)};
}
function body(token,value) {
  return {method:"POST",headers:{Authorization:"Bearer "+token,"Content-Type":"application/json"},body:JSON.stringify(value)};
}
test("real staging SQL persists distinct PC and Vita comments across requests; closes cleanly",async()=>{
  const {db,call}=setup();
  try {
    assert.equal((await call(roots)).status,404);
    const open=await call(admin+"open",operatorInit);
    assert.equal(open.status,201);
    const {marker,expires_at}=await open.json();
    assert.match(marker,/^[a-f0-9]{10}$/);
    assert.ok(expires_at-Math.floor(Date.now()/1000)<=1800);
    assert.deepEqual(await (await call(roots)).json(),{app_id:"dragon-ball-tap-battle",items:[],next_cursor:null});
    assert.equal((await call(admin+"reply",operatorInit)).status,409);
    assert.equal((await call(admin+"publish",operatorInit)).status,201);
    let page=await (await call(roots)).json();
    assert.equal(page.items.length,1);
    assert.equal(page.items[0].body,"Comentario sintético "+marker);
    assert.equal(page.items[0].reply_count,0);
    assert.equal((await call(admin+"reply",operatorInit)).status,201);
    assert.equal((await call(admin+"arm-vita",body(operator,{code_sha256}))).status,201);
    assert.equal((await call(admin+"arm-vita",body(operator,{code_sha256}))).status,409);
    assert.equal((await call(vita,body("B".repeat(16),{body:"Vita test"}))).status,404);
    assert.equal((await call(vita,body(confirmation,{body:"😺".repeat(181)}))).status,400);
    assert.equal((await call(vita,body(confirmation,{body:"Vita prueba: canción 🎮"}))).status,201);
    assert.equal((await call(vita,body(confirmation,{body:"Must not replace text"}))).status,409);
    page=await (await call(roots+"?limit=1")).json();
    assert.equal(page.items[0].id,"psva-preview-vita-root");
    assert.equal(page.items[0].body,"[Vita · Prueba] Vita prueba: canción 🎮");
    assert.ok(page.next_cursor);
    const second=await (await call(roots+"?cursor="+page.next_cursor)).json();
    assert.equal(second.items[0].id,"psva-preview-root");
    assert.equal(second.items[0].reply_count,1);
    assert.equal((await (await call(replies)).json()).items[0].body,"Respuesta sintética "+marker);
    assert.equal((await call(admin+"close",operatorInit)).status,200);
    assert.equal((await call(roots)).status,404);
    assert.equal((await call(replies)).status,404);
    assert.equal((await call(vita,body(confirmation,{body:"Closed"}))).status,404);
    assert.equal((await call(admin+"open",operatorInit)).status,409);
    assert.equal(db.prepare("SELECT count(*) AS n FROM comments").get().n,0);
    assert.equal(db.prepare("SELECT vita_code_hash FROM psva_comment_preview_window").get().vita_code_hash,"");
  }finally{db.close();}
});
test("rejects other hosts, production binding, paths, unauthorized operations and expired access",async()=>{
  const {db,env,call}=setup();
  try{
    for(const path of ["/v1/health","/v1/apps/vitashell/comments","/v1/psvitaalive/download-events","/v1/internal/review-pilot"]) {
      assert.equal((await call(path,operatorInit)).status,404);
    }
    assert.equal((await call(admin+"open",{method:"POST"})).status,404);
    assert.equal((await call(admin+"open",{...operatorInit,headers:{...operatorInit.headers,Origin:"https://elsewhere.example"}})).status,400);
    assert.equal((await preview.fetch(new Request(root+admin+"open",operatorInit),{...env,DB:env.PREVIEW_DB})).status,404);
    assert.equal((await preview.fetch(new Request("https://wrong.example"+admin+"open",operatorInit),env)).status,404);
    assert.equal((await preview.fetch(new Request("http://comment-preview.example"+admin+"open",operatorInit),env)).status,404);
    assert.equal((await call(admin+"open",operatorInit)).status,201);
    assert.equal((await call(roots,{method:"POST"})).status,404);
    assert.equal((await call(admin+"arm-vita",body(operator,{code_sha256}))).status,201);
    db.exec("UPDATE psva_comment_preview_window SET vita_code_until=0");
    assert.equal((await call(vita,body(confirmation,{body:"Expired code"}))).status,404);
    db.exec("UPDATE psva_comment_preview_window SET expires_at=0");
    assert.equal((await call(roots)).status,404);
    assert.equal((await call(admin+"publish",operatorInit)).status,409);
    assert.equal((await call(admin+"close",operatorInit)).status,200);
  }finally{db.close();}
});

test("public Dragon Ball sheet projects synthetic reads only; no credentials or writes cross environments",async()=>{
  const {db,env,call}=setup();
  const {default:publicWorker}=await import("../src/worker.js");
  const live="https://api-psvitaalive.vegettosandev.com";
  const calls=[];
  let realComments=0;
  const DB={prepare(sql){return {bind(id){return {all:async()=>({success:true,results:
    sql.startsWith("SELECT a.id, s.downloads_completed") && id==="dragon-ball-tap-battle"
      ? [{id,downloads_completed:123,comments_count:realComments,stars_1:0,stars_2:0,stars_3:0,stars_4:0,stars_5:0}]
      : []})}},first:async()=>({ok:1})}}};
  const stageEnv={DB,COMMENT_PREVIEW_ORIGIN:root,COMMENT_PREVIEW_SERVICE:{
    fetch(request){calls.push([request.method,request.headers.get("Authorization"),request.url]);
      return preview.fetch(request,env);}
  }};
  const stats="/v1/apps/dragon-ball-tap-battle/stats";
  const fromPublic=(path,method="GET")=>publicWorker.fetch(new Request(live+path,{
    method,headers:{Authorization:"Bearer public-private-test",Origin:"https://vegettosan.github.io"}
  }),stageEnv);
  try {
    assert.equal((await fromPublic(roots)).status,404);
    assert.equal((await call(admin+"open",operatorInit)).status,201);
    assert.equal((await call(admin+"publish",operatorInit)).status,201);
    assert.equal((await call(admin+"reply",operatorInit)).status,201);
    const sr=await fromPublic(stats);
    assert.equal(sr.status,200);
    assert.equal(sr.headers.get("x-psva-preview"),"synthetic");
    assert.equal(sr.headers.get("cache-control"),"no-store");
    const s=await sr.json();
    assert.equal(s.average_rating,4.5);
    assert.equal(s.downloads_completed,123);
    assert.equal(s.comments_count,2);
    assert.deepEqual(s.rating_histogram,[0,0,0,1,1]);
    assert.equal((await (await fromPublic(roots)).json()).items.length,1);
    assert.equal((await (await fromPublic(replies)).json()).items.length,1);
    const count=calls.length;
    assert.equal((await fromPublic(roots,"POST")).status,405);
    assert.equal((await fromPublic(vita,"POST")).status,404);
    assert.equal((await fromPublic("/v1/apps/vitashell/comments")).status,404);
    assert.equal(calls.length,count);
    assert.ok(calls.every(c=>c[0]==="GET"&&c[1]===null));
    realComments=1;
    const real=await fromPublic(stats);
    assert.equal(real.headers.get("x-psva-preview"),null);
    assert.equal((await real.json()).comments_count,1);
    assert.equal((await fromPublic(roots)).headers.get("x-psva-preview"),null);
    realComments=0;
    assert.equal((await call(admin+"close",operatorInit)).status,200);
    const restored=await fromPublic(stats);
    assert.equal(restored.headers.get("x-psva-preview"),null);
    assert.equal((await restored.json()).downloads_completed,123);
    assert.equal(db.prepare("SELECT count(*) AS n FROM ratings").get().n,0);
  }finally{db.close();}
});

test("untimed isolated rehearsal accepts several distinct comments, deduplicates, caps and cleans",async()=>{
  const {db,env,call}=setup();
  try {
    assert.equal((await call(admin+"open",operatorInit)).status,201);
    assert.equal((await call(admin+"publish",operatorInit)).status,201);
    assert.equal((await call(admin+"reply",operatorInit)).status,201);
    db.prepare("UPDATE psva_comment_preview_window SET marker='dbtb-vita-rehearsal',expires_at=0,vita_code_hash=?,vita_code_until=0").run(code_sha256);
    const safe={...env};delete safe.PREVIEW_OPERATOR_TOKEN;
    const stage=(path,init)=>preview.fetch(new Request(root+path,init),safe);
    assert.equal((await stage(roots)).status,200);
    assert.equal((await stage(admin+"close",operatorInit)).status,404);
    assert.equal((await stage(vita,body("A".repeat(16),{body:"not authorized"}))).status,404);
    const ids=new Set();
    for(let i=0;i<12;i++){
      const response=await stage(vita,body(confirmation,{body:"Synthetic round "+i}));
      assert.equal(response.status,201);
      const data=await response.json();
      assert.match(data.id,/^psva-preview-vita-root-[a-f0-9]{24}$/);
      ids.add(data.id);
      if(i===0)assert.equal((await stage(vita,body(confirmation,{body:"Synthetic round 0"}))).status,409);
    }
    assert.equal(ids.size,12);
    assert.equal((await stage(vita,body(confirmation,{body:"Synthetic over cap"}))).status,409);
    assert.equal((await (await stage(roots)).json()).items.length,10);
    assert.equal((await call(admin+"close",operatorInit)).status,200);
    assert.equal(db.prepare("SELECT count(*) AS n FROM comments").get().n,0);
    assert.equal((await stage(roots)).status,404);
  }finally{db.close();}
});
