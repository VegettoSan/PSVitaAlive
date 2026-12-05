// Isolated staging Worker. Never use this entry point for the public API.
import community from "../src/worker.js";

const APP = "dragon-ball-tap-battle";
const ROOT = "psva-preview-root";
const REPLY = "psva-preview-reply";
const VITA_ROOT = "psva-preview-vita-root";
const VITA_USER = "psva-preview-vita";
const VITA_PATH = "/v1/preview/vita-comment";
const CODE_SECONDS = 5 * 60;
const OPERATOR = "psva-preview-operator";
const REPLIER = "psva-preview-replier";
const OPEN_SECONDS = 30 * 60;
// Untimed mode is provisioned only in the isolated D1 by its owner. The
// short-lived operator API below cannot switch a normal window to this mode.
const REHEARSAL_MARKER = "dbtb-vita-rehearsal";
const REHEARSAL_MAX = 12;
const WINDOW = "singleton=1 AND closed=0 AND marker<>'' AND (expires_at>unixepoch() OR (marker='dbtb-vita-rehearsal' AND expires_at=0))";
const VALID_CODE = "vita_code_hash=? AND (vita_code_until>unixepoch() OR (marker='dbtb-vita-rehearsal' AND vita_code_until=0))";
const ROOTS_PATH = `/v1/apps/${APP}/comments`;
const STATS_PATH = `/v1/apps/${APP}/stats`;
const REPLIES_PATH = `/v1/comments/${ROOT}/replies`;
const ACTIONS = new Set(["open","publish","reply","arm-vita","close"]);
const PREFIX = "/v1/internal/comment-preview/";

function json(data, status) {
  return Response.json(data,{status,headers:{
    "Cache-Control":"no-store",
    "X-Content-Type-Options":"nosniff"
  }});
}
const unavailable = () => json({error:"Not found"},404);
const binding = env => env?.DB ? null : env?.PREVIEW_DB;

function authorized(request, secret) {
  const token = request.headers.get("Authorization") ?? "";
  if (typeof secret !== "string" || !/^[0-9a-f]{64}$/.test(secret) ||
      !/^Bearer [0-9a-f]{64}$/.test(token)) return false;
  let diff = 0;
  for (let i=0;i<64;i++) diff |= token.charCodeAt(i+7) ^ secret.charCodeAt(i);
  return diff === 0;
}
async function emptyBody(request) {
  const length = request.headers.get("Content-Length");
  if (length !== null && !/^0+$/.test(length)) return false;
  if (!request.body) return true;
  const reader = request.body.getReader();
  try {
    for (let i=0;i<8;i++) {
      const chunk=await reader.read();
      if (chunk.done) return true;
      if (!chunk.value || chunk.value.byteLength) return false;
    }
    return false;
  } finally {
    try { await reader.cancel(); } finally { reader.releaseLock(); }
  }
}

async function boundedJson(request, max) {
  if (!/^application\/json(?:\s*;\s*charset=utf-8)?$/i.test(request.headers.get("Content-Type") ?? "")) throw Error();
  const length=request.headers.get("Content-Length");
  if (length !== null && (!/^\d+$/.test(length) || Number(length)>max)) throw Error();
  if (!request.body) throw Error();
  const reader=request.body.getReader();
  const bytes=new Uint8Array(max);
  let used=0;
  try {
    // Bound both bytes and the number of chunks before JSON parsing.
    for (let i=0;i<max+8;i++) {
      const {done,value}=await reader.read();
      if (done) return JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(bytes.subarray(0,used)));
      if (!(value instanceof Uint8Array) || used+value.length>max) throw Error();
      bytes.set(value,used);used+=value.length;
    }
    throw Error();
  } finally {
    try { await reader.cancel(); } finally { reader.releaseLock(); }
  }
}

