export const page=`<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PSVitaAlive private beta</title><link rel="stylesheet" href="/beta/panel.css">
<header class="site-header"><div class="header-inner">
<img class="site-logo" src="https://vegettosan.github.io/PSVitaAlive/assets/logo/PSVitaAlive_Store_logo_text.png" alt="PSVitaAlive Store" referrerpolicy="no-referrer">
<div class="header-actions"><a id="back-to-store" href="https://vegettosan.github.io/PSVitaAlive/">Back to store</a><span class="beta-badge">Private beta</span></div></div></header>
<main><div class="intro"><p class="eyebrow">PSVitaAlive Community</p><h1>Your account</h1><p id="account-intro">Sign in or create an account to use community features on your Vita.</p></div>
<section id="signed-out"><h2>Sign in</h2><p>Your GitHub username is used as your display name in this beta. No email or repository access is requested.</p><form action="/v1/beta/auth/github/start" method="post"><button>Continue with GitHub</button></form></section>
<section id="passkey-login" hidden>
<span class="step-label">Step 1 of 2</span><h2>Create your account</h2>
<p id="account-start-info">Use the invitation sent by the beta team. Your phone or computer will ask you to save a passkey with your PIN, fingerprint or face.</p>
<form id="create-passkey"><div id="invite-fields"><label for="invite">Beta invitation <small>(the long code you received)</small></label>
<input id="invite" name="invite" required maxlength="128" autocomplete="off" autocapitalize="none" spellcheck="false" aria-describedby="invite-help" placeholder="Paste your 64-character invitation">
<p class="field-help" id="invite-help">Not the 10-character code on your Vita. You'll enter that after signing in.</p></div>
<label for="nickname">Nickname</label><input id="nickname" name="nickname" required minlength="2" maxlength="24" autocomplete="nickname" placeholder="Your public name">
<button type="submit" class="primary">Create account</button><p id="create-result" class="form-result" role="status" aria-live="polite"></p></form>
<details><summary>Already have an account?</summary><p>Use the passkey you saved when you created your account.</p><button type="button" id="login-passkey">Sign in with a passkey</button><p id="login-result" class="form-result" role="status" aria-live="polite"></p></details>
<details><summary>Recover my account</summary><form id="recover-passkey"><p>Use one recovery code and a new passkey. Older passkeys, sessions, and unused recovery codes will be revoked.</p>
<label>Recovery code <input name="code" required maxlength="18" placeholder="ABCD-EFGH-JKMP" autocomplete="off" spellcheck="false"></label><button>Recover account</button></form></details>
</section>
<section id="recovery-pack" hidden><h2>Save your recovery codes</h2><p>Each code works once. Save them outside this device. They are shown only now.</p>
<ul id="recovery-codes" class="codes"></ul><button type="button" id="copy-recovery">Copy codes</button> <button type="button" id="dismiss-recovery">I saved my codes</button></section>
<section id="signed-in" hidden><span class="step-label">Step 2 of 2</span><h2>Link your Vita</h2>
<p id="pair-instructions">On your Vita, open <strong>Account</strong>. Enter the 10-character code shown next to the QR, then tap <strong>Approve this Vita</strong>.</p>
<form id="pair"><div id="device-fields"><label for="device">Enter the code shown on your Vita</label><input id="device" placeholder="10-character Vita code" maxlength="128" autocomplete="off" autocapitalize="characters" spellcheck="false" required></div><button class="primary">Approve this Vita</button><p id="pair-result" class="form-result" role="status" aria-live="polite"></p></form>
<h3>Linked devices</h3><ul id="devices"></ul><button id="logout" type="button">Sign out of this browser</button></section>
<section id="trusted-passkeys" hidden><h2>Trusted passkeys</h2><p>You can save more than one passkey for the same account. Adding or removing one requires a recent sign-in.</p>
<form id="add-passkey"><label>Label this passkey <input name="label" maxlength="40" placeholder="e.g. Backup phone"></label><button>Add passkey</button></form>
<ul id="passkey-list"></ul></section>
<section id="beta-discussion" hidden><h2>Dragon Ball Tap Battle</h2><p>Private test comments from linked devices.</p><p id="beta-tally"></p><button id="beta-reload" type="button">Refresh comments</button><div id="beta-roots"></div></section>
<section id="moderation" hidden><h2>Moderation queue</h2><p>Private beta reports. Any action requires a reason.</p><div id="reports"></div></section>
<p id="result" role="status" aria-live="polite"></p></main><script src="/beta/panel.js" defer></script></html>`;

