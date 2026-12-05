// Private beta candidate. Never deploy as the public community Worker.
import publicReader,{readComments} from "../src/worker.js";
import {buildDownloadTrial} from "./download-trial.mjs";
import {buildPasskeys} from "./passkeys.mjs";
import {canonicalRecovery,codeDigest,recoveryCodes,validPepper} from "./recovery.mjs";
const PREFIX="/v1/beta/";
const LOGIN_COOKIE="__Host-psva_beta_login";
const SESSION_COOKIE="__Host-psva_beta_session";
const MATCH_TOKEN=/^[a-f0-9]{64}$/;
const MATCH_CODE=/^[A-Z2-7]{10}$/;
const MATCH_UUID=/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;
const GITHUB="https://github.com";
const GITHUB_API="https://api.github.com";
const WEB_TTL=8*60*60, VITA_TTL=24*60*60;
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
const base64url=v=>btoa(String.fromCharCode(...v)).replace(/\+/g,"-").replace(/\//g,"_").replace(/=+$/,"");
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
async function input(request,keys,max=4096){
 if(!/^application\/json(?:;\s*charset=utf-8)?$/i.test(request.headers.get("Content-Type")??""))throw new TypeError("Invalid data");
 if(!request.body || Number(request.headers.get("Content-Length")||0)>max)throw new TypeError("Invalid data");
 const reader=request.body.getReader(), buffer=new Uint8Array(max);
 let offset=0;
 try{
  for(let i=0;i<128;i++){
   const {done,value}=await reader.read();
   if(done){
    const data=JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(buffer.subarray(0,offset)));
    if(!data||Array.isArray(data)||typeof data!=="object"||Object.keys(data).sort().join(",")!==[...keys].sort().join(","))throw new TypeError("Invalid fields");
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
async function identity(request,db,origin,provider="github"){
 const auth=request.headers.get("Authorization");
 const web=auth===null;
 // Never accept a device bearer from a browser-origin request or a web cookie cross-site.
 if(web?(request.method!=="GET"&&request.headers.get("Origin")!==origin):
  request.headers.has("Origin")||request.headers.has("Cookie"))return null;
 const token=web?cookie(request,SESSION_COOKIE):/^Bearer ([a-f0-9]{64})$/.exec(auth)?.[1];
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
const loginReady=env=>typeof env.GITHUB_CLIENT_ID==="string"&&/^[A-Za-z0-9_]{8,64}$/.test(env.GITHUB_CLIENT_ID)&&typeof env.GITHUB_CLIENT_SECRET==="string"&&env.GITHUB_CLIENT_SECRET.length>=20;
async function beginLogin(request,env,db,origin){
 if(!loginReady(env)||request.headers.get("Origin")!==origin)return notFound();
 if(!await budget(db,"oauth-start",20))return limitResponse();
 const state=random(),verifier=random();
 await batch(db,[sql(db,"DELETE FROM beta_oauth_challenges WHERE expires_at<=unixepoch()"),
  sql(db,"DELETE FROM beta_budget WHERE minute<unixepoch()/60-1440"),
  sql(db,"INSERT INTO beta_oauth_challenges(state_hash,expires_at) VALUES(?,unixepoch()+300)",await digest(state))]);
 const dest=new URL("/login/oauth/authorize",GITHUB);
 dest.search=new URLSearchParams({client_id:env.GITHUB_CLIENT_ID,redirect_uri:origin+PREFIX+"auth/github/callback",
  state,code_challenge:base64url(await sum(verifier)),code_challenge_method:"S256",scope:"",allow_signup:"false"}).toString();
 return redirect(dest.href,[secureCookie(LOGIN_COOKIE,state+"."+verifier,300,"Lax")]);
}
async function githubIdentity(githubFetch,env,origin,authorization,verifier){
 const config=new URLSearchParams({client_id:env.GITHUB_CLIENT_ID,client_secret:env.GITHUB_CLIENT_SECRET,
  code:authorization,code_verifier:verifier,redirect_uri:origin+PREFIX+"auth/github/callback"});
 const r=await githubFetch(GITHUB+"/login/oauth/access_token",{method:"POST",body:config,redirect:"manual",
  signal:AbortSignal.timeout(6000),headers:{Accept:"application/json"}});
 if(!r.ok)return null;
 const token=(await r.json()).access_token;
 if(typeof token!=="string"||!/^[A-Za-z0-9_]{16,200}$/.test(token))return null;
 const profile=await githubFetch(GITHUB_API+"/user",{redirect:"manual",signal:AbortSignal.timeout(6000),
  headers:{Authorization:"Bearer "+token,Accept:"application/vnd.github+json","User-Agent":"PSVitaAlive-Private-Beta"}});
 if(!profile.ok)return null;
 const me=await profile.json();
 if(!Number.isSafeInteger(me.id)||me.id<1||typeof me.login!=="string"||!/^[a-zA-Z0-9-]{1,39}$/.test(me.login))return null;
 return {subject:String(me.id),name:me.login};
}
async function completeLogin(request,env,db,origin,githubFetch){
 if(!loginReady(env))return notFound();
 const params=new URL(request.url).searchParams;
 const state=params.get("state"),authorization=params.get("code");
 const [saved,verifier,extra]=cookie(request,LOGIN_COOKIE).split(".");
 if(!MATCH_TOKEN.test(state??"")||saved!==state||!MATCH_TOKEN.test(verifier??"")||extra!==undefined||
  params.getAll("state").length!==1||params.getAll("code").length!==1||!/^[-A-Za-z0-9_]{1,160}$/.test(authorization??""))return unauthorized();
 const taken=await query(db,"DELETE FROM beta_oauth_challenges WHERE state_hash=? AND expires_at>unixepoch() RETURNING state_hash",await digest(state));
 if(taken.length!==1)return unauthorized();
 const info=await githubIdentity(githubFetch,env,origin,authorization,verifier);
 if(!info)return unauthorized();
 const users=await query(db,`INSERT INTO users(id,provider,provider_subject,display_name)
   SELECT ?,'github',?,? WHERE EXISTS(SELECT 1 FROM beta_invites WHERE subject=? AND enabled=1)
   ON CONFLICT(provider,provider_subject) DO UPDATE SET display_name=excluded.display_name WHERE users.status='active'
   RETURNING id`,crypto.randomUUID(),info.subject,info.name,info.subject);
 if(users.length!==1)return error("Not invited to the private beta",403);
 const token=random(), hash=await digest(token);
 await batch(db,[sql(db,"INSERT INTO sessions(token_hash,user_id,expires_at) VALUES(?,?,unixepoch()+?)",hash,users[0].id,WEB_TTL),
  sql(db,"INSERT INTO beta_session_context(token_hash,kind,public_id) VALUES(?,'web',?)",hash,crypto.randomUUID())]);
 return redirect("/beta/",[secureCookie(LOGIN_COOKIE,"",0,"Lax"),secureCookie(SESSION_COOKIE,token,WEB_TTL)]);
}
async function deviceStart(request,db){
 if(request.headers.has("Origin")||request.headers.has("Cookie")||!await noBody(request))return notFound();
 if(!await budget(db,"device-start",16))return limitResponse();
 const secret=random(),userCode=code();
 await batch(db,[sql(db,"DELETE FROM beta_device_challenges WHERE expires_at<=unixepoch()"),
  sql(db,"INSERT INTO beta_device_challenges(device_hash,user_code_hash,expires_at) VALUES(?,?,unixepoch()+480)",await digest(secret),await digest(userCode))]);
 return json({device_code:secret,user_code:userCode,verification_uri:"/beta/",expires_in:480,interval:5},201);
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
async function deviceExchange(request,db,provider){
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
   SELECT ?,approved_by,unixepoch()+? FROM beta_device_challenges WHERE device_hash=? AND issued_hash=?`,hash,VITA_TTL,dh,hash),
  sql(db,"INSERT INTO beta_session_context(token_hash,kind,public_id) SELECT token_hash,'vita',? FROM sessions WHERE token_hash=?",publicID,hash)
 ]);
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
async function logout(db,user){
 await query(db,"UPDATE sessions SET revoked_at=unixepoch() WHERE token_hash=? AND revoked_at IS NULL RETURNING token_hash",user.hash);
 return json({revoked:true},200,user.kind==="web"?{"Set-Cookie":secureCookie(SESSION_COOKIE,"",0)}:{});
}
async function postComment(request,db,user,app){
 const data=await input(request,["body","parent_id","request_id"]), body=cleanBody(data.body);
 const {parent_id:parent,request_id:rid}=data;
 if(typeof rid!=="string"||!MATCH_UUID.test(rid)||
  (parent!==null&&(typeof parent!=="string"||extractId(parent)!==parent)))throw new TypeError("Invalid comment");
 const id="beta-"+await digest(user.user_id+"\n"+rid);
 const r=await query(db,`INSERT INTO comments(id,app_id,user_id,body,parent_comment_id)
 SELECT ?,a.id,?,?,? FROM apps a WHERE a.id=? AND a.active=1 AND ${liveSession}
 AND (? IS NULL OR EXISTS(SELECT 1 FROM comments p JOIN users pu ON pu.id=p.user_id AND pu.status='active'
 WHERE p.id=? AND p.app_id=a.id AND p.parent_comment_id IS NULL AND p.status='visible'))
 ON CONFLICT(id) DO NOTHING RETURNING id`,id,user.user_id,body,parent,app,...sessionArgs(user),parent,parent);
 if(r.length)return json({id,created:true},201);
 const same=await query(db,`SELECT id FROM comments WHERE id=? AND app_id=? AND user_id=? AND body=?
  AND parent_comment_id IS ? AND status='visible' AND ${liveSession}`,id,app,user.user_id,body,parent,...sessionArgs(user));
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
async function rating(request,db,user,app){
 const exact=exactRatings(request), {score}=await input(request,["score"]);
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
  WHERE r.app_id=? GROUP BY 1`,user.user_id,value.id);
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

import {page,script,css} from "./panel.mjs";
const assets={"/beta/":[page,"text/html; charset=utf-8"],"/beta/panel.js":[script,"text/javascript; charset=utf-8"],
 "/beta/panel.css":[css,"text/css; charset=utf-8"]};
export function buildBeta({githubFetch=globalThis.fetch,passkeyLibrary}={}){
 const downloadTrial=buildDownloadTrial({query,sql,batch,input,budget,limitResponse,json,notFound,unauthorized,liveSession,sessionArgs});
 const passkeyAuth=buildPasskeys({sql,query,batch,random,digest,cookie,secureCookie,input,budget,limitResponse,json,notFound,unauthorized,identity},passkeyLibrary);
 return {async fetch(request,env){
  const u=new URL(request.url),origin=env?.BETA_ORIGIN,db=env?.BETA_DB;
  if(env?.BETA_ACCOUNT_WRITES!=="true"||env.DB||!db||
   !/^https:\/\/[a-z0-9-]+(?:\.[a-z0-9-]+)+$/.test(origin??"")||
   origin==="https://api-psvitaalive.vegettosandev.com"||u.origin!==origin)return notFound();
  const method=request.method,path=u.pathname;
  if(!(path.startsWith(PREFIX)||Object.hasOwn(assets,path))||u.search.length>2048)return notFound();
  if(!["passkey","github-lab"].includes(env.BETA_AUTH_MODE))return notFound();
  const passkeyMode=env.BETA_AUTH_MODE==="passkey";
  const provider=passkeyMode?"passkey":"github";
  if(passkeyMode&&!validPepper(env.BETA_PASSKEY_PEPPER))return notFound();
  try {
   const marker=await query(db,"SELECT purpose FROM beta_scope WHERE singleton=1");
   if(marker.length!==1||marker[0].purpose!=="isolated-accounts-v1")return notFound();
   const storeQuery=path==="/beta/"&&/^\?from=store-preview(?:&title_id=[A-Z0-9]{9})?$/.test(u.search);
   if(method==="GET"&&Object.hasOwn(assets,path)&&(!u.search||storeQuery)){
    let [body,type]=assets[path];
    if(passkeyMode&&path==="/beta/")body=body.replace('id="signed-out"','id="signed-out" hidden').replace('id="passkey-login" hidden','id="passkey-login"');
    return new Response(body,{headers:{...headers,"Content-Type":type,"X-Robots-Tag":"noindex, nofollow",
     "Content-Security-Policy":"default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src https://vegettosan.github.io/PSVitaAlive/assets/logo/PSVitaAlive_Store_logo_text.png; frame-ancestors 'none'; base-uri 'none'; form-action 'self' https://github.com"}});
   }
   if(path===PREFIX+"health"&&method==="GET"&&!u.search)
    return json({service:"PSVitaAlive Private Beta",protocol:1});
   if(path.startsWith(PREFIX+"passkeys/"))return await passkeyAuth(request,env,db,origin);
   if(passkeyMode&&path.startsWith(PREFIX+"auth/github/"))return notFound();
   if(path===PREFIX+"auth/github/callback"&&method==="GET"&&!passkeyMode)return await completeLogin(request,env,db,origin,githubFetch);
   // GET pages for authenticated beta testers use only the catalog reader,
   // against the ISOLATED D1, without forwarding credentials or extra flags.
   const read=method==="GET"&&/^\/(?:apps\/[^/]+\/(?:comments|stats)|comments\/[^/]+\/replies)$/.test(path.slice(PREFIX.length-1));
   if(u.search&&!read)return notFound();
   if(path===PREFIX+"auth/github/start"&&method==="POST"&&!passkeyMode)return await beginLogin(request,env,db,origin);
   if(path===PREFIX+"device/start"&&method==="POST")return await deviceStart(request,db);
   if(path===PREFIX+"device/exchange"&&method==="POST")return await deviceExchange(request,db,provider);
   const user=await identity(request,db,origin,provider);
   if(!user)return unauthorized();
   if(path===downloadTrial.path)return await downloadTrial.write(request,env,db,user);
   if(read){
    const dest=origin+path.slice(PREFIX.length-1).replace(/^\//,"/v1/")+u.search;
    const clean=new Request(dest), url=new URL(dest);
    const roots=/^\/v1\/apps\/([^/]+)\/comments$/.exec(url.pathname);
    const replies=/^\/v1\/comments\/([^/]+)\/replies$/.exec(url.pathname);
    const version=ratingVersion(request);
    const commentPage=roots||replies;
    const r=(version==="1"||version==="2"||version==="3")&&commentPage
     ?await readComments(clean,{DB:db},url,roots?"roots":"replies",commentPage[1],version!=="3",version!=="1")
     :await publicReader.fetch(clean,{DB:db});
    if(version==="3"&&r.ok){
     const value=await r.json();
     if(commentPage)return json(await exactCommentRatings(db,value));
     return json(await downloadTrial.intoStats(env,db,value.id,await exactRatingStats(db,user,value)));
    }
    const h=new Headers(r.headers);h.set("Cache-Control","no-store");
    return new Response(r.body,{status:r.status,headers:h});
   }
   if(method==="GET"&&path===PREFIX+"me/activity"&&user.kind==="vita"){
    const [row]=await query(db,`SELECT u.display_name,
      (SELECT COUNT(*) FROM comments c JOIN apps a ON a.id=c.app_id
        WHERE c.user_id=u.id AND c.status='visible' AND a.active=1) AS comments_count,
      (SELECT COUNT(DISTINCT r.app_id) FROM ratings r JOIN apps a ON a.id=r.app_id
        WHERE r.user_id=u.id AND a.active=1) AS rated_apps_count
      FROM users u WHERE u.id=? AND u.status='active'`,user.user_id);
    return row?json(row):unauthorized();
   }
   if(method==="GET"&&path===PREFIX+"me")return json({signed_in:true,kind:user.kind,passkeys:passkeyMode,moderation:moderator(user)});
   if(method==="GET"&&path===PREFIX+"moderation/reports")return await reportQueue(db,user);
   const review=/^\/v1\/beta\/moderation\/(comments|reports)\/([^/]+)$/.exec(path);
   if(method==="POST"&&review){
    if(!moderator(user))return notFound();
    if(!await budget(db,"moderator-"+user.user_id,12))return limitResponse();
    return await moderate(request,db,user,review[1],extractId(review[2]));
   }
   if(method==="POST"&&path===PREFIX+"me/recovery-codes"&&passkeyMode)
    return await rotateVitaRecovery(request,db,user,env.BETA_PASSKEY_PEPPER);
   if(method==="GET"&&path===PREFIX+"devices")return await devices(db,user);
   if(method==="POST"&&path===PREFIX+"auth/logout")return await logout(db,user);
   const device=/^\/v1\/beta\/devices\/([^/]+)$/.exec(path);
   if(method==="DELETE"&&device)return await revokeDevice(db,user,extractId(device[1]));
   if(method!=="POST"&&method!=="PUT"&&method!=="PATCH")return notFound();
   const write=/^\/v1\/beta\/apps\/([^/]+)\/(comments|rating)$/.exec(path);
   const edit=/^\/v1\/beta\/comments\/([^/]+)(\/report)?$/.exec(path);
   const pairing=path===PREFIX+"device/approve"&&method==="POST";
   const canWrite=(write&&((write[2]==="comments"&&method==="POST")||(write[2]==="rating"&&method==="PUT")))||
    (edit&&((edit[2]&&method==="POST")||(!edit[2]&&method==="PATCH")));
   if(!pairing&&!canWrite)return notFound();
   if(!await budget(db,"user-"+user.user_id,pairing?5:12))return limitResponse();
   if(pairing)return await approve(request,db,user);
   if(write)return write[2]==="comments"?await postComment(request,db,user,extractId(write[1])):await rating(request,db,user,extractId(write[1]));
   return edit[2]?await report(request,db,user,extractId(edit[1])):await editComment(request,db,user,extractId(edit[1]));
  }catch(e){
   if(e instanceof SyntaxError||e instanceof TypeError||e instanceof URIError)return error("Invalid request",400);
   return error("Beta service unavailable",503);
  }
 }};
}
export default buildBeta();
