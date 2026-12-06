// PSVitaAlive Community API 0.0.8 — read API, private pilot and gated event ingestion.
// Single file for dashboard deployment. No embedded credentials; ingestion disabled unless explicitly enabled.
const VERSION = "0.0.8";
const MAX_IDS = 25;
// Links opened from external apps may carry analytics parameters.
// Ignore only these known nonfunctional keys, never use them in SQL.
const TRACKING_KEYS = new Set(["utm_source", "utm_medium", "utm_campaign",
  "utm_content", "utm_term", "utm_id"]);
const WEB_ORIGIN = "https://vegettosan.github.io";
const STATS_SQL = "SELECT a.id, s.downloads_completed, s.web_download_clicks, " +
  "s.download_requests, s.update_downloads, s.game_data_downloads, " +
  "s.installations_completed, s.comments_count, s.stars_1, s.stars_2, " +
  "s.stars_3, s.stars_4, s.stars_5, s.updated_at " +
  "FROM apps a JOIN app_stats s ON s.app_id=a.id WHERE a.active=1 AND a.id IN ";

function json(request, body, status = 200, cache = false, extra = {}) {
  const headers = new Headers({
    "Cache-Control": cache ? "public, max-age=60" : "no-store",
    "X-Content-Type-Options": "nosniff",
    "Vary": "Origin",
    ...extra
  });
  if (request.headers.get("Origin") === WEB_ORIGIN) {
    headers.set("Access-Control-Allow-Origin", WEB_ORIGIN);
  }
  return Response.json(body, {status, headers});
}

function validId(id) {
  return typeof id === "string" && id.length >= 1 && id.length <= 128 &&
    id.trim() === id && !/[\u0000-\u001f\u007f]/u.test(id);
}

function serialize(row) {
  const histogram = [row.stars_1, row.stars_2, row.stars_3, row.stars_4, row.stars_5];
  const count = histogram.reduce((a, b) => a + b, 0);
  return {
    id: row.id,
    downloads_completed: row.downloads_completed,
    web_download_clicks: row.web_download_clicks,
    download_requests: row.download_requests,
    update_downloads: row.update_downloads,
    game_data_downloads: row.game_data_downloads,
    installations_completed: row.installations_completed,
    comments_count: row.comments_count,
    ratings_count: count,
    average_rating: count ? Math.round(histogram.reduce((n, v, i) => n + v * (i + 1), 0) / count * 100) / 100 : null,
    rating_histogram: histogram,
    updated_at: row.updated_at
  };
}

// Incoming HTTP POSTs may expose a non-null stream containing zero bytes.
// Never buffer an arbitrary request body; reject on the first nonempty chunk.
async function emptyPilotBody(request) {
  const length = request.headers.get("Content-Length");
  if (length !== null && !/^0+$/.test(length)) return false;
  if (request.body === null) return true;
  let reader;
  try {
    reader = request.body.getReader();
    // Bound empty chunks as well; network streams normally finish immediately.
    for (let i = 0; i < 16; i++) {
      const {done, value} = await reader.read();
      if (done) return true;
      if (!(value instanceof Uint8Array) || value.byteLength !== 0) break;
    }
    await reader.cancel();
    return false;
  } catch {
    return false;
  } finally {
    if (reader) reader.releaseLock();
  }
}

