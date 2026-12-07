import {canonicalRecovery,codeDigest,recoveryCodes} from "../beta/recovery.mjs";
const BETA_SESSION_COOKIE="__Host-psva_beta_session";
const MATCH_TOKEN=/^[a-f0-9]{64}$/;
const MATCH_CODE=/^[A-Z2-7]{10}$/;
const MATCH_UUID=/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;
const VITA_TTL=24*60*60;
// SQLite requires a non-null expiry. This sentinel keeps the existing auth
// predicates and lets earlier Workers validate a production device on rollback.
const PERSISTENT_VITA_EXPIRY=253402300799;
const headers={"Cache-Control":"no-store","X-Content-Type-Options":"nosniff",
 "Referrer-Policy":"no-referrer","Content-Security-Policy":"default-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"};
const json=(value,status=200,extra={})=>Response.json(value,{status,headers:{...headers,...extra}});
const error=(message,status)=>json({error:message},status);
const notFound=()=>error("Not found",404);
const unauthorized=()=>error("Authentication required",401);
const conflict=()=>error("Unavailable or already used",409);
const bytes=n=>crypto.getRandomValues(new Uint8Array(n));
const hex=v=>Array.from(v,b=>b.toString(16).padStart(2,"0")).join("");
const random=()=>hex(bytes(32));
const sum=async s=>new Uint8Array(await crypto.subtle.digest("SHA-256",new TextEncoder().encode(s)));
const digest=async s=>hex(await sum(s));
const code=()=>Array.from(bytes(10),v=>"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"[v&31]).join("");
const sql=(db,text,...args)=>db.prepare(text).bind(...args);
async function query(db,text,...args){
 const r=await sql(db,text,...args).all();
 if(!r?.success||!Array.isArray(r.results))throw Error("Database failure");
 return r.results;
}
async function batch(db,stmts){
 const r=await db.batch(stmts);
 if(!r?.every(x=>x.success))throw Error("Database failure");
 return r;
}
async function noBody(request){
 const length=request.headers.get("Content-Length");
 if(length!==null&&!/^0+$/.test(length))return false;
 if(!request.body)return true;
 const reader=request.body.getReader();
 try{
  for(let i=0;i<8;i++){
   const {done,value}=await reader.read();
   if(done)return true;
   if(!value||value.byteLength)return false;
  }
  return false;
 } finally {try{await reader.cancel();}finally{reader.releaseLock();}}
}
function cookie(request,name){
 const items=(request.headers.get("Cookie")??"").split(";").map(x=>x.trim()).filter(x=>x.startsWith(name+"="));
 return items.length===1 ? items[0].slice(name.length+1) : "";
}
const secureCookie=(name,value,seconds,site="Strict")=>`${name}=${value}; Path=/; HttpOnly; Secure; SameSite=${site}; Max-Age=${seconds}`;
function redirect(url,cookies=[]){
 const h=new Headers({...headers,Location:url});
 for(const value of cookies)h.append("Set-Cookie",value);
 return new Response(null,{status:303,headers:h});
}
async function input(request,keys,max=4096,optional=[]){
 if(!/^application\/json(?:;\s*charset=utf-8)?$/i.test(request.headers.get("Content-Type")??""))throw new TypeError("Invalid data");
 if(!request.body || Number(request.headers.get("Content-Length")||0)>max)throw new TypeError("Invalid data");
 const reader=request.body.getReader(), buffer=new Uint8Array(max);
 let offset=0;
 try{
  for(let i=0;i<128;i++){
   const {done,value}=await reader.read();
   if(done){
    const data=JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(buffer.subarray(0,offset)));
    if(!data||Array.isArray(data)||typeof data!=="object"||
       keys.some(key=>!Object.hasOwn(data,key))||
       Object.keys(data).some(key=>!keys.includes(key)&&!optional.includes(key)))throw new TypeError("Invalid fields");
    return data;
   }
   if(offset+value.length>buffer.length)throw new TypeError("Invalid data");
   buffer.set(value,offset);offset+=value.length;
  }
  throw new TypeError("Invalid data");
 }finally{try{await reader.cancel();}finally{reader.releaseLock();}}
}
const extractId=raw=>{
 const v=decodeURIComponent(raw);
 if(!v||v.length>128||v!==v.trim()||/[\u0000-\u001f\u007f/]/.test(v)||v==="."||v==="..")throw new TypeError("Invalid id");
 return v;
};
function cleanBody(value,max=500){
 if(typeof value!=="string")throw new TypeError("Invalid body");
 const s=value.trim();
 if(!s||[...s].length>max||/[\u0000-\u0008\u000b-\u001f\u007f]|[\uD800-\uDFFF]/u.test(s))throw new TypeError("Invalid body");
 return s;
}
const active= `SELECT s.user_id,c.kind,u.role,u.provider FROM sessions s JOIN beta_session_context c ON c.token_hash=s.token_hash
 JOIN users u ON u.id=s.user_id AND u.status='active'
 JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
 WHERE s.token_hash=? AND s.revoked_at IS NULL AND s.expires_at>unixepoch() AND u.provider IN ('github','passkey') AND c.kind=?`;