async function vitaPublish(request,db) {
  if (request.method!=="POST" || new URL(request.url).search || request.headers.has("Origin")) return unavailable();
  const code=/^Bearer ([A-Z2-7]{16})$/.exec(request.headers.get("Authorization") ?? "")?.[1];
  if (!code) return unavailable();
  const digest=await crypto.subtle.digest("SHA-256",new TextEncoder().encode(code));
  const hash=Array.from(new Uint8Array(digest),x=>x.toString(16).padStart(2,"0")).join("");
  // Do not consume or disclose a valid code on malformed requests.
  let parsed, message;
  try {
    parsed=await boundedJson(request,1024);
    if (typeof parsed?.body!=="string" || Object.keys(parsed).length!==1) throw Error();
    message=parsed.body.trim();
    if (!message || [...message].length>180 ||
        /[\u0000-\u0008\u000b-\u001f\u007f]|[\uD800-\uDFFF]/u.test(message)) throw Error();
  } catch { return json({error:"Invalid synthetic comment"},400); }
  // Deterministic IDs make retransmission of the same text idempotent.
  const fingerprint=await crypto.subtle.digest("SHA-256",new TextEncoder().encode(hash+"\u001f"+message));
  const id=VITA_ROOT+"-"+Array.from(new Uint8Array(fingerprint).slice(0,12),x=>x.toString(16).padStart(2,"0")).join("");
  // The quota and insert are in one SQL statement. The original, short
  // operator window still accepts just one insert with its original ID.
  const rows=await run(db,`INSERT INTO comments(id,app_id,user_id,status,body)
    SELECT CASE WHEN marker=? THEN ? ELSE ? END,?,?,'visible',? FROM ${WINDOW_TABLE} WHERE ${WINDOW}
    AND ${VALID_CODE}
    AND (marker<>? OR (SELECT count(*) FROM comments WHERE app_id=? AND user_id=?)<?)
    ON CONFLICT(id) DO NOTHING RETURNING id`,
    REHEARSAL_MARKER,id,VITA_ROOT,APP,VITA_USER,"[Vita · Prueba] "+message,hash,
    REHEARSAL_MARKER,APP,VITA_USER,REHEARSAL_MAX);
  if (rows.length) return json({synthetic_test:true,id:rows[0].id},201);
  const authorizedCode=await run(db,`SELECT 1 AS recognized FROM ${WINDOW_TABLE} WHERE ${WINDOW} AND ${VALID_CODE}`,hash);
  return authorizedCode.length ? json({error:"Synthetic comment already sent or trial quota reached"},409) : unavailable();
}

async function run(db, sql, ...values) {
  const result=await db.prepare(sql).bind(...values).all();
  if (!result?.success || !Array.isArray(result.results)) throw Error("preview query failed");
  return result.results;
}