// Fixed development-only self-test; never accepts a real app or arbitrary SQL.
async function pilot(request, env, url) {
  if (typeof env.COMMUNITY_PILOT_TOKEN !== "string" ||
      !/^[0-9a-f]{64}$/.test(env.COMMUNITY_PILOT_TOKEN))
    return json(request, {error: "Not found"}, 404);
  if (request.method !== "POST")
    return json(request, {error: "Method not allowed"}, 405, false, {Allow: "POST"});
  const auth = request.headers.get("Authorization") || "";
  const match = /^Bearer ([0-9a-f]{64})$/.exec(auth);
  if (!match) return json(request, {error: "Unauthorized"}, 401);
  let diff = 0;
  for (let i = 0; i < 64; i++) diff |= match[1].charCodeAt(i) ^ env.COMMUNITY_PILOT_TOKEN.charCodeAt(i);
  if (diff !== 0) return json(request, {error: "Unauthorized"}, 401);
  if (url.search || !(await emptyPilotBody(request)))
    return json(request, {error: "Pilot accepts no parameters or body"}, 400);
  const id = "__community_pilot__" + crypto.randomUUID();
  const tid = "PILOT-" + crypto.randomUUID();
  const event = (key, kind, source = "vita") => env.DB.prepare(
    "INSERT INTO download_events(event_id,app_id,event_type,source) VALUES (?,?,?,?) ON CONFLICT(event_id) DO NOTHING"
  ).bind(id + "-" + key, id, kind, source);
  try {
    // One D1 batch = one transaction. Fixture is created and removed inside it.
    // Plain INSERT prevents any existing row from being overwritten.
    const p = (sql, ...args) => env.DB.prepare(sql).bind(...args);
    const results = await env.DB.batch([
      p("INSERT INTO apps(id,title_id,catalog_revision) VALUES (?,?,?)", id, tid, "pilot"),
      p("INSERT INTO app_stats(app_id) VALUES (?)", id),
      event("app", "app_completed"),
      event("app", "app_completed"),
      event("update", "update_completed"),
      event("data", "game_data_completed"),
      event("install", "installation_completed"),
      event("request", "download_requested"),
      event("web", "web_click", "web"),
      event("bgdl", "bgdl_handoff"),
      event("app", "game_data_completed"),
      p("SELECT downloads_completed,update_downloads,game_data_downloads,installations_completed,download_requests,web_download_clicks,comments_count,stars_1,stars_2,stars_3,stars_4,stars_5 FROM app_stats WHERE app_id=?", id),
      p("SELECT COUNT(*) AS total FROM download_events WHERE app_id=?", id),
      p("DELETE FROM download_events WHERE app_id=?", id),
      p("DELETE FROM app_stats WHERE app_id=?", id),
      p("DELETE FROM apps WHERE id=?", id),
      p("SELECT (SELECT COUNT(*) FROM apps WHERE id=?) + (SELECT COUNT(*) FROM app_stats WHERE app_id=?) + (SELECT COUNT(*) FROM download_events WHERE app_id=?) AS total", id, id, id)
    ]);
    if (results.length !== 17 || results.some(r => r.success !== true)) throw new Error();
    const stats = results[11].results[0];
    const events = results[12].results[0].total;
    const remaining = results[16].results[0].total;
    const passed = stats && stats.downloads_completed === 2 && stats.update_downloads === 1 &&
      stats.game_data_downloads === 1 && stats.installations_completed === 1 &&
      stats.download_requests === 1 && stats.web_download_clicks === 1 &&
      stats.comments_count === 0 && [1,2,3,4,5].every(i => stats["stars_"+i] === 0) &&
      events === 7 && remaining === 0;
    return json(request, {status: passed ? "passed" : "failed", synthetic_test: true,
      counters: stats, unique_events: events, remaining_fixture_rows: remaining}, passed ? 200 : 503);
  } catch {
    return json(request, {status:"failed", error:"Pilot transaction unavailable"}, 503);
  }
}

// Public ingestion is fail-closed until the maintainer explicitly approves launch.
// D1 and the edge rule protect against duplicates and volume, not forged unique events.
const EVENT_PATH = "/v1/psvitaalive/download-events";
const API_HOST = "api-psvitaalive.vegettosandev.com";
const EVENT_TYPES = new Set(["app_completed","update_completed","game_data_completed",
  "installation_completed","download_requested","web_click","bgdl_handoff"]);
const MAX_EVENT_BYTES = 1024;
const BUDGET_LIMIT = 2000; // Keep in sync with migration 0004.
const READY_SQL = "(SELECT count(*) FROM sqlite_master WHERE type='trigger' AND name IN ('download_events_aggregate_insert','download_events_daily_budget_insert'))=2";
const ACTIVE_SQL = "EXISTS (SELECT 1 FROM apps a JOIN app_stats s ON s.app_id=a.id WHERE a.id=? AND a.active=1)";
const BUDGET_SQL = "COALESCE((SELECT accepted_events FROM download_event_daily_budget WHERE day_utc=date('now')),0)";

