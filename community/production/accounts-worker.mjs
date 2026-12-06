// Production candidate only. This entry neither imports the beta Worker nor
// forwards to the public worker's router. Every namespace is origin-bound.
import {
 headers,json,error,notFound,unauthorized,random,digest,sql,query,batch,cookie,secureCookie,input,extractId,
 identity,budget,limitResponse,deviceStart,deviceExchange,approve,devices,revokeDevice,logout,
 postComment,editComment,rating,exactRatingStats,exactCommentRatings,report,moderator,reportQueue,moderate,rotateVitaRecovery
} from "../accounts/actions.mjs";
import {readComments} from "../src/worker.js";
import {buildPasskeys} from "../beta/passkeys.mjs";
import {validPepper} from "../beta/recovery.mjs";
import {recordDownload} from "./downloads.mjs";
import {buildStickerValidator} from "./stickers.mjs";
import {catalogRankingPair,catalogRankings} from "./catalog-rankings.mjs";
import {page,script,css} from "./accounts-panel.mjs";

export const ORIGIN="https://accounts.vegettosandev.com";
export const PREFIX="/v1/accounts/";
const SITE="/account/";
const COOKIE="__Host-psva_session";
const challengeCookie="__Host-psva_key_challenge";
const STORE="https://vegettosan.github.io";
const ASSETS={
 [SITE]:[page,"text/html; charset=utf-8"],
 [SITE+"app.js"]:[script,"text/javascript; charset=utf-8"],
 [SITE+"app.css"]:[css,"text/css; charset=utf-8"]
};
const pathId=raw=>{
 const id=extractId(raw);
 if(id!==raw||!/^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/.test(id))throw new TypeError("Invalid id");
 return id;
};
const identify=(request,db,origin=ORIGIN)=>identity(request,db,origin,"passkey",COOKIE);
const reads=/^apps\/([^/]+)\/(stats|comments)$|^comments\/([^/]+)\/replies$/;
const downloads=/^apps\/([^/]+)\/download-events$/;
const writes=/^apps\/([^/]+)\/(comments|rating)$/;
const edits=/^comments\/([^/]+)(\/report)?$/;
const audits=/^moderation\/(comments|reports)\/([^/]+)$/;
async function readAppFacts(db,app){
 const [value]=await query(db,`SELECT a.id,s.downloads_completed,s.web_download_clicks,s.download_requests,
  s.update_downloads,s.game_data_downloads,s.installations_completed,s.comments_count,s.updated_at
  FROM apps a JOIN app_stats s ON s.app_id=a.id WHERE a.id=? AND a.active=1`,app);
 return value;
}
async function mutationReceipt(db,user,app,result,comment){
 if(!result.ok)return result;
 // A failed optional read must not turn a committed write into a failed one.
 try {
  const value=await readAppFacts(db,app);
  if(!value)return result;
  const extra=comment?{comments_count:value.comments_count}:await exactRatingStats(db,user,value);
  return json({...await result.clone().json(),...extra},result.status);
 }catch{return result;}
}
const RANKING_TTL=180,RANKING_LEASE_MS=2000;
const rankingHeaders=seconds=>({...headers,"Cache-Control":"public, max-age="+seconds,
 "Content-Type":"text/plain; charset=utf-8"});
const rankingDelay=ms=>new Promise(resolve=>setTimeout(resolve,ms));