async function identity(request,db,origin,provider,sessionCookie=BETA_SESSION_COOKIE){
 const auth=request.headers.get("Authorization");
 const web=auth===null;
 // Never accept a device bearer from a browser-origin request or a web cookie cross-site.
 if(web?(request.method!=="GET"&&request.headers.get("Origin")!==origin):
  request.headers.has("Origin")||request.headers.has("Cookie"))return null;
 const token=web?cookie(request,sessionCookie):/^Bearer ([a-f0-9]{64})$/.exec(auth)?.[1];
 if(!token||!MATCH_TOKEN.test(token))return null;
 const hash=await digest(token),kind=web?"web":"vita";
 const [user]=await query(db,active,hash,kind);
 return user?.provider===provider?{...user,hash,kind}:null;
}
const liveSession=`EXISTS (SELECT 1 FROM (${active}) auth WHERE auth.user_id=?)`;
const sessionArgs=user=>[user.hash,user.kind,user.user_id];
async function budget(db,bucket,limit){
 const rows=await query(db,`INSERT INTO beta_budget(bucket,minute,spent)
 VALUES(?,unixepoch()/60,1)
 ON CONFLICT(bucket,minute) DO UPDATE SET spent=spent+1 WHERE spent<?
 RETURNING spent`,bucket,limit);
 return rows.length===1;
}
const limitResponse=()=>json({error:"Try again later"},429,{"Retry-After":"60"});
async function deviceStart(request,db,accountPath="/beta/"){
 if(request.headers.has("Origin")||request.headers.has("Cookie")||!await noBody(request))return notFound();
 if(!await budget(db,"device-start",16))return limitResponse();
 const secret=random(),userCode=code();
 await batch(db,[sql(db,"DELETE FROM beta_device_challenges WHERE expires_at<=unixepoch()"),
  sql(db,"INSERT INTO beta_device_challenges(device_hash,user_code_hash,expires_at) VALUES(?,?,unixepoch()+480)",await digest(secret),await digest(userCode))]);
 return json({device_code:secret,user_code:userCode,verification_uri:accountPath,expires_in:480,interval:5},201);
}
async function approve(request,db,user){
 if(user.kind!=="web")return unauthorized();
 const {user_code}=await input(request,["user_code"]);
 if(typeof user_code!=="string"||!MATCH_CODE.test(user_code))throw new TypeError("Invalid code");
 const rows=await query(db,`UPDATE beta_device_challenges SET approved_by=? WHERE user_code_hash=?
  AND approved_by IS NULL AND issued_hash IS NULL AND expires_at>unixepoch() AND ${liveSession} RETURNING expires_at`,
 user.user_id,await digest(user_code),...sessionArgs(user));
 return rows.length===1?json({linked:true}):conflict();
}
async function deviceExchange(request,db,provider,{persistent=false}={}){
 if(request.headers.has("Origin")||request.headers.has("Cookie"))return notFound();
 if(!await budget(db,"device-exchange",90))return limitResponse();
 const {device_code}=await input(request,["device_code"]);
 if(typeof device_code!=="string"||!MATCH_TOKEN.test(device_code))throw new TypeError("Invalid code");
 const dh=await digest(device_code);
 const [current]=await query(db,"SELECT approved_by,issued_hash FROM beta_device_challenges WHERE device_hash=? AND expires_at>unixepoch()",dh);
 if(!current||current.issued_hash)return conflict();
 if(!current.approved_by)return json({pending:true,interval:5},202);
 const token=random(),hash=await digest(token),publicID=crypto.randomUUID();
 const r=await batch(db,[
  sql(db,`UPDATE beta_device_challenges SET issued_hash=? WHERE device_hash=? AND issued_hash IS NULL
   AND expires_at>unixepoch() AND EXISTS(SELECT 1 FROM users u JOIN beta_invites i ON i.subject=u.provider_subject
    WHERE u.id=approved_by AND u.status='active' AND u.provider=? AND i.enabled=1) RETURNING device_hash`,hash,dh,provider),
  sql(db,`INSERT INTO sessions(token_hash,user_id,expires_at)
   SELECT ?,approved_by,CASE WHEN ? THEN ? ELSE unixepoch()+? END FROM beta_device_challenges WHERE device_hash=? AND issued_hash=?`,hash,persistent?1:0,PERSISTENT_VITA_EXPIRY,VITA_TTL,dh,hash),
  sql(db,"INSERT INTO beta_session_context(token_hash,kind,public_id) SELECT token_hash,'vita',? FROM sessions WHERE token_hash=?",publicID,hash)
 ]);
 // Preserve the original three-field response for the already published Vita parser.
 return r[0].results.length===1?json({session_token:token,expires_in:VITA_TTL,device_id:publicID},201):conflict();
}