async function eventPayload(request) {
  const type = (request.headers.get("Content-Type") || "").split(";")[0].trim().toLowerCase();
  if (type !== "application/json") return {status:415};
  const length = request.headers.get("Content-Length");
  if (length !== null && (!/^\d+$/.test(length) || Number(length)>MAX_EVENT_BYTES)) return {status:413};
  if (!request.body) return {status:400};
  let reader;
  try {
    reader=request.body.getReader();
    const bytes=new Uint8Array(MAX_EVENT_BYTES);
    let offset=0;
    for(let i=0;i<128;i++){
      const {done,value}=await reader.read();
      if(done){
        const obj=JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(bytes.subarray(0,offset)));
        if (!obj || typeof obj!=="object" || Array.isArray(obj) ||
            Object.keys(obj).length!==4 ||
            !["event_id","app_id","event_type","source"].every(k=>Object.hasOwn(obj,k)) ||
            typeof obj.event_id!=="string" ||
            !/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/.test(obj.event_id) ||
            !validId(obj.app_id) || obj.app_id.startsWith("__community_pilot__") ||
            !EVENT_TYPES.has(obj.event_type) ||
            obj.source!==(obj.event_type==="web_click"?"web":"vita"))
          return {status:400};
        return {obj};
      }
      if (!(value instanceof Uint8Array) || offset+value.byteLength>MAX_EVENT_BYTES) {
        await reader.cancel(); return {status:413};
      }
      bytes.set(value,offset);offset+=value.byteLength;
    }
    await reader.cancel(); return {status:400};
  } catch {return {status:400};}
  finally {if(reader)reader.releaseLock();}
}

async function ingest(request, env, url) {
  if (url.protocol!=="https:" || url.hostname!==API_HOST || url.port)
    return json(request,{error:"Not found"},404);
  if (env.COMMUNITY_DOWNLOAD_EVENTS_ENABLED!=="true")
    return json(request,{error:"Download event collection disabled"},503,false,{"Retry-After":"3600"});
  if (url.search) return json(request,{error:"Unexpected query"},400);
  const origin=request.headers.get("Origin");
  if (origin && origin!==WEB_ORIGIN) return json(request,{error:"Origin not allowed"},403);
  if(request.method==="OPTIONS" && origin===WEB_ORIGIN) {
    if(request.headers.get("Access-Control-Request-Method")!=="POST")
      return json(request,{error:"Method not allowed"},405,false,{Allow:"POST, OPTIONS"});
    return new Response(null,{status:204,headers:{
      "Access-Control-Allow-Origin":WEB_ORIGIN,"Access-Control-Allow-Methods":"POST",
      "Access-Control-Allow-Headers":"Content-Type","Access-Control-Max-Age":"600",
      "Cache-Control":"no-store","Vary":"Origin, Access-Control-Request-Method, Access-Control-Request-Headers"}});
  }
  if(request.method!=="POST") return json(request,{error:"Method not allowed"},405,false,{Allow:"POST, OPTIONS"});
  const input=await eventPayload(request);
  if(!input.obj) return json(request,{error:"Invalid event payload"},input.status);
  const {event_id,app_id,event_type,source}=input.obj;
  if ((source==="web" && origin!==WEB_ORIGIN) || (source==="vita" && origin))
    return json(request,{error:"Source not allowed"},403);
  try {
    const p=(sql,...args)=>env.DB.prepare(sql).bind(...args);
    // Check schema and availability inside the same transaction as the insert.
    // The triggers enforce atomic aggregation and the global budget independently.
    const result=await env.DB.batch([
      p("INSERT INTO download_events(event_id,app_id,event_type,source) SELECT ?,?,?,? WHERE "+
        READY_SQL+" AND "+ACTIVE_SQL+" AND "+BUDGET_SQL+" < ? "+
        "ON CONFLICT(event_id) DO NOTHING RETURNING event_id",
        event_id,app_id,event_type,source,app_id,BUDGET_LIMIT),
      p("SELECT app_id,event_type,source FROM download_events WHERE event_id=?",event_id),
      p("SELECT "+READY_SQL+" AS ready, "+ACTIVE_SQL+" AS active, "+BUDGET_SQL+" AS used",app_id)
    ]);
    if(result.length!==3 || result.some(x=>x.success!==true)) throw Error();
    const state=result[2].results[0], saved=result[1].results[0];
    if(!state || state.ready!==1) throw Error();
    if(saved){
      if(saved.app_id!==app_id || saved.event_type!==event_type || saved.source!==source)
        return json(request,{error:"Event ID conflict"},409);
      const created=result[0].results.length===1;
      return json(request,{event_id,status:created?"accepted":"duplicate"},created?201:200);
    }
    if(state.active!==1) return json(request,{error:"App not available"},404);
    if(state.used>=BUDGET_LIMIT){
      const seconds=86400-Math.floor(Date.now()/1000)%86400;
      return json(request,{error:"Daily event budget exhausted"},429,false,{"Retry-After":String(seconds)});
    }
    throw Error();
  } catch {
    return json(request,{error:"Event collection unavailable"},503,false,{"Retry-After":"60"});
  }
}


