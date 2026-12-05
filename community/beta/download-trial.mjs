const trialPath="/v1/beta/download-trial";
const app="dragon-ball-tap-battle";
const uuid=/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/;

export function buildDownloadTrial({query,sql,batch,input,budget,limitResponse,json,notFound,unauthorized,
  liveSession,sessionArgs}){
 const enabled=env=>env.BETA_NATIVE_DOWNLOAD_TRIAL==="true"&&env.BETA_AUTH_MODE==="passkey";
 const count=async db=>{
  const [row]=await query(db,"SELECT COUNT(*) AS downloads_completed FROM beta_vita_download_trial");
  if(!Number.isSafeInteger(row?.downloads_completed)||row.downloads_completed<0)throw Error("Trial unavailable");
  return row.downloads_completed;
 };
 return {
  path:trialPath,
  async write(request,env,db,user){
   if(!enabled(env)||request.method!=="POST")return notFound();
   if(user.kind!=="vita")return unauthorized();
   const {event_id}=await input(request,["event_id"],128);
   if(typeof event_id!=="string"||!uuid.test(event_id))throw new TypeError("Invalid trial event");
   if(!await budget(db,"download-trial-"+user.user_id,8))return limitResponse();
   const [add,view]=await batch(db,[
    sql(db,`INSERT INTO beta_vita_download_trial(event_id)
     SELECT ? WHERE ${liveSession} AND
      (SELECT COUNT(*) FROM beta_vita_download_trial WHERE created_at>=unixepoch('now','start of day'))<32
     ON CONFLICT(event_id) DO NOTHING RETURNING event_id`,event_id,...sessionArgs(user)),
    sql(db,`SELECT EXISTS(SELECT 1 FROM beta_vita_download_trial WHERE event_id=?) AS seen,
      (SELECT COUNT(*) FROM beta_vita_download_trial) AS downloads_completed
     WHERE ${liveSession}`,event_id,...sessionArgs(user))
   ]);
   const row=view.results[0];
   if(!row)return unauthorized();
   if(!row.seen)return limitResponse();
   return json({synthetic_test:true,downloads_completed:row.downloads_completed},add.results.length?201:200);
  },
  async intoStats(env,db,id,value){
   if(!enabled(env)||id!==app)return value;
   return {...value,downloads_completed:await count(db)};
  }
 };
}