export const css=`:root{color-scheme:dark;--bg:#000;--surface:#373737;--border:#6e6e6e;--text:#aaa;--strong:#f3f3f3;--accent:#3bff00;--radius:12px}
*{box-sizing:border-box}[hidden]{display:none!important}
body{margin:0;background:var(--bg);color:var(--text);font:1rem/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,Helvetica,Arial,sans-serif}
.site-header{border-bottom:1px solid var(--border);background:#101010}
.header-inner{max-width:1200px;width:calc(100% - 40px);min-height:72px;margin:auto;display:flex;align-items:center;justify-content:space-between;gap:12px}
.site-logo{display:block;max-width:min(220px,56vw);height:42px;object-fit:contain}
.header-actions{display:flex;align-items:center;gap:.7rem;flex-wrap:wrap;justify-content:flex-end}.header-actions a{color:var(--strong);font-size:.88rem;white-space:nowrap}.header-actions a:hover{color:var(--accent)}
.beta-badge{font-size:.78rem;font-weight:700;color:#cfffc2;background:#15220e;border:1px solid #385b29;padding:.22rem .65rem;border-radius:999px;white-space:nowrap}
main{width:min(39rem,calc(100% - 32px));margin:2.25rem auto 4rem}
.intro{margin:0 0 1.5rem}.intro p{margin:.35rem 0}.eyebrow,.step-label{color:var(--accent);font-size:.8rem;font-weight:700;letter-spacing:.055em;text-transform:uppercase}
h1,h2,h3,strong{color:var(--strong)}h1,h2{line-height:1.2;letter-spacing:-.025em}h1{font-size:clamp(1.85rem,6vw,2.45rem);margin:.35rem 0}
section{background:#161616;border:1px solid #454545;border-radius:var(--radius);padding:clamp(1rem,4vw,1.5rem);margin:1rem 0}
#passkey-login,#signed-in{border-top:2px solid var(--accent)}#passkey-login h2,#signed-in h2{margin:.25rem 0}
button,input{font:inherit;min-height:44px;border:1px solid var(--border);background:#242424;color:var(--strong);border-radius:8px;padding:.55rem .75rem}
input{max-width:100%;min-width:0;margin:.45rem .5rem .45rem 0}input::placeholder{color:#aaa}button{cursor:pointer}button:hover{border-color:var(--accent)}
:focus-visible{outline:2px solid var(--accent);outline-offset:3px}label{display:block;color:var(--strong);font-weight:600}li{overflow-wrap:anywhere;margin:.4rem 0}li button{margin:.45rem}
.codes{display:grid;grid-template-columns:repeat(auto-fit,minmax(12ch,1fr));gap:.35rem;padding:0;list-style:none}.codes li{padding:.55rem;background:#202020;border:1px solid #4b4b4b;border-radius:8px;font:700 1rem monospace;white-space:nowrap;color:var(--strong)}
details{margin-top:.85rem}details form{margin:.5rem 0}summary{cursor:pointer;color:var(--strong)}#passkey-login details{border-top:1px solid #454545;padding-top:.8rem}
#beta-roots article{margin:.7rem 0;padding:.7rem;border:1px solid #474747;border-radius:8px}#beta-roots p{white-space:pre-wrap;overflow-wrap:anywhere;margin:.25rem 0}#beta-roots details{margin-left:.4rem}
#create-passkey input,#pair input{display:block;width:100%;margin:.25rem 0 .75rem}#invite,#device{font-family:monospace}.field-help,small{color:var(--text);font-size:.88rem}.field-help{margin:-.35rem 0 1rem}
.primary{background:var(--accent);color:#091100;border-color:var(--accent);font-weight:750;padding-inline:1rem}.primary:hover{background:#9bff80}
button:disabled{opacity:.65;cursor:wait}#result:not(:empty){padding:.65rem .8rem;border:1px solid #456938;border-radius:8px;background:#15220e;color:#d7ffcb}.form-result:not(:empty){display:block;margin:.7rem 0;color:#ffdbad}
@media(max-width:480px){.header-inner{width:calc(100% - 32px);min-height:64px}.site-logo{height:36px}main{margin-top:1.5rem}.primary{width:100%}}
`;