// Operator-only synthetic review roundtrip. No real app, account, session,
// user text or vote is accepted. The inactive fixture never enters public stats.
// The separate secret is absent by default and is NOT intended for Vita.
async function reviewPilot(request, env, url) {
  const secret = env.COMMUNITY_REVIEW_PILOT_TOKEN;
  if (url.protocol !== "https:" || url.hostname !== API_HOST || url.port ||
      typeof secret !== "string" || !/^[0-9a-f]{64}$/.test(secret))
    return json(request,{error:"Not found"},404);
  if (request.method !== "POST")
    return json(request,{error:"Method not allowed"},405,false,{Allow:"POST"});
  const match = /^Bearer ([0-9a-f]{64})$/.exec(request.headers.get("Authorization") || "");
  if (!match) return json(request,{error:"Unauthorized"},401);
  let diff = 0;
  for(let i=0;i<64;i++) diff |= match[1].charCodeAt(i) ^ secret.charCodeAt(i);
  if(diff !== 0) return json(request,{error:"Unauthorized"},401);
  if(url.search || request.headers.has("Origin") || !(await emptyPilotBody(request)))
    return json(request,{error:"Pilot accepts no parameters, origin or body"},400);
  const id="__community_pilot__"+crypto.randomUUID();
  const user1=id+"-a", user2=id+"-b", root=id+"-root", reply=id+"-reply", hidden=id+"-hidden";
  try {
    const statements=[];
    const add=(sql,...args)=>{statements.push(env.DB.prepare(sql).bind(...args));return statements.length-1;};
    add("INSERT INTO apps(id,title_id,active,catalog_revision) VALUES (?,?,0,?)",id,"REVIEW-"+crypto.randomUUID(),"review-pilot");
    add("INSERT INTO app_stats(app_id) VALUES (?)",id);
    for(const user of [user1,user2])
      add("INSERT INTO users(id,provider,provider_subject,display_name) VALUES (?,?,?,?)",user,"review-pilot",user,"Synthetic test");
    add("INSERT INTO comments(id,app_id,user_id,body) VALUES (?,?,?,?)",root,id,user1,"Synthetic root");
    add("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES (?,?,?,?,?)",reply,id,user2,"Synthetic reply",root);
    add("INSERT INTO comments(id,app_id,user_id,body,status) VALUES (?,?,?,?,'hidden')",hidden,id,user2,"Synthetic hidden");
    add("INSERT INTO ratings(app_id,user_id,score) VALUES (?,?,?)",id,user1,2);
    add("INSERT INTO ratings(app_id,user_id,score) VALUES (?,?,?)",id,user2,5);
    const initial=add("SELECT COUNT(*) AS votes, SUM(score) AS score_sum FROM ratings WHERE app_id=?",id);
    // One editable rating per account/app, using the existing primary key.
    add("INSERT INTO ratings(app_id,user_id,score) VALUES (?,?,?) ON CONFLICT(app_id,user_id) DO UPDATE SET score=excluded.score,updated_at=unixepoch()",id,user1,4);
    // Derive the synthetic aggregate only from visible comments and stored ratings.
    const counts=["comments_count=(SELECT COUNT(*) FROM comments WHERE app_id=? AND status='visible')",
      ...[1,2,3,4,5].map(n=>"stars_"+n+"=(SELECT COUNT(*) FROM ratings WHERE app_id=? AND score="+n+")")];
    add("UPDATE app_stats SET "+counts.join(",")+",updated_at=unixepoch() WHERE app_id=?",...Array(7).fill(id));
    const comments=add("SELECT id,body,parent_comment_id FROM comments WHERE app_id=? AND status='visible' AND parent_comment_id IS NULL ORDER BY created_at DESC,id DESC LIMIT 10",id);
    const replies=add("SELECT id,body,parent_comment_id FROM comments WHERE app_id=? AND status='visible' AND parent_comment_id=? ORDER BY created_at,id LIMIT 10",id,root);
    const stats=add("SELECT a.id,s.* FROM apps a JOIN app_stats s ON s.app_id=a.id WHERE a.id=?",id);
    add("DELETE FROM comments WHERE app_id=? AND id=?",id,reply);
    add("DELETE FROM comments WHERE app_id=? AND id IN (?,?)",id,root,hidden);
    add("DELETE FROM ratings WHERE app_id=? AND user_id IN (?,?)",id,user1,user2);
    add("DELETE FROM app_stats WHERE app_id=?",id);
    add("DELETE FROM apps WHERE id=?",id);
    add("DELETE FROM users WHERE id IN (?,?)",user1,user2);
    const remaining=add("SELECT (SELECT COUNT(*) FROM apps WHERE id=?)+(SELECT COUNT(*) FROM app_stats WHERE app_id=?)+(SELECT COUNT(*) FROM comments WHERE app_id=?)+(SELECT COUNT(*) FROM ratings WHERE app_id=?)+(SELECT COUNT(*) FROM users WHERE id IN (?,?)) AS total",id,id,id,id,user1,user2);
    const results=await env.DB.batch(statements);
    if(results.length!==statements.length || results.some(r=>r.success!==true)) throw Error();
    const before=results[initial].results[0];
    const roots=results[comments].results, children=results[replies].results;
    const row=results[stats].results[0], left=results[remaining].results[0].total;
    if(!row) throw Error();
    const aggregate=serialize(row);
    const passed=before.votes===2 && before.score_sum===7 &&
      roots.length===1 && roots[0].id===root && roots[0].body==="Synthetic root" &&
      children.length===1 && children[0].id===reply && children[0].parent_comment_id===root && children[0].body==="Synthetic reply" &&
      aggregate.comments_count===2 && aggregate.ratings_count===2 && aggregate.average_rating===4.5 &&
      aggregate.rating_histogram.join(",")==="0,0,0,1,1" && left===0;
    return json(request,{status:passed?"passed":"failed",synthetic_test:true,
      visible_roots:roots.length,visible_replies:children.length,comments_count:aggregate.comments_count,
      ratings_count:aggregate.ratings_count,average_rating:aggregate.average_rating,
      rating_histogram:aggregate.rating_histogram,remaining_fixture_rows:left},passed?200:503);
  }catch{
    return json(request,{status:"failed",error:"Review pilot transaction unavailable"},503);
  }
}

