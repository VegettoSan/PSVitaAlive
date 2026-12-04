import { test } from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
const code = await readFile(new URL("../src/worker.js", import.meta.url), "utf8");
const { default: worker } = await import("data:text/javascript;base64," + Buffer.from(code).toString("base64"));
const root = "https://api-psvitaalive.vegettosandev.com";
const zero = {id:"vitashell",downloads_completed:0,web_download_clicks:0,
  download_requests:0,update_downloads:0,game_data_downloads:0,installations_completed:0,
  comments_count:0,stars_1:0,stars_2:0,stars_3:0,stars_4:0,stars_5:0,updated_at:123};
const voted = {...zero,id:"sample",downloads_completed:8,update_downloads:2,web_download_clicks:9,
  stars_1:1,stars_5:2,comments_count:3};
function environment(rows = [zero,voted]) {
  const calls = [];
  return {calls, DB:{prepare(sql) {
    calls.push({sql});
    return {first:async()=>({ok:1}),bind(...ids) {
      calls.at(-1).ids=ids;
      return {all:async()=>({success:true,results:rows.filter(row=>ids.includes(row.id))})};
    }};
  }}};
}
const call = (path,env=environment(),init) => worker.fetch(new Request(root+path,init),env);
test("health stays available and no-cache",async()=>{
  const response = await call("/v1/health");
  assert.equal(response.status,200);
  assert.equal((await response.json()).version,"0.0.7");
  assert.equal(response.headers.get("cache-control"),"no-store");
});
test("zero counts are real, zero votes have null average",async()=>{
  const response=await call("/v1/apps/vitashell/stats");
  const value=await response.json();
  assert.equal(value.downloads_completed,0);
  assert.equal(value.average_rating,null);
  assert.equal(value.ratings_count,0);
  assert.equal(response.headers.get("cache-control"),"public, max-age=60");
});
test("weighted average and separate counters",async()=>{
  const value=await (await call("/v1/apps/sample/stats")).json();
  assert.equal(value.average_rating,3.67);
  assert.equal(value.ratings_count,3);
  assert.deepEqual(value.rating_histogram,[1,0,0,0,2]);
  assert.equal(value.downloads_completed,8);
  assert.equal(value.web_download_clicks,9);
  assert.equal(value.update_downloads,2);
});
test("batch uses one parameterized query, preserves order, deduplicates and reports missing",async()=>{
  const env=environment();
  const value=await (await call("/v1/apps/stats?id=sample&id=unknown&id=vitashell&id=sample",env)).json();
  assert.deepEqual(value.apps.map(x=>x.id),["sample","vitashell"]);
  assert.deepEqual(value.missing_ids,["unknown"]);
  assert.equal(env.calls.length,1);
  assert.deepEqual(env.calls[0].ids,["sample","unknown","vitashell"]);
  assert.match(env.calls[0].sql,/a.active=1 AND a.id IN \(\?,\?,\?\)/);
});
test("malformed inputs never hit D1; unknown is not zero",async()=>{
  const env=environment();
  for (const path of ["/v1/apps/stats","/v1/apps/stats?id=", "/v1/apps/%00/stats",
      "/v1/apps/%ZZ/stats","/v1/apps/stats?id=x&foo=y","/v1/apps/stats?"+Array.from({length:26},(_,i)=>"id="+i).join("&")]) {
    assert.equal((await call(path,env)).status,400,path);
  }
  assert.equal(env.calls.length,0);
  assert.equal((await call("/v1/apps/unknown/stats")).status,404);
});
test("SQL injection strings bound as values, methods and writes denied",async()=>{
  const env=environment();
  const id="' OR 1=1 --";
  await call("/v1/apps/stats?id="+encodeURIComponent(id),env);
  assert.equal(env.calls[0].ids[0],id);
  assert.ok(!env.calls[0].sql.includes(id));
  assert.equal((await call("/v1/apps/vitashell/stats",env,{method:"POST"})).status,405);
  assert.equal((await call("/v1/apps/vitashell/downloads",env,{method:"POST"})).status,404);
  assert.equal(env.calls.length,1);
});
test("CORS exact trusted origin and database failure not fake zero",async()=>{
  const ok=await call("/v1/apps/vitashell/stats",environment(),{headers:{Origin:"https://vegettosan.github.io"}});
  assert.equal(ok.headers.get("access-control-allow-origin"),"https://vegettosan.github.io");
  const bad=await call("/v1/apps/vitashell/stats",environment(),{headers:{Origin:"https://evil.example"}});
  assert.equal(bad.headers.get("access-control-allow-origin"),null);
  const fail=await call("/v1/apps/vitashell/stats",{DB:{prepare(){throw Error("private detail")}}});
  assert.equal(fail.status,503);
  assert.equal(fail.headers.get("cache-control"),"no-store");
  assert.deepEqual(await fail.json(),{error:"Statistics unavailable"});
});