export const script=`"use strict";
const get=id=>document.getElementById(id);
const text=message=>{get("result").textContent=message;};
const formMessage=(id,message)=>{get(id).textContent=message;};
const isVitaCode=value=>/^[A-Z2-7]{10}$/i.test(value);
const isInvite=value=>/^[0-9a-f]{64}$/i.test(value);
// Only a fixed store origin and a validated public Title ID are accepted.
const accountQuery=new URLSearchParams(typeof location==="undefined"? "":location.search);
const storeTitle=(accountQuery.get("title_id")||"").toUpperCase();
const fromStore=accountQuery.get("from")==="store-preview";
const previewStore="https://psvitaalive-web-community-preview.juanpinzon500.workers.dev/";
const returnToApp=fromStore&&/^[A-Z0-9]{9}$/.test(storeTitle);
if(fromStore){
 get("back-to-store").href=returnToApp?previewStore+"app?title_id="+storeTitle:previewStore;
 if(returnToApp)get("back-to-store").textContent="Back to app";
}
const accountPage=fromStore?"/beta/?from=store-preview"+(returnToApp?"&title_id="+storeTitle:""):"/beta/";
const vitaFragment=typeof location==="undefined"?"":location.hash;
const matchVita=/^#vita=([A-Z2-7]{10})$/i.exec(vitaFragment);
let scannedVita=matchVita?.[1].toUpperCase()??"";
if(scannedVita){
 // Stay on the same page across the passkey prompt. Never send the fragment
 // with an HTTP request or keep a pairing code in browser history/storage.
 history.replaceState(null,"",accountPage);
 get("invite").required=false;
 get("invite-fields").hidden=true;
 get("account-intro").textContent="1. Create an account or sign in here. 2. Approve this Vita. Then return to your console.";
 get("account-start-info").textContent="New here? Choose a nickname and tap Create account. Your phone will ask you to confirm with your PIN, fingerprint or face.";
 get("device").required=false;
 get("device-fields").hidden=true;
 get("pair-instructions").textContent="Tap Approve this Vita, then return to the Account screen on your console. It will finish signing in automatically.";
}
const api=async(path,method="GET",body)=>fetch("/v1/beta/"+path,{method,credentials:"same-origin",cache:"no-store",redirect:"error",
  ...(body?{body:JSON.stringify(body),headers:{"Content-Type":"application/json"}}:{})});
async function devices(){
 const r=await api("devices");
 if(r.status===401)return;
 if(!r.ok)throw Error();
 const data=await r.json();get("signed-out").hidden=true;get("signed-in").hidden=false;
 const list=get("devices");list.replaceChildren();
 if(!data.items.length){const item=document.createElement("li");item.textContent="No linked Vita sessions.";list.append(item);}
 for(const row of data.items){
  const entry=document.createElement("li"),button=document.createElement("button");
  entry.textContent="Vita • linked "+new Date(row.created_at*1000).toLocaleString();
  button.type="button";button.textContent="Revoke";
  button.addEventListener("click",async()=>{button.disabled=true;try{
    if(!(await api("devices/"+encodeURIComponent(row.id),"DELETE")).ok)throw Error();
    await devices();text("Vita session revoked.");
  }catch{button.disabled=false;text("Could not revoke this session.");}});
  entry.append(button);list.append(entry);
 }
}
get("pair").addEventListener("submit",async ev=>{
 ev.preventDefault();const button=ev.currentTarget.querySelector("button"),device=get("device");
 const user_code=scannedVita||device.value.trim().toUpperCase(),tell=message=>formMessage("pair-result",message);
 if(!isVitaCode(user_code)){
  tell(isInvite(user_code)?"That's a beta invitation. Enter the 10-character code shown on your Vita.":"Enter the 10-character code shown on your Vita.");
  device.focus();return;
 }
 button.disabled=true;tell("Approving your Vita…");
 try{
  const r=await api("device/approve","POST",{user_code});
  if(!r.ok){tell(r.status===409?"That Vita code expired or was already used. On your Vita, choose Get a new code and scan the new QR.":"Could not approve this Vita. Check the code or sign in again.");return;}
  device.value="";if(scannedVita)button.hidden=true;scannedVita="";
  tell("Vita approved. Return to the console; it will finish linking automatically.");
 }catch{tell("Could not connect. Try again.");}finally{button.disabled=false;}
});
get("logout").addEventListener("click",async()=>{try{
 if(!(await api("auth/logout","POST")).ok)throw Error();
 location.assign(accountPage);
}catch{text("Could not sign out.");}});
async function moderation(){
 const me=await api("me");
 if(!me.ok||!(await me.json()).moderation)return;
 get("moderation").hidden=false;
 const response=await api("moderation/reports");
 if(!response.ok)throw Error();
 const {items}=await response.json(), panel=get("reports");
 panel.replaceChildren();
 if(!items.length){panel.textContent="No pending reports.";return;}
 for(const report of items){
  const item=document.createElement("section"), title=document.createElement("h3"), body=document.createElement("blockquote"), why=document.createElement("p");
  title.textContent=report.app_id;
  body.textContent=report.body;why.textContent="Reported: "+report.reason;
  const form=document.createElement("form"), label=document.createElement("label"), reason=document.createElement("input");
  reason.required=true;reason.maxLength=500;reason.name="reason";
  label.textContent="Reason for moderation";label.append(reason);form.append(label);
  const options=[report.comment_status==="hidden"?"Restore comment":"Hide comment","Resolve report","Dismiss report"];
  for(const option of options){const button=document.createElement("button");button.type="submit";button.value=option;button.textContent=option;form.append(button);}
  form.addEventListener("submit",async ev=>{
   ev.preventDefault();const option=ev.submitter?.value;if(!option)return;
   const action=option.split(" ")[0].toLowerCase(), isReport=option.endsWith("report");
   for(const button of form.querySelectorAll("button"))button.disabled=true;
   try{
    const r=await api("moderation/"+(isReport?"reports/"+report.id:"comments/"+report.comment_id),"POST",{action,reason:reason.value});
    if(!r.ok)throw Error();
    await moderation();text("Moderation action saved.");
   }catch{for(const button of form.querySelectorAll("button"))button.disabled=false;text("Could not apply the moderation action.");}
  });
  item.append(title,body,why,form);panel.append(item);
 }
}
const listOfKeys=get("passkey-list");
async function passkeys(){
 const me=await api("me");if(!me.ok||!(await me.json()).passkeys)return;
 get("passkey-login").hidden=true;get("trusted-passkeys").hidden=false;
 const response=await api("passkeys/list");if(!response.ok)throw Error();
 const {items}=await response.json();listOfKeys.replaceChildren();
 for(const item of items){
  const li=document.createElement("li"),remove=document.createElement("button");
  li.textContent=item.label;remove.type="button";remove.textContent="Remove passkey";remove.disabled=items.length<2;
  remove.addEventListener("click",async()=>{try{
   if(!(await api("passkeys/revoke","POST",{id:item.id})).ok)throw Error();
   text("Passkey removed.");await passkeys();
  }catch{text("Sign in again before removing a passkey.");}});li.append(remove);listOfKeys.append(li);
 }
}
function showRecovery(codes){
 if(!Array.isArray(codes)||codes.length!==6||!codes.every(x=>typeof x==="string"&&/^[0-9A-Z]{4}(-[0-9A-Z]{4}){2}$/.test(x)))return;
 const list=get("recovery-codes");list.replaceChildren();
 for(const code of codes){const li=document.createElement("li");li.textContent=code;list.append(li);}
 get("recovery-pack").hidden=false;
 get("recovery-pack").scrollIntoView({block:"nearest"});
}
get("copy-recovery").addEventListener("click",async()=>{try{
 await navigator.clipboard.writeText(Array.from(get("recovery-codes").children,li=>li.textContent).join(String.fromCharCode(10)));
 text("Recovery codes copied.");
}catch{text("Could not copy. Write the codes down before closing this screen.");}});
get("dismiss-recovery").addEventListener("click",()=>{
 get("recovery-codes").replaceChildren();get("recovery-pack").hidden=true;
 if(scannedVita&&!get("signed-in").hidden){get("signed-in").scrollIntoView({block:"nearest"});get("pair").querySelector("button").focus();}
});
async function verifyPasskey(flow,payload,label="",tell=text){
 const login=flow==="login", creating=flow==="register"||flow==="qr";
 const invalidAccount=creating?"That beta invitation is invalid, expired, or already used. Use the 64-character invitation sent to you.":flow==="recover"?"This recovery code could not be used. Check it and try again.":"Sign in again before adding another passkey.";
 if(flow==="register"){
  payload.invite=payload.invite.trim().toLowerCase();payload.nickname=payload.nickname.trim();
  if(isVitaCode(payload.invite)){
   tell("That is your Vita code. First create your account with the long beta invitation. Enter the Vita code in Link your Vita afterward.");
   return false;
  }
  if(!isInvite(payload.invite)){tell("Paste the 64-character beta invitation sent to you.");return false;}
  if(Array.from(payload.nickname).length<2){tell("Enter a nickname with at least 2 characters.");return false;}
 }
 if(!window.PublicKeyCredential||!PublicKeyCredential.parseCreationOptionsFromJSON||!PublicKeyCredential.parseRequestOptionsFromJSON){
  tell("This browser can't create or use a passkey here. Open this page directly in an up-to-date browser, outside the QR scanner.");return false;
 }
 if(flow==="qr"){
  payload.user_code=scannedVita;delete payload.invite;payload.nickname=payload.nickname.trim();
  if(Array.from(payload.nickname).length<2){tell("Enter a nickname with at least 2 characters.");return false;}
 }
 const start=await api("passkeys/"+flow+"/options","POST",payload);
 if(!start.ok){
  tell(flow==="qr"?(start.status===409?"New accounts are not open for this beta session. Already registered? Sign in below.":
   start.status===401?"This Vita code expired or the test slot was used. If your account already exists, sign in below.":
   "Could not start. Check your connection and try again."):
   start.status===401&&!login?invalidAccount:"Could not start. Check your connection and try again.");
  return false;
 }
 const {options}=await start.json();
 let credential;
 tell(login?"Choose your saved passkey.":"Follow your device's prompt to save your passkey.");
 try {
  credential=login?await navigator.credentials.get({publicKey:PublicKeyCredential.parseRequestOptionsFromJSON(options)}):
   await navigator.credentials.create({publicKey:PublicKeyCredential.parseCreationOptionsFromJSON(options)});
 }catch(err){
  if(err?.name==="InvalidStateError")tell("This device may already have a passkey for the account. Try Sign in with a passkey.");
  else if(login)tell(scannedVita?"No passkey was selected. New here? Choose Create account above.":"No passkey was selected. New here? Create your account first with your beta invitation.");
  else tell("No passkey was saved. Open the page directly in your browser, turn on your device's screen lock if needed, then try again.");
  return false;
 }
 if(!credential||!credential.toJSON){tell("No usable passkey was saved or selected. Try again in an up-to-date browser.");return false;}
 const finish=await api("passkeys/"+(login?"login":"register")+"/verify","POST",
  login?{response:credential.toJSON()}:{response:credential.toJSON(),label});
 if(!finish.ok){tell("The passkey was not confirmed. Try again; if you already created the account, use Sign in.");return false;}
 const result=await finish.json();
 if(result.recovery_codes)showRecovery(result.recovery_codes);
 tell("");if(flow==="add")text("Passkey added to this account.");
 await Promise.all([devices(),moderation(),passkeys(),loadDiscussion()]);
 if(creating)text(scannedVita?"Account created. Save your recovery codes, then tap Approve this Vita.":"Account created. Save your recovery codes, then enter the code from your Vita.");
 return true;
}
get("login-passkey").addEventListener("click",async ev=>{
 const button=ev.currentTarget,tell=message=>formMessage("login-result",message);
 button.disabled=true;tell("Preparing sign-in…");
 try{await verifyPasskey("login",{},"",tell);}catch{tell("Could not connect. Try again.");}finally{button.disabled=false;}
});
for(const [id,flow] of [["create-passkey","register"],["recover-passkey","recover"],["add-passkey","add"]]){
 get(id).addEventListener("submit",async ev=>{
  ev.preventDefault();const form=ev.currentTarget,data=Object.fromEntries(new FormData(form)),button=form.querySelector("button");
  const label=data.label,tell=flow==="register"?message=>formMessage("create-result",message):text;delete data.label;
  button.disabled=true;tell("Checking…");
  try{if(await verifyPasskey(flow==="register"&&scannedVita?"qr":flow,data,label,tell))form.reset();}
  catch{tell("Could not connect. Check your connection and try again.");}
  finally{button.disabled=false;}
 });
}
async function discussion(){
 const me=await api("me");if(!me.ok||!(await me.json()).passkeys)return;
 get("beta-discussion").hidden=false;
 const [roots,metrics]=await Promise.all([api("apps/dragon-ball-tap-battle/comments?limit=10"),api("apps/dragon-ball-tap-battle/stats")]);
 if(!roots.ok||!metrics.ok)throw Error();
 const [{items},stats]=await Promise.all([roots.json(),metrics.json()]);
 get("beta-tally").textContent=stats.comments_count+" comments · "+stats.ratings_count+" ratings"+(stats.average_rating===null?"":" · "+stats.average_rating+" / 5");
 const list=get("beta-roots");list.replaceChildren();
 if(!items.length){list.textContent="No private beta comments yet.";return;}
 function card(item){
  const entry=document.createElement("article"), author=document.createElement("strong"), body=document.createElement("p");
  author.textContent=item.author;body.textContent=item.body;entry.append(author,body);return entry;
 }
 for(const item of items){
  const entry=card(item);list.append(entry);
  if(!item.reply_count)continue;
  const details=document.createElement("details"),summary=document.createElement("summary"),children=document.createElement("div");
  summary.textContent="Replies to "+item.author+" ("+item.reply_count+")";
  details.append(summary,children);entry.append(details);
  let read=false;
  details.addEventListener("toggle",async()=>{
   if(!details.open||read)return;read=true;
   try{
    const r=await api("comments/"+encodeURIComponent(item.id)+"/replies?limit=10");
    if(!r.ok)throw Error();
    children.replaceChildren(...(await r.json()).items.map(card));
   }catch{children.textContent="Could not load replies.";read=false;}
  });
 }
}
const loadDiscussion=()=>discussion().catch(()=>text("Could not load private beta comments."));
get("beta-reload").addEventListener("click",loadDiscussion);
Promise.all([devices(),moderation(),passkeys(),loadDiscussion()]).catch(()=>text("Could not load this private beta."));
`;