function readable(request,response){
 if(request.headers.get("Origin")!==STORE)return response;
 // No Access-Control-Allow-Credentials: store-origin reads are anonymous.
 const h=new Headers(response.headers);
 h.set("Access-Control-Allow-Origin",STORE);
 h.append("Vary","Origin");
 return new Response(response.body,{status:response.status,headers:h});
}
export function buildAccounts({passkeyLibrary,validateSticker=buildStickerValidator(),rankingCache=globalThis.caches?.default}={}){
 const rankingStates=new WeakMap();
 const passkeys=buildPasskeys({sql,query,batch,random,digest,cookie,secureCookie,input,budget,limitResponse,json,
  notFound,unauthorized,identity:identify},passkeyLibrary,{production:true,prefix:PREFIX+"passkeys/",challengeCookie,sessionCookie:COOKIE});
 return {async fetch(request,env,ctx){
  const url=new URL(request.url),method=request.method,path=url.pathname,db=env?.ACCOUNTS_DB;
  // Refuse legacy/public bindings rather than accidentally serving data from them.
  if(url.origin!==ORIGIN||env?.ACCOUNTS_ENABLED!=="true"||env.DB||env.BETA_DB||!db||
     !validPepper(env.ACCOUNTS_PASSKEY_PEPPER)||url.search.length>2048)return notFound();
  const asset=Object.hasOwn(ASSETS,path)?ASSETS[path]:null;
  const suffix=path.startsWith(PREFIX)?path.slice(PREFIX.length):"";
  const routes=reads.exec(suffix), write=writes.exec(suffix), download=downloads.exec(suffix), edit=edits.exec(suffix), audit=audits.exec(suffix);
  const targetQuery=/^(?:|\?title_id=[A-Z0-9]{9}(?:&app_id=[A-Za-z0-9][A-Za-z0-9._-]{0,127})?|\?app_id=[A-Za-z0-9][A-Za-z0-9._-]{0,127})$/;
  const safeQuery=path===SITE?targetQuery.test(url.search):
   routes&&(routes[2]==="comments"||routes[3])||
   (suffix==="catalog-rankings"&&method==="GET"&&url.search==="?v=2")||!url.search;
  if(!safeQuery)return notFound();
  // Do not check D1 for unknown paths, including every historical trial route.
  if(!asset&&!routes&&!write&&!download&&!edit&&!audit&&
   !["health","catalog-rankings","me","me/activity","device/start","device/exchange","device/approve","devices","auth/logout",
     "me/recovery-codes","moderation/reports"].includes(suffix)&&!/^devices\/[^/]+$/.test(suffix)&&!suffix.startsWith("passkeys/"))return notFound();
  try {
   const marker=await query(db,"SELECT purpose FROM accounts_scope WHERE singleton=1");
   if(marker.length!==1||marker[0].purpose!=="production-accounts-v1")return notFound();
   const enroll=env.ACCOUNTS_ENROLLMENT_OPEN==="true",writeOpen=env.ACCOUNTS_WRITES_OPEN==="true";
   const stickersOpen=env.ACCOUNTS_STICKERS_ENABLED==="true";
   if(asset&&method==="GET"){
    const [body,type]=asset;
    const document=path!==SITE?body:(enroll?body.replace('id="enroll" hidden','id="enroll"'):body)
     .replace('data-compose="off"',writeOpen&&url.searchParams.has("app_id")?'data-compose="on"':'data-compose="off"');
    return new Response(document,{headers:{
     ...headers,"Content-Type":type,"X-Robots-Tag":"noindex, nofollow",
     "Content-Security-Policy":"default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"
    }});
   }
   if(suffix==="health"&&method==="GET")return json({service:"PSVitaAlive Accounts",protocol:1});
   if(suffix==="catalog-rankings"&&method==="GET"){
    const origin=request.headers.get("Origin");
    if(origin&&origin!==ORIGIN&&origin!==STORE)return notFound();
    // This public cache key never includes account state.
    if(request.headers.has("Authorization")||request.headers.has("Cookie"))return notFound();
    // Share only the two public, credential-free aggregate bodies. Rebuild
    // CORS for the actual caller, not the caller that populated this cache.
    const version=url.search?2:1;
    const keyFor=v=>new Request(ORIGIN+PREFIX+"__catalog-cache-r4/v"+v);
    const key=rankingCache?keyFor(version):null;
    if(key){
     try {
      const hit=await rankingCache.match(key);
      if(hit?.ok)return readable(request,hit);
     }catch{} // Cache outages fall back to the existing database route.
    }
    let state,lease;
    if(key){
     state=rankingStates.get(db);
     if(!state)rankingStates.set(db,state={bodies:[],expires:0,until:0,token:null});
     // Share plain aggregates only, never a Promise or Response from a
     // different request. A stalled leader must not block other invocations.
     for(const delay of [20,40,80,120,200,320,0]){
      const now=Date.now();
      if(state.expires>now&&state.bodies[version-1]!=null)return readable(request,new Response(state.bodies[version-1],{
       headers:rankingHeaders(Math.ceil((state.expires-now)/1000))
      }));
      if(state.until<=now){
       lease=Symbol();state.token=lease;state.until=now+RANKING_LEASE_MS;break;
      }
      if(delay)await rankingDelay(delay);
     }
    }
    try {
     const bodies=key?await catalogRankingPair(db,query):[];
     // Preserve the independent legacy limit and error handling.
     const body=bodies[version-1]??await catalogRankings(db,query,version);
     const response=new Response(body,{headers:rankingHeaders(RANKING_TTL)});
     if(state&&lease&&state.token===lease){
      bodies[version-1]=body;
      state.bodies=bodies;state.expires=Date.now()+RANKING_TTL*1000;
      const cacheWrite=Promise.allSettled(bodies.map((item,i)=>item==null?null:
       Promise.resolve().then(()=>rankingCache.put(keyFor(i+1),new Response(item,{headers:rankingHeaders(RANKING_TTL)})))));
      if(ctx?.waitUntil)ctx.waitUntil(cacheWrite);else await cacheWrite;
     }
     return readable(request,response);
    }finally{
     if(state&&lease&&state.token===lease){state.token=null;state.until=0;}
    }
   }
   if(suffix.startsWith("passkeys/"))return await passkeys(request,env,db,ORIGIN);
   if(suffix==="device/start"&&method==="POST")return await deviceStart(request,db,SITE);
   if(suffix==="device/exchange"&&method==="POST")return await deviceExchange(request,db,"passkey");
   // Only same-origin web and authenticated native clients can receive my_rating.
   if(routes&&method==="GET"){
    const remote=request.headers.has("Origin")&&request.headers.get("Origin")!==ORIGIN;
    if(remote&&request.headers.get("Origin")!==STORE)return notFound();
    if(remote&&(request.headers.has("Authorization")||request.headers.has("Cookie")))return notFound();
    const user=remote?null:await identify(request,db);
    if(!user&&(request.headers.has("Authorization")||cookie(request,COOKIE)))return unauthorized();
    if(routes[2]==="stats"){
     const value=await readAppFacts(db,pathId(routes[1]));
     if(!value)return readable(request,notFound());
     const stats=await exactRatingStats(db,user,value);
     if(!user)delete stats.my_rating;
     return readable(request,json(stats));
    }
    const raw=routes[3]??routes[1];
    pathId(raw);
    const stickerOptIn=url.searchParams.getAll("stickers"),view=url.searchParams.getAll("view"),
     total=url.searchParams.getAll("total"),cursor=url.searchParams.getAll("cursor");
    if(stickerOptIn.length&&(stickerOptIn.length!==1||stickerOptIn[0]!=="1"))return error("Invalid stickers flag",400);
    if(view.length&&(view.length!==1||view[0]!=="compact"))return error("Invalid comment view",400);
    if(total.length&&(total.length!==1||total[0]!=="omit"||cursor.length!==1||!cursor[0]||view.length))
     return error("Invalid comment total option",400);
    const compact=view.length===1;
    const readURL=new URL(url);
    for(const option of ["stickers","view","total"])readURL.searchParams.delete(option);
    const result=await readComments(request,{DB:db},readURL,routes[3]?"replies":"roots",raw,false,
     !compact&&!total.length,stickersOpen&&stickerOptIn.length===1);
    // Cache policy, pagination, visibility and reply counts do not change.
    if(!result.ok)return readable(request,result);
    const page=await result.json();
    return readable(request,json(compact?page:await exactCommentRatings(db,page)));
   }
   // Separate content gate: closing comments/votes must not trap sessions or
   // prevent a user from revoking a lost device.
   const canWrite=write&&((write[2]==="comments"&&method==="POST")||(write[2]==="rating"&&method==="PUT"))||
    edit&&((edit[2]&&method==="POST")||(!edit[2]&&method==="PATCH"));
   if(canWrite&&!writeOpen)return error("Community writes are closed",503);
   if(download&&method==="POST"&&env.ACCOUNTS_DOWNLOADS_ENABLED!=="true")return error("Download counting is closed",503);
   const user=await identify(request,db);
   if(!user)return unauthorized();
   if(download&&method==="POST")return await recordDownload(request,env,db,user,pathId(download[1]));
   if(suffix==="me"&&method==="GET")return json({signed_in:true,kind:user.kind,passkeys:true,moderation:moderator(user)});
   if(suffix==="me/activity"&&method==="GET"&&user.kind==="vita"){
    const [row]=await query(db,`SELECT u.display_name,
     (SELECT COUNT(*) FROM comments c JOIN apps a ON a.id=c.app_id
       WHERE c.user_id=u.id AND c.status='visible' AND a.active=1) AS comments_count,
     (SELECT COUNT(DISTINCT r.app_id) FROM ratings r JOIN apps a ON a.id=r.app_id
       WHERE r.user_id=u.id AND a.active=1) AS rated_apps_count
     FROM users u WHERE u.id=? AND u.status='active'`,user.user_id);
    return row?json(row):unauthorized();
   }
   if(suffix==="me/recovery-codes"&&method==="POST")return await rotateVitaRecovery(request,db,user,env.ACCOUNTS_PASSKEY_PEPPER);
   if(suffix==="devices"&&method==="GET")return await devices(db,user);
   if(suffix==="auth/logout"&&method==="POST")return await logout(db,user,COOKIE);
   if(suffix.startsWith("devices/")&&method==="DELETE")return await revokeDevice(db,user,pathId(suffix.slice("devices/".length)));
   if(suffix==="device/approve"&&method==="POST"){
    if(!await budget(db,"pair-"+user.user_id,5))return limitResponse();
    return await approve(request,db,user);
   }
   if(suffix==="moderation/reports"&&method==="GET")return await reportQueue(db,user);
   if(audit&&method==="POST"){
    if(!moderator(user))return notFound();
    if(!await budget(db,"moderator-"+user.user_id,12))return limitResponse();
    return await moderate(request,db,user,audit[1],pathId(audit[2]));
   }
   if(!canWrite)return notFound();
   if(!await budget(db,"user-"+user.user_id,12))return limitResponse();
   if(write){
    const app=pathId(write[1]);
    const comment=write[2]==="comments";
    const result=comment?await postComment(request,db,user,app,"comment-",stickersOpen?validateSticker:null):
     await rating(request,db,user,app,true);
    return user.kind==="vita"&&request.headers.get("X-PSVA-Mutation-Stats")==="1"?
     await mutationReceipt(db,user,app,result,comment):result;
   }
   return edit[2]?await report(request,db,user,pathId(edit[1])):await editComment(request,db,user,pathId(edit[1]));
  }catch(e){
   return e instanceof SyntaxError||e instanceof TypeError||e instanceof URIError?
    error("Invalid request",400):error("Accounts service unavailable",503);
  }
 }};
}
export default buildAccounts();