test("known tracking parameters do not reject valid app IDs", async()=>{
  const env=environment();
  const single=await call("/v1/apps/vitashell/stats?utm_source=chatgpt.com",env);
  assert.equal(single.status,200);
  assert.equal((await single.json()).id,"vitashell");
  const batch=await call("/v1/apps/stats?id=vitashell&id=sample&utm_source=chatgpt.com&utm_medium=referral",env);
  assert.equal(batch.status,200);
  assert.deepEqual((await batch.json()).apps.map(x=>x.id),["vitashell","sample"]);
  assert.deepEqual(env.calls.map(x=>x.ids),[["vitashell"],["vitashell","sample"]]);
  assert.equal((await call("/v1/apps/stats?utm_source=chatgpt.com",env)).status,400);
  assert.equal((await call("/v1/apps/vitashell/stats?id=sample&utm_source=chatgpt.com",env)).status,400);
  assert.equal((await call("/v1/apps/stats?id=vitashell&unknown=1&utm_source=chatgpt.com",env)).status,400);
  assert.equal((await call("/v1/apps/stats?id=%00&utm_source=chatgpt.com",env)).status,400);
  assert.equal(env.calls.length,2);
});

test("pilot is disabled without secret and rejects unauthorized or arbitrary requests before D1",async()=>{
  const env=environment();
  const path="/v1/internal/download-pilot";
  assert.equal((await call(path,env,{method:"POST"})).status,404);
  env.COMMUNITY_PILOT_TOKEN="a".repeat(64);
  assert.equal((await call(path,env,{method:"POST"})).status,401);
  assert.equal((await call(path,env,{method:"POST",headers:{Authorization:"Bearer "+"b".repeat(64)}})).status,401);
  const init={method:"POST",headers:{Authorization:"Bearer "+env.COMMUNITY_PILOT_TOKEN}};
  assert.equal((await call(path+"?id=vitashell",env,init)).status,400);
  assert.equal((await call(path,env,{...init,body:"{}"})).status,400);
  assert.equal(env.calls.length,0);
});
test("pilot executes real SQLite migration statements atomically and removes synthetic fixture",async()=>{
  const { DatabaseSync } = await import("node:sqlite");
  const db=new DatabaseSync(":memory:");
  try {
    db.exec("PRAGMA foreign_keys=ON");
    for (const name of ["0001_initial.sql","0002_comment_replies.sql","0003_download_event_aggregation.sql"])
      db.exec(await readFile(new URL("../migrations/"+name,import.meta.url),"utf8"));
    db.exec("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('vitashell','VITASHELL','real'); INSERT INTO app_stats(app_id) VALUES ('vitashell');");
    const env={COMMUNITY_PILOT_TOKEN:"c".repeat(64), DB:{
      prepare(sql){return {bind(...args){return {sql,args}}}},
      async batch(statements){
        db.exec("BEGIN");
        try {
          const results=statements.map(({sql,args})=>{
            const stmt=db.prepare(sql);
            if (/^SELECT /i.test(sql)) return {success:true,results:stmt.all(...args)};
            stmt.run(...args); return {success:true,results:[]};
          });
          db.exec("COMMIT"); return results;
        } catch(e){db.exec("ROLLBACK");throw e;}
      }
    }};
    const init={method:"POST",headers:{Authorization:"Bearer "+env.COMMUNITY_PILOT_TOKEN}};
    const path="/v1/internal/download-pilot";
    for(let i=0;i<2;i++){
      const emptyStream = new ReadableStream({start(controller){controller.close();}});
      const requestInit = i === 0 ? init : {...init, body:emptyStream, duplex:"half", headers:{...init.headers,"Content-Length":"0"}};
      const response=await call(path,env,requestInit);
      const value=await response.json();
      assert.equal(response.status,200,JSON.stringify(value));
      assert.equal(value.status,"passed");
      assert.equal(value.unique_events,7);
      assert.equal(value.counters.downloads_completed,2);
      assert.equal(value.remaining_fixture_rows,0);
      assert.equal(db.prepare("SELECT COUNT(*) AS n FROM apps").get().n,1);
      assert.equal(db.prepare("SELECT COUNT(*) AS n FROM download_events").get().n,0);
      assert.equal(db.prepare("SELECT downloads_completed FROM app_stats WHERE app_id='vitashell'").get().downloads_completed,0);
    }
    db.exec("DROP TRIGGER download_events_aggregate_insert");
    const failure=await call(path,env,init);
    assert.equal(failure.status,503);
    assert.equal((await failure.json()).remaining_fixture_rows,0);
    assert.equal(db.prepare("SELECT COUNT(*) AS n FROM apps").get().n,1);
    assert.equal(db.prepare("SELECT COUNT(*) AS n FROM download_events").get().n,0);
  } finally {db.close();}
});