const WINDOW_TABLE="psva_comment_preview_window";
async function operatorAction(action, db, request) {
  if (action === "arm-vita") {
    let found;
    try {
      found=await boundedJson(request,110);
      if (Object.keys(found ?? {}).length!==1 || typeof found.code_sha256!=="string" ||
          !/^[0-9a-f]{64}$/.test(found.code_sha256)) throw Error();
    } catch { return json({error:"Expected a test code digest"},400); }
    const rows=await run(db,`UPDATE ${WINDOW_TABLE} SET vita_code_hash=?,vita_code_until=min(expires_at,unixepoch()+?)
      WHERE ${WINDOW} AND vita_code_hash='' RETURNING vita_code_until`,found.code_sha256,CODE_SECONDS);
    return rows.length ? json({armed:true,...rows[0]},201) : json({error:"Code already issued or preview closed"},409);
  }
  if (action === "open") {
    // The marker is public test text, not a credential.
    const marker=Array.from(crypto.getRandomValues(new Uint8Array(5)),
      value=>value.toString(16).padStart(2,"0")).join("");
    const q=(sql,...args)=>db.prepare(sql).bind(...args);
    const staged=await db.batch([
      q(`UPDATE ${WINDOW_TABLE} SET marker=?,expires_at=unixepoch()+?
        WHERE singleton=1 AND marker='' AND closed=0 RETURNING marker,expires_at`,marker,OPEN_SECONDS),
      q(`INSERT INTO ratings(app_id,user_id,score) SELECT ?,?,4 FROM ${WINDOW_TABLE}
        WHERE ${WINDOW} AND marker=? ON CONFLICT DO NOTHING`,APP,OPERATOR,marker),
      q(`INSERT INTO ratings(app_id,user_id,score) SELECT ?,?,5 FROM ${WINDOW_TABLE}
        WHERE ${WINDOW} AND marker=? ON CONFLICT DO NOTHING`,APP,REPLIER,marker),
      q(`UPDATE app_stats SET stars_4=(SELECT count(*) FROM ratings WHERE app_id=? AND score=4),
        stars_5=(SELECT count(*) FROM ratings WHERE app_id=? AND score=5),updated_at=unixepoch()
        WHERE app_id=? AND EXISTS(SELECT 1 FROM ${WINDOW_TABLE} WHERE ${WINDOW} AND marker=?)`,APP,APP,APP,marker)
    ]);
    if(!staged?.every(row=>row.success))throw Error("preview open");
    const rows=staged[0].results;
    return rows.length ? json({synthetic_test:true,...rows[0]},201) : json({error:"Preview cannot reopen"},409);
  }
  if (action === "close") {
    // One batch closes the read gate and removes only reserved synthetic rows.
    // It cannot operate on a database without the preview marker table.
    const q=(sql,...v)=>db.prepare(sql).bind(...v);
    const guard=`EXISTS(SELECT 1 FROM ${WINDOW_TABLE} WHERE singleton=1 AND closed=1)`;
    const outcome=await db.batch([
      q(`UPDATE ${WINDOW_TABLE} SET closed=1,expires_at=0,vita_code_hash='',vita_code_until=0 WHERE singleton=1`),
      q(`DELETE FROM comments WHERE app_id=? AND id=? AND user_id=? AND ${guard}`,APP,REPLY,REPLIER),
      q(`DELETE FROM comments WHERE app_id=? AND id=? AND user_id=? AND ${guard}`,APP,ROOT,OPERATOR),
      q(`DELETE FROM comments WHERE app_id=? AND (id=? OR id GLOB ?) AND user_id=? AND ${guard}`,APP,VITA_ROOT,VITA_ROOT+"-*",VITA_USER),
      q(`DELETE FROM ratings WHERE app_id=? AND user_id IN (?,?) AND ${guard}`,APP,OPERATOR,REPLIER),
      q(`UPDATE app_stats SET stars_4=0,stars_5=0,updated_at=unixepoch() WHERE app_id=? AND ${guard}`,APP),
      q(`SELECT (SELECT count(*) FROM comments WHERE app_id=? AND (id IN (?,?,?) OR (id GLOB ? AND user_id=?)))
        +(SELECT count(*) FROM ratings WHERE app_id=? AND user_id IN (?,?)) AS remaining`,
        APP,ROOT,REPLY,VITA_ROOT,VITA_ROOT+"-*",VITA_USER,APP,OPERATOR,REPLIER)
    ]);
    if (!outcome?.every(x=>x.success) || outcome[6]?.results?.[0]?.remaining!==0) throw Error("cleanup failed");
    return json({closed:true,remaining:0},200);
  }
  const reply=action==="reply";
  // Fixed ID and armed-window predicate make posting one record per action,
  // including concurrent repeats. No user text or arbitrary SQL is accepted.
  const rows=await run(db,`INSERT INTO comments(id,app_id,user_id,status,body,parent_comment_id)
    SELECT ?,?,?,'visible',? || marker,? FROM ${WINDOW_TABLE} WHERE ${WINDOW}
    ${reply ? "AND EXISTS(SELECT 1 FROM comments WHERE id=? AND app_id=? AND status='visible' AND parent_comment_id IS NULL)" : ""}
    ON CONFLICT(id) DO NOTHING RETURNING id,body`,
    reply?REPLY:ROOT, APP, reply?REPLIER:OPERATOR, reply?"Respuesta sintética ":"Comentario sintético ",
    reply?ROOT:null, ...(reply?[ROOT,APP]:[]));
  return rows.length ? json({synthetic_test:true,...rows[0]},201) : json({error:"Already written or outside the active preview"},409);
}

export default {
  async fetch(request, env) {
    const url=new URL(request.url);
    const db=binding(env);
    // Healthy test traffic is strictly scoped to the configured HTTPS host.
    if (!db || url.protocol!=="https:" || url.origin!==env.PREVIEW_ORIGIN) return unavailable();
    try {
      if (url.pathname.startsWith(PREFIX)) {
        const action=url.pathname.slice(PREFIX.length);
        if (!ACTIONS.has(action) || request.method!=="POST" || url.search ||
            !authorized(request,env.PREVIEW_OPERATOR_TOKEN)) return unavailable();
        const origin=request.headers.get("Origin");
        if ((origin!==null&&origin!==url.origin) || (action!=="arm-vita"&&!(await emptyBody(request)))) {
          return json({error:"Expected an empty same-origin request"},400);
        }
        return await operatorAction(action,db,request);
      }
      if (url.pathname===VITA_PATH) return await vitaPublish(request,db);
      if (request.method!=="GET" || ![ROOTS_PATH,REPLIES_PATH,STATS_PATH].includes(url.pathname)) return unavailable();
      if (!(await run(db,`SELECT marker FROM ${WINDOW_TABLE} WHERE ${WINDOW}`)).length) return unavailable();
      // Forward only an anonymous GET to the existing paginated reader.
      const read=await community.fetch(new Request(url.href),{DB:db});
      const headers=new Headers(read.headers);headers.set("Cache-Control","no-store");
      headers.set("X-PSVA-Preview","synthetic");
      return new Response(read.body,{status:read.status,headers});
    } catch {
      return json({error:"Preview unavailable"},503);
    }
  }
};