const COMMENT_PAGE_MAX = 10;
const COMMENT_CURSOR_MAX = 2048;
const COMMENT_RESPONSE_MAX = 48 * 1024;

function encodeCommentCursor(mode, target, time, id) {
  const bytes = new TextEncoder().encode(JSON.stringify([1, mode, target, time, id]));
  return btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function decodeCommentCursor(raw, mode, target) {
  if (!/^[A-Za-z0-9_-]+$/.test(raw) || raw.length > COMMENT_CURSOR_MAX) throw new Error();
  const bytes = Uint8Array.from(atob(raw.replace(/-/g, "+").replace(/_/g, "/")), x => x.charCodeAt(0));
  const fields = JSON.parse(new TextDecoder("utf-8", {fatal: true}).decode(bytes));
  if (!Array.isArray(fields) || fields.length !== 5) throw new Error();
  const [version, kind, scope, time, id] = fields;
  if (version !== 1 || kind !== mode || scope !== target || !Number.isSafeInteger(time) ||
      time < 0 || !validId(id) || encodeCommentCursor(mode, target, time, id) !== raw) throw new Error();
  return [time, id];
}

export async function readComments(request, env, url, mode, rawTarget, withRating = false, withTotal = false, withStickers = false) {
  if (request.method !== "GET") {
    return json(request, {error: "Method not allowed"}, 405, false, {Allow: "GET"});
  }
  const replies = mode === "replies";
  let target, limit, cursor;
  try {
    if (url.search.length > 4096) throw new Error();
    target = decodeURIComponent(rawTarget);
    if (!validId(target)) throw new Error();
    const params = url.searchParams;
    for (const key of TRACKING_KEYS) params.delete(key);
    if ([...params.keys()].some(key => key !== "limit" && key !== "cursor") ||
        params.getAll("limit").length > 1 || params.getAll("cursor").length > 1) throw new Error();
    const size = params.get("limit") ?? String(COMMENT_PAGE_MAX);
    if (!/^(?:[1-9]|10)$/.test(size)) throw new Error();
    limit = Number(size);
    cursor = params.has("cursor") ? decodeCommentCursor(params.get("cursor"), mode, target) : null;
  } catch {
    return json(request, {error: "Invalid comment page parameters", max_limit: COMMENT_PAGE_MAX}, 400);
  }

  // Read scope, bounded page and counts in one SQL snapshot. The outer LEFT JOIN
  // distinguishes an existing scope with an empty page from a missing scope.
  const scope = replies
    ? `SELECT r.id AS root_id, r.app_id FROM comments r JOIN apps a ON a.id=r.app_id
       JOIN users u ON u.id=r.user_id AND u.status='active'
       WHERE r.id=? AND r.parent_comment_id IS NULL AND r.status='visible' AND a.active=1`
    : `SELECT id AS app_id, NULL AS root_id FROM apps WHERE id=? AND active=1`;
  const dir = replies ? "ASC" : "DESC";
  const boundary = cursor ? `AND (c.created_at,c.id) ${replies ? ">" : "<"} (?,?)` : "";
  const count = replies ? "NULL" : `(SELECT count(*) FROM comments k
      JOIN users v ON v.id=k.user_id AND v.status='active'
      WHERE k.app_id=s.app_id AND k.parent_comment_id=p.id AND k.status='visible')`;
  const voter = withRating ? ", c.user_id" : "";
  // Accounts carries half stars in a companion table. Read by the page's
  // (app_id,user_id), without fetching the same comments again by ID.
  // The legacy/public and beta readers keep their existing projections.
  const exactRating = withRating === "exact";
  const score = exactRating ? `, (SELECT COALESCE(h.ticks,r.score*2)
    FROM ratings r LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
    WHERE r.app_id=s.app_id AND r.user_id=p.user_id) AS author_rating` : withRating ? ", (SELECT r.score FROM ratings r WHERE r.app_id=s.app_id AND r.user_id=p.user_id AND r.score BETWEEN 1 AND 5) AS author_rating" : "";
  // Count visible rows across the entire scope before applying the cursor.
  // A separate aggregate CTE keeps the count a single SQL operation, not a
  // repeated correlated count for every displayed comment.
  const parentFilter = replies ? "c.parent_comment_id=s.root_id" : "c.parent_comment_id IS NULL";
  const total = withTotal ? `, totals AS (
      SELECT COUNT(*) AS total_count
      FROM scope s JOIN comments c ON c.app_id=s.app_id
      JOIN users u ON u.id=c.user_id AND u.status='active'
      WHERE ${parentFilter} AND c.status='visible'
    )` : "";
  const sql = `WITH scope AS (${scope}), page AS (
      SELECT c.id, c.body, c.created_at, u.display_name${voter}${withStickers ? ", c.sticker_id, c.sticker_only" : ""}
      FROM scope s JOIN comments c ON c.app_id=s.app_id
      JOIN users u ON u.id=c.user_id AND u.status='active'
      WHERE ${parentFilter}
        AND c.status='visible' ${boundary}
      ORDER BY c.created_at ${dir}, c.id ${dir} LIMIT ?
    )${total} SELECT s.app_id, p.id, p.body, p.created_at, p.display_name, ${count} AS reply_count${score}${withTotal ? ", totals.total_count" : ""}${withStickers ? ", p.sticker_id, p.sticker_only" : ""}
      FROM scope s LEFT JOIN page p ON 1=1${withTotal ? " CROSS JOIN totals" : ""}
      ORDER BY p.created_at ${dir}, p.id ${dir}`;
  try {
    const result = await env.DB.prepare(sql).bind(target, ...(cursor ?? []), limit + 1).all();
    if (result.success !== true || !Array.isArray(result.results)) throw new Error();
    if (!result.results.length) return json(request, {error: "Not found"}, 404);
    const rows = result.results.filter(row => row.id !== null);
    const items = rows.slice(0, limit).map(row => ({
      id: row.id,
      author: row.display_name,
      body: withStickers && row.sticker_only === 1 && row.sticker_id ? "" : row.body,
      created_at: row.created_at,
      ...(!replies && {reply_count: row.reply_count}),
      ...(withStickers && typeof row.sticker_id === "string" && {sticker_id: row.sticker_id}),
      ...(withRating && Number.isInteger(row.author_rating) && row.author_rating >= 1 &&
        row.author_rating <= (exactRating ? 10 : 5) && {author_rating: exactRating ? row.author_rating / 2 : row.author_rating})
    }));
    const last = items.at(-1);
    const totalCount = withTotal ? result.results[0].total_count : undefined;
    if (withTotal && (!Number.isSafeInteger(totalCount) || totalCount < items.length)) throw new Error();
    const page = {
      ...(replies ? {root_id: target} : {app_id: target}),
      items,
      next_cursor: rows.length > limit ? encodeCommentCursor(mode, target, last.created_at, last.id) : null,
      ...(withTotal && {total_count: totalCount})
    };
    if (new TextEncoder().encode(JSON.stringify(page)).length > COMMENT_RESPONSE_MAX) throw new Error();
    // No shared cache: moderation changes take effect without waiting for a TTL.
    return json(request, page);
  } catch {
    return json(request, {error: "Comments unavailable"}, 503);
  }
}

// Explicit operator opt-in, read-only projection of the isolated Dragon Ball
// test. No writes, sessions, real data or arbitrary paths cross this binding.
const PREVIEW_READ_PATHS = new Set([
  "/v1/apps/dragon-ball-tap-battle/comments",
  "/v1/apps/dragon-ball-tap-battle/stats",
  "/v1/comments/psva-preview-root/replies"
]);
async function publicPreviewRead(request, env, url) {
  if (request.method!=="GET" || !PREVIEW_READ_PATHS.has(url.pathname) ||
      !env.COMMENT_PREVIEW_SERVICE || typeof env.COMMENT_PREVIEW_ORIGIN!=="string" ||
      !/^https:\/\/[a-z0-9-]+(?:\.[a-z0-9-]+)+$/.test(env.COMMENT_PREVIEW_ORIGIN)) return null;
  try {
    const dest=new URL(url.pathname+url.search,env.COMMENT_PREVIEW_ORIGIN);
    const fixture=await env.COMMENT_PREVIEW_SERVICE.fetch(new Request(dest.href));
    if (!fixture.ok || fixture.headers.get("X-PSVA-Preview")!=="synthetic") return null;
    const actual=await env.DB.prepare(STATS_SQL+"(?)").bind("dragon-ball-tap-battle").all();
    if (actual.success!==true || !Array.isArray(actual.results)) return null;
    const baseline=actual.results.length ? serialize(actual.results[0]) : null;
    if (!baseline || baseline.comments_count || baseline.ratings_count) return null;
    if (url.pathname.endsWith("/stats")) {
      const stage=await fixture.json();
      const {comments_count, ratings_count, average_rating, rating_histogram}=stage;
      return json(request,{...baseline,comments_count,ratings_count,average_rating,rating_histogram},
        200,false,{"X-PSVA-Preview":"synthetic"});
    }
    const headers=new Headers(fixture.headers);
    headers.set("Cache-Control","no-store");
    headers.set("Vary","Origin");
    if (request.headers.get("Origin")===WEB_ORIGIN) headers.set("Access-Control-Allow-Origin",WEB_ORIGIN);
    return new Response(fixture.body,{status:fixture.status,headers});
  } catch { return null; } // The public reader survives a disabled/expired test.
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (env.COMMENT_PREVIEW_SERVICE && PREVIEW_READ_PATHS.has(url.pathname)) {
      const response=await publicPreviewRead(request,env,url);
      if (response) return response;
    }
    if (url.pathname === "/v1/internal/review-pilot") return reviewPilot(request, env, url);
    if (url.pathname === EVENT_PATH) return ingest(request, env, url);
    if (url.pathname === "/v1/internal/download-pilot") return pilot(request, env, url);
    const roots = /^\/v1\/apps\/([^/]+)\/comments$/.exec(url.pathname);
    if (roots) return readComments(request, env, url, "roots", roots[1]);
    const replies = /^\/v1\/comments\/([^/]+)\/replies$/.exec(url.pathname);
    if (replies) return readComments(request, env, url, "replies", replies[1]);
    const single = /^\/v1\/apps\/([^/]+)\/stats$/.exec(url.pathname);
    const batch = url.pathname === "/v1/apps/stats";
    const health = url.pathname === "/v1/health";
    if (!single && !batch && !health)
      return json(request, {error: "Not found"}, 404);
    if (request.method !== "GET")
      return json(request, {error: "Method not allowed"}, 405, false, {Allow: "GET"});
    if (health) {
      try {
        const result = await env.DB.prepare("SELECT 1 AS ok").first();
        if (result?.ok !== 1) throw new Error("Database unavailable");
        return json(request, {service: "PSVitaAlive Community API", version: VERSION,
          environment: "development", status: "online", database: "connected"});
      } catch {
        return json(request, {status: "degraded", database: "unavailable"}, 503);
      }
    }
    let ids;
    try {
      if (url.search.length > 8192) throw new Error();
      const params = new URLSearchParams(url.search);
      for (const key of TRACKING_KEYS) params.delete(key);
      if (single) {
        if ([...params.keys()].length) throw new Error();
        ids = [decodeURIComponent(single[1])];
      } else {
        // Repeated ids parameters avoid ambiguity in IDs containing commas.
        if ([...params.keys()].some(key => key !== "id")) throw new Error();
        ids = params.getAll("id");
      }
      if (!ids.length || ids.length > MAX_IDS || !ids.every(validId)) throw new Error();
      ids = [...new Set(ids)];
    } catch {
      return json(request, {error: "Invalid app IDs", max_ids: MAX_IDS}, 400);
    }
    try {
      const query = STATS_SQL + "(" + ids.map(() => "?").join(",") + ")";
      const result = await env.DB.prepare(query).bind(...ids).all();
      if (result.success !== true || !Array.isArray(result.results)) throw new Error();
      const byId = new Map(result.results.map(row => [row.id, serialize(row)]));
      if (single) {
        const stats = byId.get(ids[0]);
        if (!stats) return json(request, {error: "Stats not found"}, 404);
        return json(request, stats, 200, true);
      }
      return json(request, {
        apps: ids.filter(id => byId.has(id)).map(id => byId.get(id)),
        missing_ids: ids.filter(id => !byId.has(id))
      }, 200, true);
    } catch {
      return json(request, {error: "Statistics unavailable"}, 503);
    }
  }
};