test("pilot accepts empty HTTP bodies but rejects nonempty streams before D1",async()=>{
  const env=environment();
  env.COMMUNITY_PILOT_TOKEN="d".repeat(64);
  let batches=0;
  env.DB.batch=async()=>{batches++;throw Error("test sentinel");};
  const path="/v1/internal/download-pilot";
  const init={method:"POST",headers:{Authorization:"Bearer "+env.COMMUNITY_PILOT_TOKEN}};
  // Empty string and empty stream are non-null bodies in Node Fetch.
  for(const body of ["",new ReadableStream({start(c){c.close();}})]){
    const res=await call(path,env,{...init,body,duplex:"half"});
    assert.equal(res.status,503); // sentinel proves request reached transaction
  }
  const stream=new ReadableStream({start(c){c.enqueue(new Uint8Array([1]));c.close();}});
  assert.equal((await call(path,env,{...init,body:stream,duplex:"half"})).status,400);
  assert.equal((await call(path,env,{...init,body:" ",headers:{...init.headers,"Content-Length":"1"}})).status,400);
  assert.equal((await call(path,env,{...init,body:"{}"})).status,400);
  assert.equal((await call(path,env,{...init,headers:{...init.headers,"Content-Length":"5"}})).status,400);
  assert.equal(batches,2);
});