async function devices(db,user){
 if(user.kind!=="web")return unauthorized();
 const items=await query(db,`SELECT c.public_id AS id,s.created_at,s.expires_at FROM sessions s JOIN beta_session_context c USING(token_hash)
  WHERE s.user_id=? AND c.kind='vita' AND s.revoked_at IS NULL AND s.expires_at>unixepoch() AND ${liveSession}
  ORDER BY s.created_at DESC,c.public_id LIMIT 30`,user.user_id,...sessionArgs(user));
 return json({items});
}
async function revokeDevice(db,user,id){
 if(user.kind!=="web"||!MATCH_UUID.test(id))return notFound();
 const r=await query(db,`UPDATE sessions SET revoked_at=unixepoch() WHERE user_id=? AND revoked_at IS NULL
  AND token_hash IN(SELECT token_hash FROM beta_session_context WHERE kind='vita' AND public_id=?)
  AND ${liveSession} RETURNING token_hash`,user.user_id,id,...sessionArgs(user));
 return r.length?json({revoked:true}):notFound();
}
async function logout(db,user,sessionCookie=BETA_SESSION_COOKIE){
 await query(db,"UPDATE sessions SET revoked_at=unixepoch() WHERE token_hash=? AND revoked_at IS NULL RETURNING token_hash",user.hash);
 return json({revoked:true},200,user.kind==="web"?{"Set-Cookie":secureCookie(sessionCookie,"",0)}:{});
}
async function postComment(request,db,user,app,idPrefix="beta-",validateSticker=null){
 const data=await input(request,["body","parent_id","request_id"],4096,validateSticker?["sticker_id"]:[]);
 const sticker=Object.hasOwn(data,"sticker_id")?data.sticker_id:null;
 const {parent_id:parent,request_id:rid}=data;
 if(typeof rid!=="string"||!MATCH_UUID.test(rid)||
  (parent!==null&&(typeof parent!=="string"||extractId(parent)!==parent)))throw new TypeError("Invalid comment");
 const stickerOnly=sticker!==null&&typeof data.body==="string"&&data.body.trim()==="";
 const body=stickerOnly?"[Sticker]":cleanBody(data.body);
 if(Object.hasOwn(data,"sticker_id")&&(typeof sticker!=="string"||!await validateSticker(sticker)))
  throw new TypeError("Invalid sticker");
 const stickerFields=validateSticker?[sticker,Number(stickerOnly)]:[];
 const id=idPrefix+await digest(user.user_id+"\n"+rid);
 const r=await query(db,`INSERT INTO comments(id,app_id,user_id,body,parent_comment_id${validateSticker?",sticker_id,sticker_only":""})
 SELECT ?,a.id,?,?,?${validateSticker?",?,?":""} FROM apps a WHERE a.id=? AND a.active=1 AND ${liveSession}
 AND (? IS NULL OR EXISTS(SELECT 1 FROM comments p JOIN users pu ON pu.id=p.user_id AND pu.status='active'
 WHERE p.id=? AND p.app_id=a.id AND p.parent_comment_id IS NULL AND p.status='visible'))
 ON CONFLICT(id) DO NOTHING RETURNING id`,id,user.user_id,body,parent,...stickerFields,app,...sessionArgs(user),parent,parent);
 if(r.length)return json({id,created:true},201);
 const same=await query(db,`SELECT id FROM comments WHERE id=? AND app_id=? AND user_id=? AND body=?
  AND parent_comment_id IS ?${validateSticker?" AND sticker_id IS ? AND sticker_only = ?":""} AND status='visible' AND ${liveSession}`,
  id,app,user.user_id,body,parent,...stickerFields,...sessionArgs(user));
 return same.length?json({id,created:false}):conflict();
}
async function editComment(request,db,user,id){
 const {body:raw}=await input(request,["body"]), body=cleanBody(raw);
 const r=await query(db,`UPDATE comments SET body=?,updated_at=unixepoch()
 WHERE id=? AND user_id=? AND status='visible' AND ${liveSession}
 AND EXISTS(SELECT 1 FROM apps WHERE id=app_id AND active=1)
 AND (parent_comment_id IS NULL OR EXISTS(SELECT 1 FROM comments p JOIN users pu ON pu.id=p.user_id AND pu.status='active'
      WHERE p.id=comments.parent_comment_id AND p.status='visible'))
 RETURNING id`,body,id,user.user_id,...sessionArgs(user));
 return r.length?json({id,updated:true}):notFound();
}
const ratingVersion=request=>request.headers.get("X-PSVA-Comment-Rating");
const exactRatings=request=>ratingVersion(request)==="3";
async function rating(request,db,user,app,alwaysExact=false){
 const exact=alwaysExact||exactRatings(request), {score}=await input(request,["score"]);
 const ticks=typeof score==="number"?score*2:NaN;
 if(exact?(!Number.isInteger(ticks)||ticks<1||ticks>10):
   (!Number.isInteger(score)||score<1||score>5))throw new TypeError("Invalid rating");
 const save=`INSERT INTO ratings(app_id,user_id,score)
 SELECT id,?,? FROM apps WHERE id=? AND active=1 AND ${liveSession}
 ON CONFLICT(app_id,user_id) DO UPDATE SET score=excluded.score,updated_at=unixepoch() RETURNING score`;
 if(!exact){
  const r=await query(db,save,user.user_id,score,app,...sessionArgs(user));
  return r.length?json({score}):notFound();
 }
 // Same batch, same transaction. The legacy score is a rounded compatibility
 // bucket; its update trigger removes any earlier exact score before insertion.
 const [legacy,precision]=await batch(db,[
  sql(db,save,user.user_id,Math.ceil(ticks/2),app,...sessionArgs(user)),
  sql(db,`INSERT INTO beta_exact_ratings(app_id,user_id,ticks)
   SELECT r.app_id,r.user_id,? FROM ratings r JOIN apps a ON a.id=r.app_id AND a.active=1
   WHERE r.app_id=? AND r.user_id=? AND ${liveSession}
   ON CONFLICT(app_id,user_id) DO UPDATE SET ticks=excluded.ticks RETURNING ticks`,ticks,app,user.user_id,...sessionArgs(user))
 ]);
 return legacy.results.length===1&&precision.results.length===1?json({score:ticks/2}):notFound();
}
async function exactRatingStats(db,user,value){
 // Exact distribution and the viewer's vote come from one bounded snapshot.
 const groups=await query(db,`SELECT coalesce(h.ticks,r.score*2) AS ticks,count(*) AS total,
  max(r.user_id=?) AS mine FROM ratings r
  JOIN users u ON u.id=r.user_id AND u.status='active'
  LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
  WHERE r.app_id=? GROUP BY 1`,user?.user_id??"",value.id);
 const half=Array(10).fill(0);
 let count=0,sum=0,mine=null;
 for(const row of groups){
  if(!Number.isInteger(row.ticks)||row.ticks<1||row.ticks>10||
     !Number.isSafeInteger(row.total)||row.total<1)throw Error("Invalid beta rating row");
  half[row.ticks-1]=row.total;
  count+=row.total;sum+=row.ticks*row.total;
  if(row.mine===1)mine=row.ticks/2;
 }
 return {...value,ratings_count:count,average_rating:count?Math.round(50*sum/count)/100:null,
  rating_histogram:Array.from({length:5},(_,i)=>half[2*i]+half[2*i+1]),
  rating_histogram_half:half,my_rating:mine};
}
async function exactCommentRatings(db,page){
 if(!page.items.length)return page;
 const ids=page.items.map(item=>item.id);
 const rows=await query(db,`SELECT c.id,coalesce(h.ticks,r.score*2) AS ticks
  FROM comments c JOIN ratings r ON r.app_id=c.app_id AND r.user_id=c.user_id
  LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
  WHERE c.id IN (${ids.map(()=>"?").join(",")})`,...ids);
 const ratings=new Map(rows.map(row=>[row.id,row.ticks]));
 const result={...page,items:page.items.map(item=>{
  const ticks=ratings.get(item.id);
  return Number.isInteger(ticks)&&ticks>=1&&ticks<=10?{...item,author_rating:ticks/2}:item;
 })};
 if(new TextEncoder().encode(JSON.stringify(result)).length>48*1024)throw Error("Comment page too large");
 return result;
}
async function report(request,db,user,id){
 const {reason:value}=await input(request,["reason"]),reason=cleanBody(value,300);
 const r=await query(db,`INSERT INTO reports(id,comment_id,reporter_id,reason)
 SELECT ?,c.id,?,? FROM comments c JOIN apps a ON a.id=c.app_id AND a.active=1
 JOIN users u ON u.id=c.user_id AND u.status='active'
 WHERE c.id=? AND c.status='visible' AND c.user_id<>? AND ${liveSession}
 AND (c.parent_comment_id IS NULL OR EXISTS(SELECT 1 FROM comments p JOIN users pu ON pu.id=p.user_id AND pu.status='active'
      WHERE p.id=c.parent_comment_id AND p.status='visible'))
 ON CONFLICT(comment_id,reporter_id) DO NOTHING RETURNING id`,
 crypto.randomUUID(),user.user_id,reason,id,user.user_id,...sessionArgs(user));
 return r.length?json({received:true},201):conflict();
}

