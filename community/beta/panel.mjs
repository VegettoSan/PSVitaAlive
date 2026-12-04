export const page=`<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PSVitaAlive private beta</title><link rel="stylesheet" href="/beta/panel.css">
<main><h1>PSVitaAlive private beta</h1><p>For invited testers. Public store downloads and comments are unchanged.</p>
<section id="signed-out"><h2>Sign in</h2><p>Your GitHub username is used as your display name in this beta. No email or repository access is requested.</p><form action="/v1/beta/auth/github/start" method="post"><button>Continue with GitHub</button></form></section>
<section id="passkey-login" hidden>
<h2>Sign in with a passkey</h2><button type="button" id="login-passkey">Sign in</button>
<details><summary>Create an invited account</summary><form id="create-passkey"><label>Invitation code <input name="invite" required maxlength="64" autocomplete="off"></label>
<label>Nickname <input name="nickname" required maxlength="24" autocomplete="nickname"></label><button>Create account</button></form></details>
<details><summary>Recover my account</summary><form id="recover-passkey"><p>Use one recovery code and a new passkey. Older passkeys, sessions, and unused recovery codes will be revoked.</p>
<label>Recovery code <input name="code" required maxlength="18" placeholder="ABCD-EFGH-JKMP" autocomplete="off" spellcheck="false"></label><button>Recover account</button></form></details>
</section>
<section id="recovery-pack" hidden><h2>Save your recovery codes</h2><p>Each code works once. Save them outside this device. They are shown only now.</p>
<ul id="recovery-codes" class="codes"></ul><button type="button" id="copy-recovery">Copy codes</button> <button type="button" id="dismiss-recovery">I saved my codes</button></section>
<section id="trusted-passkeys" hidden><h2>Trusted passkeys</h2><p>You can save more than one passkey for the same account. Adding or removing one requires a recent sign-in.</p>
<form id="add-passkey"><label>Label this passkey <input name="label" maxlength="40" placeholder="e.g. Backup phone"></label><button>Add passkey</button></form>
<ul id="passkey-list"></ul></section>
<section id="signed-in" hidden><h2>Link your Vita</h2>
<form id="pair"><label for="device">Enter the code shown on your Vita</label><input id="device" placeholder="XXXXXXXXXX" pattern="[A-Za-z2-7]{10}" maxlength="10" autocomplete="off" spellcheck="false" required><button>Approve this Vita</button></form>
<h3>Linked devices</h3><ul id="devices"></ul><button id="logout" type="button">Sign out of this browser</button></section>
<section id="beta-discussion" hidden><h2>Dragon Ball Tap Battle</h2><p>Private test comments from linked devices.</p><p id="beta-tally"></p><button id="beta-reload" type="button">Refresh comments</button><div id="beta-roots"></div></section>
<section id="moderation" hidden><h2>Moderation queue</h2><p>Private beta reports. Any action requires a reason.</p><div id="reports"></div></section>
<p id="result" role="status" aria-live="polite"></p></main><script src="/beta/panel.js" defer></script></html>`;

export const css=`*{box-sizing:border-box}[hidden]{display:none!important}body{background:#101010;color:#eee;font:1rem/1.55 system-ui,sans-serif;margin:0}main{width:min(42rem,92%);margin:7vh auto;padding:1rem 0}h1,h2{letter-spacing:-.02em}section{background:#202020;border:1px solid #505050;border-radius:.65rem;padding:1rem 1.2rem;margin:1.2rem 0}button,input{font:inherit;min-height:44px;border:1px solid #666;background:#2d2d2d;color:#fff;border-radius:.45rem;padding:.4rem .7rem}input{max-width:100%;min-width:0;text-transform:uppercase;margin:.45rem .5rem .45rem 0}button{cursor:pointer}button:hover{border-color:#63ec40}:focus-visible{outline:2px solid #63ec40;outline-offset:2px}label{display:block}li{overflow-wrap:anywhere;margin:.4rem 0}li button{margin:.45rem}.codes{display:grid;grid-template-columns:repeat(auto-fit,minmax(12ch,1fr));gap:.35rem;padding:0;list-style:none}.codes li{padding:.4rem;background:#151515;border-radius:.25rem;font:700 1rem monospace;white-space:nowrap}details{margin-top:.8rem}details form{margin:.5rem 0}#beta-roots article{margin:.7rem 0;padding:.7rem;border:1px solid #474747;border-radius:.45rem}#beta-roots p{white-space:pre-wrap;overflow-wrap:anywhere;margin:.25rem 0}#beta-roots details{margin-left:.4rem}`;

export const script=`"use strict";
const get=id=>document.getElementById(id);
const text=message=>{get("result").textContent=message;};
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
get("pair").addEventListener("submit",async ev=>{ev.preventDefault();const button=ev.currentTarget.querySelector("button");button.disabled=true;try{
 const r=await api("device/approve","POST",{user_code:get("device").value.trim().toUpperCase()});
 if(!r.ok){text(r.status===409?"This code was already used or expired. Generate another on your Vita.":"Could not approve this Vita.");return;}
 get("device").value="";text("Vita approved. Finish pairing on your console, then reload this page.");
}catch{text("Could not connect.");}finally{button.disabled=false;}});
get("logout").addEventListener("click",async()=>{try{
 if(!(await api("auth/logout","POST")).ok)throw Error();
 location.assign("/beta/");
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
});
async function verifyPasskey(flow,payload,label=""){
 const login=flow==="login";
 if(!window.PublicKeyCredential||!PublicKeyCredential.parseCreationOptionsFromJSON||!PublicKeyCredential.parseRequestOptionsFromJSON){
  text("Use an up-to-date browser on your phone or computer to sign in with a passkey.");return;
 }
 const start=await api("passkeys/"+flow+"/options","POST",payload);
 if(!start.ok)throw Error();
 const {options}=await start.json();
 const credential=login?await navigator.credentials.get({publicKey:PublicKeyCredential.parseRequestOptionsFromJSON(options)}):
  await navigator.credentials.create({publicKey:PublicKeyCredential.parseCreationOptionsFromJSON(options)});
 if(!credential||!credential.toJSON)throw Error();
 const finish=await api("passkeys/"+(login?"login":"register")+"/verify","POST",
  login?{response:credential.toJSON()}:{response:credential.toJSON(),label});
 if(!finish.ok)throw Error();
 const result=await finish.json();
 if(result.recovery_codes)showRecovery(result.recovery_codes);
 if(flow==="add")text("Passkey added to this account.");
 await Promise.all([devices(),moderation(),passkeys(),loadDiscussion()]);
}
get("login-passkey").addEventListener("click",()=>verifyPasskey("login",{}).catch(()=>text("Could not sign in with this passkey.")));
for(const [id,flow] of [["create-passkey","register"],["recover-passkey","recover"],["add-passkey","add"]]){
 get(id).addEventListener("submit",async ev=>{
  ev.preventDefault();const form=ev.currentTarget,data=Object.fromEntries(new FormData(form));
  const label=data.label;delete data.label;
  try{await verifyPasskey(flow,data,label);form.reset();}
  catch{text(flow==="add"?"Sign in again to add a passkey.":"Could not verify your invite, recovery code or passkey.");}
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