test("event ingestion fails closed before touching D1",async()=>{
  const env=environment();
  const path="/v1/psvitaalive/download-events";
  assert.equal((await call(path,env,{method:"POST"})).status,503);
  env.COMMUNITY_DOWNLOAD_EVENTS_ENABLED="false";
  assert.equal((await call(path,env,{method:"POST"})).status,503);
  env.COMMUNITY_DOWNLOAD_EVENTS_ENABLED="true";
  assert.equal((await worker.fetch(new Request("https://example.workers.dev"+path,{method:"POST"}),env)).status,404);
  assert.equal((await call(path,env,{method:"GET"})).status,405);
  assert.equal((await call(path,env,{method:"POST",body:"{}"})).status,415);
  assert.equal((await call(path,env,{method:"POST",headers:{"Content-Type":"application/json"},body:"x".repeat(1025)})).status,413);
  assert.equal((await call(path,env,{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"})).status,400);
  assert.equal(env.calls.length,0);
});
test("gated event route enforces atomic SQL, duplicates, collisions, budget and source",async()=>{
  const {DatabaseSync}=await import("node:sqlite");
  const db=new DatabaseSync(":memory:");
  try {
    db.exec("PRAGMA foreign_keys=ON");
    for(const name of ["0001_initial.sql","0002_comment_replies.sql","0003_download_event_aggregation.sql","0004_download_event_daily_budget.sql"])
      db.exec(await readFile(new URL("../migrations/"+name,import.meta.url),"utf8"));
    db.exec("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('vitashell','VITASHELL','test'); INSERT INTO app_stats(app_id) VALUES ('vitashell');");
    const env={COMMUNITY_DOWNLOAD_EVENTS_ENABLED:"true",DB:{
      prepare(sql){return {bind(...args){return {sql,args}}}},
      async batch(statements){
        db.exec("BEGIN");
        try {
          const out=statements.map(({sql,args})=>({success:true,results:db.prepare(sql).all(...args)}));
          db.exec("COMMIT");return out;
        }catch(e){db.exec("ROLLBACK");throw e;}
      }
    }};
    const path="/v1/psvitaalive/download-events";
    const event={event_id:"12345678-1234-4234-8234-123456789abc",app_id:"vitashell",event_type:"app_completed",source:"vita"};
    const submit=(body,headers={})=>call(path,env,{method:"POST",headers:{"Content-Type":"application/json",...headers},body:JSON.stringify(body)});
    const first=await submit(event);assert.equal(first.status,201);assert.equal((await first.json()).status,"accepted");
    const dup=await submit(event);assert.equal(dup.status,200);assert.equal((await dup.json()).status,"duplicate");
    assert.equal((await submit({...event,event_type:"update_completed"})).status,409);
    assert.equal((await submit({...event,event_id:crypto.randomUUID(),app_id:"unknown"})).status,404);
    assert.equal((await submit({...event,event_id:crypto.randomUUID(),event_type:"web_click",source:"web"})).status,403);
    assert.equal((await submit(event,{Origin:"https://vegettosan.github.io"})).status,403);
    const web=await submit({...event,event_id:crypto.randomUUID(),event_type:"web_click",source:"web"},{Origin:"https://vegettosan.github.io"});
    assert.equal(web.status,201);
    assert.equal(db.prepare("SELECT downloads_completed FROM app_stats").get().downloads_completed,1);
    assert.equal(db.prepare("SELECT web_download_clicks FROM app_stats").get().web_download_clicks,1);
    assert.equal(db.prepare("SELECT accepted_events FROM download_event_daily_budget").get().accepted_events,2);
    db.exec("UPDATE download_event_daily_budget SET accepted_events=2000");
    const cap=await submit({...event,event_id:crypto.randomUUID()});assert.equal(cap.status,429);assert.ok(cap.headers.get("Retry-After"));
    assert.equal((await submit(event)).status,200);
    db.exec("DROP TRIGGER download_events_daily_budget_insert");
    assert.equal((await submit({...event,event_id:crypto.randomUUID()})).status,503);
    assert.equal(db.prepare("SELECT COUNT(*) AS total FROM download_events").get().total,2);
    assert.equal(db.prepare("SELECT downloads_completed FROM app_stats").get().downloads_completed,1);
  }finally{db.close();}
});

test("review pilot is private, fixed and fail-closed before any D1 calls",async()=>{
  const env=environment(), path="/v1/internal/review-pilot";
  const auth={method:"POST",headers:{Authorization:"Bearer "+"e".repeat(64)}};
  assert.equal((await call(path,env,auth)).status,404);
  env.COMMUNITY_REVIEW_PILOT_TOKEN="e".repeat(64);
  assert.equal((await call(path,env,{method:"POST"})).status,401);
  assert.equal((await call(path,env,{method:"POST",headers:{Authorization:"Bearer "+"f".repeat(64)}})).status,401);
  assert.equal((await worker.fetch(new Request("https://wrong.example"+path,auth),env)).status,404);
  assert.equal((await call(path,env)).status,405);
  assert.equal((await call(path+"?app=vitashell",env,auth)).status,400);
  assert.equal((await call(path,env,{...auth,body:"{}"})).status,400);
  assert.equal((await call(path,env,{...auth,headers:{...auth.headers,Origin:"https://vegettosan.github.io"}})).status,400);
  assert.equal(env.calls.length,0);
});
test("review pilot uses existing schema, edits vote, excludes hidden comment and cleans fixture atomically",async()=>{
  const {DatabaseSync}=await import("node:sqlite");
  const db=new DatabaseSync(":memory:");
  try{
    db.exec("PRAGMA foreign_keys=ON");
    for(const name of ["0001_initial.sql","0002_comment_replies.sql","0003_download_event_aggregation.sql","0004_download_event_daily_budget.sql"])
      db.exec(await readFile(new URL("../migrations/"+name,import.meta.url),"utf8"));
    db.exec("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('vitashell','VITASHELL','real'); INSERT INTO app_stats(app_id,comments_count,stars_5) VALUES ('vitashell',1,1); INSERT INTO users(id,provider,provider_subject,display_name) VALUES ('real','github','real','Existing'); INSERT INTO comments(id,app_id,user_id,body) VALUES ('real-comment','vitashell','real','Existing'); INSERT INTO ratings(app_id,user_id,score) VALUES ('vitashell','real',5);");
    let fail=false;
    const env={COMMUNITY_REVIEW_PILOT_TOKEN:"e".repeat(64),DB:{
      prepare(sql){return {bind(...args){return {sql,args}}}},
      async batch(statements){
        db.exec("BEGIN");
        try{
          const out=statements.map(({sql,args},i)=>{
            if(fail&&i===10)throw Error("injected failure");
            return {success:true,results:db.prepare(sql).all(...args)};
          });
          db.exec("COMMIT");return out;
        }catch(e){db.exec("ROLLBACK");throw e;}
      }
    }};
    const path="/v1/internal/review-pilot", init={method:"POST",headers:{Authorization:"Bearer "+env.COMMUNITY_REVIEW_PILOT_TOKEN}};
    for(let i=0;i<2;i++){
      const response=await call(path,env,init), value=await response.json();
      assert.equal(response.status,200,JSON.stringify(value));
      assert.deepEqual(value,{status:"passed",synthetic_test:true,visible_roots:1,visible_replies:1,comments_count:2,ratings_count:2,average_rating:4.5,rating_histogram:[0,0,0,1,1],remaining_fixture_rows:0});
    }
    fail=true;
    assert.equal((await call(path,env,init)).status,503);
    for(const table of ["apps","app_stats","users","comments","ratings"])
      assert.equal(db.prepare("SELECT COUNT(*) AS n FROM "+table).get().n,1,table);
    assert.equal(db.prepare("SELECT comments_count FROM app_stats WHERE app_id='vitashell'").get().comments_count,1);
    assert.equal(db.prepare("SELECT score FROM ratings WHERE app_id='vitashell'").get().score,5);
    assert.equal(db.prepare("SELECT COUNT(*) AS n FROM download_events").get().n,0);
    assert.deepEqual(db.prepare("PRAGMA foreign_key_check").all(),[]);
  }finally{db.close();}
});