const moderator=(u)=>u.kind==="web"&&(u.role==="moderator"||u.role==="admin");
const liveModerator=`EXISTS (SELECT 1 FROM (${active}) auth WHERE auth.user_id=? AND auth.role IN ('moderator','admin'))`;
async function reportQueue(db,user){
 if(!moderator(user))return notFound();
 const items=await query(db,`SELECT r.id,r.comment_id,r.reason,r.created_at,
 c.app_id,c.body,c.status AS comment_status
 FROM reports r JOIN comments c ON c.id=r.comment_id
 WHERE r.status='pending' AND ${liveModerator}
 ORDER BY r.created_at,r.id LIMIT 25`,...sessionArgs(user));
 return json({items});
}
async function moderate(request,db,user,target,id){
 if(!moderator(user))return notFound();
 const {action,reason:value}=await input(request,["action","reason"]);
 const reason=cleanBody(value,500), audit=crypto.randomUUID();
 if(target==="comments"){
  const to=action==="hide"?"hidden":action==="restore"?"visible":null;
  if(!to)throw new TypeError("Invalid moderation action");
  const from=to==="visible"?"hidden":"visible";
  const change=await batch(db,[
   sql(db,`INSERT INTO moderation_logs(id,actor_id,action,target_comment_id,reason)
    SELECT ?,?,?,c.id,? FROM comments c JOIN apps a ON a.id=c.app_id AND a.active=1
    WHERE c.id=? AND c.status=? AND ${liveModerator} RETURNING id`,
   audit,user.user_id,action==="hide"?"hide_comment":"restore_comment",reason,id,from,...sessionArgs(user)),
   sql(db,`UPDATE comments SET status=?,updated_at=unixepoch() WHERE id=? AND status=?
     AND EXISTS(SELECT 1 FROM moderation_logs WHERE id=? AND target_comment_id=comments.id) RETURNING id`,to,id,from,audit)
  ]);
  return change[0].results.length&&change[1].results.length?json({status:to}):conflict();
 }
 const to=action==="resolve"?"resolved":action==="dismiss"?"dismissed":null;
 if(!to)throw new TypeError("Invalid report action");
 const change=await batch(db,[
  sql(db,`INSERT INTO moderation_logs(id,actor_id,action,target_report_id,reason)
   SELECT ?,?,?,r.id,? FROM reports r WHERE r.id=? AND r.status='pending' AND ${liveModerator} RETURNING id`,
   audit,user.user_id,action==="resolve"?"resolve_report":"dismiss_report",reason,id,...sessionArgs(user)),
  sql(db,`UPDATE reports SET status=?,resolved_at=unixepoch() WHERE id=? AND status='pending'
    AND EXISTS(SELECT 1 FROM moderation_logs WHERE id=? AND target_report_id=reports.id) RETURNING id`,to,id,audit)
 ]);
 return change[0].results.length&&change[1].results.length?json({status:to}):conflict();
}

