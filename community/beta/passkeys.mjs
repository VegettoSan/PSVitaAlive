import * as webauthn from "@simplewebauthn/server";
import {canonicalRecovery,codeDigest,recoveryCodes,validPepper} from "./recovery.mjs";

const COOKIE="__Host-psva_beta_key_challenge";
const SESSION="__Host-psva_beta_session";
const match=/^[a-f0-9]{64}$/;
const vitaCode=/^[A-Z2-7]{10}$/;
const qrAuthority=/^qr:([a-f0-9]{64}):([a-f0-9]{64})$/;
// Deliberately disabled by default; one registration per isolated trial window.
function enrollmentDeadline(env){
 const value=env.BETA_QR_SIGNUP_UNTIL;
 if(typeof value!=="string"||!/^\d{10}$/.test(value))return 0;
 const now=Math.floor(Date.now()/1000),until=Number(value);
 return until>now&&until<=now+3600?until:0;
}
const errorEnrollmentClosed=json=>json({error:"Registration is closed"},403);
const safeID=/^[A-Za-z0-9_-]{8,1024}$/;
const webTTL=8*60*60;
const to64=bytes=>btoa(String.fromCharCode(...bytes)).replace(/\+/g,"-").replace(/\//g,"_").replace(/=+$/,"");
const from64=value=>Uint8Array.from(atob(value.replace(/-/g,"+").replace(/_/g,"/")),s=>s.charCodeAt(0));

export function buildPasskeys(ctx, lib=webauthn, profile={}){
 const {prefix="/v1/beta/passkeys/",challengeCookie=COOKIE,sessionCookie=SESSION,production=false}=profile;
 const {sql,query,batch,random,digest,cookie,secureCookie,input,budget,limitResponse,json,notFound,unauthorized,identity}=ctx;
 const live= `s.revoked_at IS NULL AND s.expires_at>unixepoch() AND s.created_at>=unixepoch()-300
 AND c.kind='web' AND u.status='active' AND u.provider='passkey' AND i.enabled=1`;
 async function verifiedRecently(db,user){
  if(user?.kind!=="web")return false;
  const r=await query(db,`SELECT 1 AS ok FROM sessions s JOIN beta_session_context c USING(token_hash)
   JOIN users u ON u.id=s.user_id JOIN beta_invites i ON i.subject=u.provider_subject
   WHERE s.token_hash=? AND u.id=? AND ${live}`,user.hash,user.user_id);
  return r.length===1;
 }
 async function pending(db,kind,options,fields=[]){
  const [id="",subject="",name="",authority=""]=fields;
  const token=random();
  await batch(db,[sql(db,"DELETE FROM beta_passkey_challenges WHERE expires_at<=unixepoch()"),
   sql(db,`INSERT INTO beta_passkey_challenges(hash,challenge,kind,user_id,subject,display_name,authority_hash,expires_at)
    VALUES(?,?,?,?,?,?,?,unixepoch()+240)`,await digest(token),options.challenge,kind,id,subject,name,authority)]);
  return json({options},200,{"Set-Cookie":secureCookie(challengeCookie,token,240)});
 }
 async function take(db,request,login){
  const token=cookie(request,challengeCookie);
  if(!match.test(token))return null;
  const data=await query(db,`DELETE FROM beta_passkey_challenges WHERE hash=? AND expires_at>unixepoch()
   AND ${login?"kind='login'":"kind IN ('invite','recover','add')"} RETURNING *`,await digest(token));
  return data[0]??null;
 }
 async function registrationOptions(db,request,origin,pepper,kind,until=0){
  const rpID=new URL(origin).hostname;
  let id,subject,name,authority="";
  if(kind==="invite"||kind==="qr"||kind==="open"){
   const fields=kind==="qr"?["user_code","nickname"]:kind==="open"?["nickname"]:["invite","nickname"];
   const {invite,user_code,nickname}=await input(request,fields);
   if(typeof nickname!=="string")return unauthorized();
   name=nickname.trim();
   if([...name].length<2||[...name].length>24||/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/u.test(name))return unauthorized();
   if(kind==="qr"){
    if(!until||typeof user_code!=="string"||!vitaCode.test(user_code))return unauthorized();
    const pairing=await digest(user_code),slot=await codeDigest(pepper,"invite","psva-qr-slot:"+until);
    if(!(await query(db,`SELECT 1 FROM beta_device_challenges WHERE user_code_hash=? AND expires_at>unixepoch()
     AND approved_by IS NULL AND issued_hash IS NULL
     AND NOT EXISTS(SELECT 1 FROM beta_passkey_invites WHERE hash=?)`,pairing,slot)).length)return unauthorized();
    authority="qr:"+slot+":"+pairing;
    // Use the existing registration challenge kind, without schema changes.
    kind="invite";
   }else if(kind==="open"){
    if(!production)return notFound();
    // A single short-lived server-side enrollment grant uses the same atomic
    // claim flow as a provisioned invitation, without asking for an invite code.
    authority=await codeDigest(pepper,"invite",random());
    await batch(db,[
     sql(db,"DELETE FROM beta_passkey_invites WHERE expires_at<=unixepoch() AND redeemed_by IS NULL"),
     sql(db,"INSERT INTO beta_passkey_invites(hash,expires_at) VALUES(?,unixepoch()+240)",authority)
    ]);
    kind="invite";
   }else{
    if(typeof invite!=="string"||!match.test(invite))return unauthorized();
    authority=await codeDigest(pepper,"invite",invite);
    if(!(await query(db,"SELECT 1 AS ok FROM beta_passkey_invites WHERE hash=? AND expires_at>unixepoch() AND redeemed_by IS NULL",authority)).length)return unauthorized();
   }
   id=crypto.randomUUID();subject=crypto.randomUUID();
  }else if(kind==="recover"){
   const {code}=await input(request,["code"]);const parsed=canonicalRecovery(code);
   if(!parsed)return unauthorized();
   authority=await codeDigest(pepper,"recovery",parsed);
   const [who]=await query(db,`SELECT u.id,u.provider_subject,u.display_name FROM beta_passkey_recovery r
    JOIN users u ON u.id=r.user_id JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
    WHERE r.hash=? AND r.used_at IS NULL AND r.revoked_at IS NULL AND u.status='active' AND u.provider='passkey'`,authority);
   if(!who)return unauthorized();
   id=who.id;subject=who.provider_subject;name=who.display_name;
  }else{
   const user=await identity(request,db,origin,"passkey");
   if(!await verifiedRecently(db,user))return unauthorized();
   const [who]=await query(db,"SELECT id,provider_subject,display_name FROM users WHERE id=?",user.user_id);
   id=who.id;subject=who.provider_subject;name=who.display_name;
  }
  const keys=await query(db,"SELECT id FROM beta_passkey_credentials WHERE user_id=? AND revoked_at IS NULL LIMIT 8",id);
  if(kind==="add"&&keys.length>=8)return json({error:"Remove an unused passkey before adding another"},409);
  const options=await lib.generateRegistrationOptions({rpName:"PSVitaAlive",rpID,userID:new TextEncoder().encode(subject),
   userName:name,userDisplayName:name,attestationType:"none",timeout:60000,excludeCredentials:keys,
   authenticatorSelection:{residentKey:"required",userVerification:"required"}});
  return pending(db,kind,options,[id,subject,name,authority]);
 }
 async function registrationVerify(db,request,origin,pepper,until=0,allowSignup=false){
  const {response,label}=await input(request,["response","label"],32768);
  if(typeof label!=="string"||[...label].length>40||/[\u0000-\u001f\u007f]/.test(label))return unauthorized();
  const c=await take(db,request,false);
  if(!c||(production&&c.kind==="invite"&&!allowSignup))return unauthorized();
  const user=c.kind==="add"?await identity(request,db,origin,"passkey"):null;
  if(c.kind==="add"&&(user?.user_id!==c.user_id||!await verifiedRecently(db,user)))return unauthorized();
  let verified;
  try{verified=await lib.verifyRegistrationResponse({response,expectedChallenge:c.challenge,expectedOrigin:origin,
   expectedRPID:new URL(origin).hostname,requireUserVerification:true});}catch{return unauthorized();}
  if(!verified.verified||!verified.registrationInfo?.credential)return unauthorized();
  const cred=verified.registrationInfo.credential;
  const labelValue=label.trim()||"Passkey";
  if(c.kind==="add"){
   const r=await query(db,`INSERT INTO beta_passkey_credentials(id,user_id,public_key,counter,label)
    SELECT ?,?,?,?,? WHERE (SELECT count(*) FROM beta_passkey_credentials WHERE user_id=? AND revoked_at IS NULL)<8
    AND EXISTS(SELECT 1 FROM sessions s JOIN beta_session_context c USING(token_hash)
    JOIN users u ON u.id=s.user_id JOIN beta_invites i ON i.subject=u.provider_subject
    WHERE s.token_hash=? AND u.id=? AND ${live}) RETURNING id`,cred.id,c.user_id,to64(cred.publicKey),cred.counter,
    labelValue,c.user_id,user.hash,c.user_id);
   return r.length?json({added:true}):unauthorized();
  }
  const claim=random(),token=random(),sessionHash=await digest(token),codes=recoveryCodes();
  const digests=await Promise.all(codes.map(x=>codeDigest(pepper,"recovery",canonicalRecovery(x))));
  const isNew=c.kind==="invite", qr=isNew?qrAuthority.exec(c.authority_hash):null;
  if(qr&&(!until||qr[1]!==await codeDigest(pepper,"invite","psva-qr-slot:"+until)))return unauthorized();
  const authority=qr?qr[1]:c.authority_hash, bind=[authority,claim];
  const guard=isNew?"EXISTS(SELECT 1 FROM beta_passkey_invites WHERE hash=? AND claim=?)":
   "EXISTS(SELECT 1 FROM beta_passkey_recovery WHERE hash=? AND claim=?)";
  const id=c.user_id;
  const stmts=isNew?[
   sql(db,`UPDATE beta_passkey_invites SET claim=?,redeemed_at=unixepoch()
    WHERE hash=? AND expires_at>unixepoch() AND claim IS NULL AND redeemed_by IS NULL RETURNING hash`,claim,authority),
   sql(db,`INSERT INTO users(id,provider,provider_subject,display_name) SELECT ?,'passkey',?,? WHERE ${guard}`,id,c.subject,c.display_name,...bind),
   sql(db,`INSERT INTO beta_invites(subject) SELECT ? WHERE ${guard}`,c.subject,...bind),
   sql(db,`UPDATE beta_passkey_invites SET redeemed_by=? WHERE hash=? AND claim=?`,id,...bind)
  ]:[
   sql(db,`UPDATE beta_passkey_recovery SET claim=?,used_at=unixepoch()
    WHERE hash=? AND user_id=? AND used_at IS NULL AND revoked_at IS NULL AND EXISTS(
     SELECT 1 FROM users u JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
     WHERE u.id=beta_passkey_recovery.user_id AND u.status='active' AND u.provider='passkey') RETURNING hash`,claim,c.authority_hash,id),
   sql(db,`UPDATE sessions SET revoked_at=unixepoch() WHERE user_id=? AND revoked_at IS NULL AND ${guard}`,id,...bind),
   sql(db,`UPDATE beta_passkey_credentials SET revoked_at=unixepoch() WHERE user_id=? AND revoked_at IS NULL AND ${guard}`,id,...bind),
   sql(db,`UPDATE beta_passkey_recovery SET revoked_at=unixepoch() WHERE user_id=? AND revoked_at IS NULL AND ${guard}`,id,...bind)
  ];
  if(qr)stmts.unshift(sql(db,`INSERT OR IGNORE INTO beta_passkey_invites(hash,expires_at)
   SELECT ?,? WHERE ?>unixepoch() AND EXISTS(SELECT 1 FROM beta_device_challenges
    WHERE user_code_hash=? AND expires_at>unixepoch() AND approved_by IS NULL AND issued_hash IS NULL)`,
   authority,until,until,qr[2]));
  stmts.push(sql(db,`INSERT INTO beta_passkey_credentials(id,user_id,public_key,counter,label) SELECT ?,?,?,?,? WHERE ${guard}`,
    cred.id,id,to64(cred.publicKey),cred.counter,labelValue,...bind));
  for(const hash of digests)stmts.push(sql(db,`INSERT INTO beta_passkey_recovery(hash,user_id) SELECT ?,? WHERE ${guard}`,hash,id,...bind));
  stmts.push(sql(db,`INSERT INTO sessions(token_hash,user_id,expires_at) SELECT ?,?,unixepoch()+? WHERE ${guard}`,sessionHash,id,webTTL,...bind));
  stmts.push(sql(db,"INSERT INTO beta_session_context(token_hash,kind,public_id) SELECT token_hash,'web',? FROM sessions WHERE token_hash=?",crypto.randomUUID(),sessionHash));
  stmts.push(sql(db,"INSERT INTO beta_passkey_session(token_hash,credential_id) SELECT token_hash,? FROM sessions WHERE token_hash=?",cred.id,sessionHash));
  const written=await batch(db,stmts);
  if(written[qr?1:0].results.length!==1)return unauthorized();
  return json({signed_in:true,recovery_codes:codes},201,{"Set-Cookie":secureCookie(sessionCookie,token,webTTL)});
 }
 async function loginVerify(db,request,origin){
  const {response}=await input(request,["response"],32768);
  const c=await take(db,request,true);
  if(!c||!response||typeof response.id!=="string"||!safeID.test(response.id))return unauthorized();
  const [stored]=await query(db,`SELECT k.*,u.provider_subject FROM beta_passkey_credentials k
   JOIN users u ON u.id=k.user_id AND u.status='active' AND u.provider='passkey'
   JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
   WHERE k.id=? AND k.revoked_at IS NULL`,response.id);
  if(!stored||response.response?.userHandle!==to64(new TextEncoder().encode(stored.provider_subject)))return unauthorized();
  let verified;
  try{verified=await lib.verifyAuthenticationResponse({response,expectedChallenge:c.challenge,expectedOrigin:origin,
   expectedRPID:new URL(origin).hostname,requireUserVerification:true,
   credential:{id:stored.id,publicKey:from64(stored.public_key),counter:stored.counter}});}catch{return unauthorized();}
  if(!verified.verified)return unauthorized();
  const token=random(),hash=await digest(token);
  const r=await batch(db,[
   sql(db,`UPDATE beta_passkey_credentials SET counter=?,auth_mark=? WHERE id=? AND counter=? AND revoked_at IS NULL
     AND EXISTS(SELECT 1 FROM users u JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
      WHERE u.id=beta_passkey_credentials.user_id AND u.status='active' AND u.provider='passkey') RETURNING id`,verified.authenticationInfo.newCounter,hash,stored.id,stored.counter),
   sql(db,`INSERT INTO sessions(token_hash,user_id,expires_at) SELECT ?,k.user_id,unixepoch()+?
    FROM beta_passkey_credentials k JOIN users u ON u.id=k.user_id AND u.status='active'
    JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
    WHERE k.id=? AND k.revoked_at IS NULL AND k.auth_mark=?`,hash,webTTL,stored.id,hash),
   sql(db,"INSERT INTO beta_session_context(token_hash,kind,public_id) SELECT token_hash,'web',? FROM sessions WHERE token_hash=?",crypto.randomUUID(),hash),
   sql(db,"INSERT INTO beta_passkey_session(token_hash,credential_id) SELECT token_hash,? FROM sessions WHERE token_hash=?",stored.id,hash)
  ]);
  if(r[0].results.length!==1||r[1].meta?.changes===0)return unauthorized();
  return json({signed_in:true},200,{"Set-Cookie":secureCookie(sessionCookie,token,webTTL)});
 }
 return async function dispatch(request,env,db,origin){
  const url=new URL(request.url), path=url.pathname;
  if(!path.startsWith(prefix))return null;
  const name=path.slice(prefix.length),pepper=production?env.ACCOUNTS_PASSKEY_PEPPER:env.BETA_PASSKEY_PEPPER;
  if((!production&&env.BETA_AUTH_MODE!=="passkey")||!validPepper(pepper)||url.search)return notFound();
  const allowSignup=production&&env.ACCOUNTS_ENROLLMENT_OPEN==="true";
  if(request.method==="GET"&&name==="list"){
   const user=await identity(request,db,origin,"passkey");if(user?.kind!=="web")return unauthorized();
   return json({items:await query(db,"SELECT id,label,created_at FROM beta_passkey_credentials WHERE user_id=? AND revoked_at IS NULL ORDER BY created_at,id LIMIT 8",user.user_id)});
  }
  if(request.method!=="POST"||request.headers.get("Origin")!==origin||request.headers.has("Authorization"))return notFound();
  if(!["register/options","qr/options","recover/options","add/options","register/verify","login/options","login/verify","revoke"].includes(name))return notFound();
  if(production&&name==="qr/options")return notFound();
  if(production&&name==="register/options"&&!allowSignup)return errorEnrollmentClosed(json);
  if(!await budget(db,"passkey-"+name,production&&name==="register/options"?5:30))return limitResponse();
  if(name==="qr/options"){
   const until=enrollmentDeadline(env);
   if(!until)return json({error:"Registration from Vita QR is not open for this test"},409);
   return registrationOptions(db,request,origin,pepper,"qr",until);
  }
  if(name==="register/options")return registrationOptions(db,request,origin,pepper,production?"open":"invite");
  if(name==="recover/options")return registrationOptions(db,request,origin,pepper,"recover");
  if(name==="add/options")return registrationOptions(db,request,origin,pepper,"add");
  if(name==="register/verify")return registrationVerify(db,request,origin,pepper,production?0:enrollmentDeadline(env),allowSignup);
  if(name==="login/options"){
   const options=await lib.generateAuthenticationOptions({rpID:new URL(origin).hostname,userVerification:"required",timeout:60000});
   return pending(db,"login",options);
  }
  if(name==="login/verify")return loginVerify(db,request,origin);
  if(name==="revoke"){
   const {id}=await input(request,["id"]);
   if(typeof id!=="string"||!safeID.test(id))return unauthorized();
   const user=await identity(request,db,origin,"passkey");
   if(!await verifiedRecently(db,user))return unauthorized();
   const mark=random();
   const r=await batch(db,[
    sql(db,`UPDATE beta_passkey_credentials SET revoked_at=unixepoch(),auth_mark=?
     WHERE id=? AND user_id=? AND revoked_at IS NULL AND (SELECT count(*) FROM beta_passkey_credentials WHERE user_id=? AND revoked_at IS NULL)>1
     AND EXISTS(SELECT 1 FROM sessions s JOIN beta_session_context c USING(token_hash)
       JOIN users u ON u.id=s.user_id JOIN beta_invites i ON i.subject=u.provider_subject WHERE s.token_hash=? AND u.id=? AND ${live})
     RETURNING id`,mark,id,user.user_id,user.user_id,user.hash,user.user_id),
    sql(db,`UPDATE sessions SET revoked_at=unixepoch() WHERE revoked_at IS NULL AND token_hash IN(
     SELECT s.token_hash FROM beta_passkey_session s JOIN beta_passkey_credentials k ON k.id=s.credential_id
     WHERE k.id=? AND k.user_id=? AND k.auth_mark=? AND k.revoked_at IS NOT NULL)`,id,user.user_id,mark)
   ]);
   return r[0].results.length?json({revoked:true}):json({error:"Keep at least one passkey"},409);
  }
  return notFound();
 };
}
