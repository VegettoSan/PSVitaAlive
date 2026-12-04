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
  assert.equal((await response.json()).version,"0.0.3");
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