async function rotateVitaRecovery(request,db,user,pepper){
 if(user.kind!=="vita"||user.provider!=="passkey")return notFound();
 if(!await noBody(request))return error("Recovery rotation does not accept a body",400);
 if(!await budget(db,"vita-recovery-"+user.user_id,1))return limitResponse();
 const pack=recoveryCodes();
 const digests=await Promise.all(pack.map(code=>codeDigest(pepper,"recovery",canonicalRecovery(code))));
 const guard=sessionArgs(user);
 const changed=await batch(db,[
  sql(db,`UPDATE beta_passkey_recovery SET revoked_at=unixepoch()
    WHERE user_id=? AND used_at IS NULL AND revoked_at IS NULL AND ${liveSession}`,user.user_id,...guard),
  ...digests.map(hash=>sql(db,`INSERT INTO beta_passkey_recovery(hash,user_id)
    SELECT ?,? WHERE ${liveSession} RETURNING hash`,hash,user.user_id,...guard))
 ]);
 return changed.slice(1).every(r=>r.results.length===1)?json({recovery_codes:pack},201):unauthorized();
}


export {headers,
 json,
 error,
 notFound,
 unauthorized,
 random,
 sum,
 digest,
 sql,
 query,
 batch,
 cookie,
 secureCookie,
 redirect,
 input,
 extractId,
 identity,
 liveSession,
 sessionArgs,
 budget,
 limitResponse,
 deviceStart,
 deviceExchange,
 approve,
 devices,
 revokeDevice,
 logout,
 postComment,
 editComment,
 ratingVersion,
 rating,
 exactRatingStats,
 exactCommentRatings,
 report,
 moderator,
 reportQueue,
 moderate,
 rotateVitaRecovery};
