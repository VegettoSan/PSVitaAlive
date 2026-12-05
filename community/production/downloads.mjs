// Counts only direct VPK transfers reported by the authenticated candidate.
import {sql,batch,input,json,error,notFound,unauthorized,liveSession,sessionArgs} from "../accounts/actions.mjs";

const eventId=/^[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/;
const utcDay="(unixepoch()/86400)";
const maxPerUtcDay=2000,maxPerAccountUtcDay=40;
export async function recordDownload(request,env,db,user,app){
 if(env.ACCOUNTS_DOWNLOADS_ENABLED!=="true")return error("Download counting is closed",503);
 if(user.kind!=="vita")return unauthorized();
 const {event_id:id}=await input(request,["event_id"],1024);
 if(typeof id!=="string"||!eventId.test(id))throw new TypeError("Invalid download event");
 const guard=sessionArgs(user);
 // INSERT + read are atomic; the trigger increments only for new IDs.
 // Duplicate retries are readable even after a budget closes; no extra count.
 const [write,read]=await batch(db,[
  sql(db,`INSERT INTO accounts_download_events(event_id,app_id,user_id,utc_day)
   SELECT ?,a.id,?,${utcDay} FROM apps a JOIN app_stats s ON s.app_id=a.id
   WHERE a.id=? AND a.active=1 AND a.title_id NOT LIKE 'catalog:%' AND ${liveSession}
   AND coalesce((SELECT spent FROM accounts_download_budget WHERE utc_day=${utcDay} AND bucket='total'),0)<?
   AND coalesce((SELECT spent FROM accounts_download_budget WHERE utc_day=${utcDay} AND bucket=?),0)<?
   ON CONFLICT(event_id) DO NOTHING RETURNING event_id`,id,user.user_id,app,...guard,maxPerUtcDay,"user:"+user.user_id,maxPerAccountUtcDay),
  sql(db,`SELECT s.downloads_completed,e.app_id,e.user_id FROM apps a JOIN app_stats s ON s.app_id=a.id
   LEFT JOIN accounts_download_events e ON e.event_id=?
   WHERE a.id=? AND a.active=1 AND a.title_id NOT LIKE 'catalog:%' AND ${liveSession}`,id,app,...guard)
 ]);
 const row=read.results[0];
 if(!row)return notFound();
 if(row.user_id===null||row.app_id===null)return json({error:"Download budget reached"},429,{"Retry-After":"3600"});
 if(row.user_id!==user.user_id||row.app_id!==app)return error("Download event ID already used",409);
 return json({downloads_completed:row.downloads_completed},write.results.length===1?201:200);
}
