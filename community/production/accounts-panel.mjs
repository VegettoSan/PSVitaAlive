export const page=`<!doctype html>
<html lang="en">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Account · PSVitaAlive</title><link rel="stylesheet" href="/account/app.css">
<script src="/account/app.js" defer></script></head>
<body><header><div><a id="back" href="https://vegettosan.github.io/PSVitaAlive/">← Back to PSVitaAlive</a>
<span>PSVitaAlive</span></div></header>
<main><h1>Your account</h1><p id="intro">Use a passkey to sign in. No email address or password is needed.</p>
<section id="signed-out">
<h2>Sign in</h2><button type="button" id="login" class="primary">Sign in with a passkey</button>
<form id="enroll" hidden><h3>Create an account</h3><label>Public nickname
<input name="nickname" required minlength="2" maxlength="24" autocomplete="nickname"></label>
<button>Create account</button></form>
<details><summary>Recover your account</summary>
<form id="recover"><p>Recovering the account replaces your passkeys, signs out linked devices, and generates a new set of recovery codes.</p>
<label>Recovery code <input name="code" required maxlength="18" placeholder="ABCD-EFGH-JKMP" autocomplete="off" spellcheck="false"></label>
<button>Recover account</button></form></details>
</section>
<section id="codes" hidden><h2>Save your recovery codes</h2>
<p>Each code works once. Save them somewhere safe outside this browser.</p>
<ul id="code-list"></ul><button type="button" id="dismiss-codes">I saved my codes</button></section>
<section id="signed-in" hidden><h2>Link a Vita</h2><p id="device-info">Enter the code shown under Account on your console.</p>
<form id="pair"><label id="manual">Vita code <input name="code" required maxlength="10" autocomplete="off" autocapitalize="characters" spellcheck="false"></label>
<button class="primary">Approve this Vita</button></form>
<h3>Linked devices</h3><ul id="devices"></ul>
<h3>Passkeys</h3><ul id="keys"></ul>
<form id="add"><label>Passkey label <input name="label" maxlength="40" placeholder="e.g. Backup phone"></label>
<button>Add passkey</button></form><button type="button" id="logout">Sign out of this browser</button></section>
<section id="contribute" data-compose="off" hidden><h2>Join the discussion</h2>
<p id="app-label"></p>
<form id="comment-form"><label>Write a comment
<textarea name="text" rows="4" required minlength="2" maxlength="1000"></textarea></label>
<button class="primary">Post comment</button></form>
<form id="rating-form"><label>Rate this app <select name="score" required>
<option value="">Choose your rating</option><option>0.5</option><option>1</option><option>1.5</option><option>2</option><option>2.5</option>
<option>3</option><option>3.5</option><option>4</option><option>4.5</option><option>5</option></select></label>
<button class="primary">Save rating</button></form>
</section>
<section id="moderation" hidden><h2>Reports</h2><p>Moderation requires a reason. Actions are recorded.</p><div id="reports"></div></section>
<p id="feedback" role="status" aria-live="polite"></p></main></body></html>`;
export const css=`
:root{color-scheme:dark;--dark:#11151b;--line:#36414c;--fg:#eef1f5;--accent:#8fe86d}
*{box-sizing:border-box}[hidden]{display:none!important}
body{background:#0b0d11;color:var(--fg);font:1rem/1.55 -apple-system,BlinkMacSystemFont,"Segoe UI",sans-serif;margin:0}
header{border-bottom:1px solid var(--line);background:#151b21}
header>div{width:min(64rem,calc(100% - 2rem));margin:auto;display:flex;align-items:center;justify-content:space-between;padding:1rem 0;gap:1rem}
header span{color:var(--accent);font-weight:750}a{color:inherit}a:hover{color:var(--accent)}
main{width:min(40rem,calc(100% - 2rem));margin:2rem auto 3rem}
h1,h2,h3{line-height:1.2}section{padding:1.25rem;margin:1rem 0;background:var(--dark);border:1px solid var(--line);border-radius:12px}
label{display:block;font-weight:600}button,input{font:inherit;color:inherit;background:#20272e;border:1px solid #59646d;border-radius:8px;padding:.55rem .75rem;min-height:44px}
textarea,select{font:inherit;color:inherit;background:#20272e;border:1px solid #59646d;border-radius:8px;padding:.55rem .75rem;display:block;margin:.3rem 0 .65rem}
textarea{width:100%;resize:vertical}input{display:block;max-width:100%;margin:.3rem 0 .65rem}button{cursor:pointer;margin:.15rem .4rem .25rem 0}button:disabled{opacity:.65;cursor:wait}
button.primary{background:var(--accent);color:#081005;border-color:var(--accent);font-weight:700}button:hover{border-color:var(--accent)}
:focus-visible{outline:2px solid var(--accent);outline-offset:3px}details{margin:.8rem 0}summary{cursor:pointer}
li{overflow-wrap:anywhere}li button{margin-left:1rem}#code-list{font:700 1rem/1.6 monospace}
#reports article{border-top:1px solid var(--line);margin-top:.6rem;padding-top:.6rem}#reports blockquote{white-space:pre-wrap;overflow-wrap:anywhere}
`;
export const script=`"use strict";
const get=id=>document.getElementById(id);
const notice=msg=>{get("feedback").textContent=msg;};
const accountTitle=new URLSearchParams(location.search).get("title_id");
const title=/^[A-Z0-9]{9}$/.test(accountTitle??"")?accountTitle:null;
if(title){
 const link=get("back");
 link.href="https://vegettosan.github.io/PSVitaAlive/app.html?title_id="+title;
 link.textContent="← Back to the app";
}
const candidateApp=new URLSearchParams(location.search).get("app_id");
const appId=/^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/.test(candidateApp??"")?candidateApp:null;
const gameCatalog=["psvita","psp","ps1"].find(p=>appId?.startsWith(p+"."));
if(gameCatalog){
 const link=get("back");
 link.href="https://vegettosan.github.io/PSVitaAlive/game.html?"+new URLSearchParams({catalog:gameCatalog,id:appId.slice(gameCatalog.length+1)});
 link.textContent="← Back to the game";
}
const query=new URLSearchParams();
if(title)query.set("title_id",title);
if(appId)query.set("app_id",appId);
const localPath="/account/"+(query.size?"?"+query.toString():"");
let scan=/^#vita=([A-Z2-7]{10})$/i.exec(location.hash)?.[1].toUpperCase()??"";
if(scan){
 history.replaceState(null,"",localPath);
 const form=get("pair");form.elements.code.required=false;get("manual").hidden=true;
 get("intro").textContent="Sign in or create an account, then approve the Vita you just scanned.";
 get("device-info").textContent="Only approve the console you are trying to link.";
}
const api=(path,method="GET",body)=>fetch("/v1/accounts/"+path,{method,credentials:"same-origin",cache:"no-store",redirect:"error",
 ...(body?{body:JSON.stringify(body),headers:{"Content-Type":"application/json"}}:{})});
function item(container,label,action,handler){
 const entry=document.createElement("li");entry.textContent=label;
 const button=document.createElement("button");button.type="button";button.textContent=action;
 button.addEventListener("click",async()=>{
  button.disabled=true;
  try{await handler();}catch{notice("Could not apply that action. Sign in again if needed.");}
  finally{button.disabled=false;}
 });entry.append(button);container.append(entry);
}
async function refresh(){
 const r=await api("me");if(r.status===401)return;if(!r.ok)throw Error();
 const info=await r.json();
 get("signed-in").hidden=false;get("signed-out").hidden=true;
 const [deviceR,keyR]=await Promise.all([api("devices"),api("passkeys/list")]);
 if(!deviceR.ok||!keyR.ok)throw Error();
 const devices=get("devices"),keys=get("keys");devices.replaceChildren();keys.replaceChildren();
 for(const row of (await deviceR.json()).items)item(devices,"Vita linked "+new Date(row.created_at*1000).toLocaleDateString(),"Revoke",async()=>{
  if(!(await api("devices/"+encodeURIComponent(row.id),"DELETE")).ok)throw Error();await refresh();notice("Device revoked.");
 });
 for(const row of (await keyR.json()).items)item(keys,row.label,"Remove",async()=>{
  if(!(await api("passkeys/revoke","POST",{id:row.id})).ok)throw Error();await refresh();notice("Passkey removed.");
 });
 if(appId&&!scan&&get("contribute").dataset.compose==="on"){
  const stats=await api("apps/"+encodeURIComponent(appId)+"/stats");
  if(stats.ok){
   const values=await stats.json();
   get("app-label").textContent="App: "+appId;
   get("rating-form").elements.score.value=values.my_rating==null?"":String(values.my_rating);
   get("contribute").hidden=false;
  }
 }
 if(info.moderation)await moderation();
}
async function moderation(){
 const r=await api("moderation/reports");if(!r.ok)throw Error();
 const reports=get("reports");reports.replaceChildren();get("moderation").hidden=false;
 for(const report of (await r.json()).items){
  const section=document.createElement("article"),title=document.createElement("strong"),quote=document.createElement("blockquote");
  title.textContent=report.app_id+" · "+report.reason;quote.textContent=report.body;
  const form=document.createElement("form"),label=document.createElement("label"),reason=document.createElement("input");
  label.textContent="Reason";reason.required=true;reason.maxLength=500;label.append(reason);form.append(label);
  for(const [action,label] of [[report.comment_status==="hidden"?"restore":"hide","Change comment visibility"],["resolve","Resolve report"],["dismiss","Dismiss report"]]){
   const b=document.createElement("button");b.type="submit";b.value=action;b.textContent=label;form.append(b);
  }
  form.addEventListener("submit",async event=>{
   event.preventDefault();const button=event.submitter;if(!button)return;
   button.disabled=true;
   try{
    const action=button.value,comment=action==="hide"||action==="restore";
    const id=comment?report.comment_id:report.id;
    if(!(await api("moderation/"+(comment?"comments/":"reports/")+encodeURIComponent(id),"POST",{action,reason:reason.value})).ok)throw Error();
    await moderation();notice("Moderation action saved.");
   }catch{notice("Could not apply moderation action.");}finally{button.disabled=false;}
  });
  section.append(title,quote,form);reports.append(section);
 }
 if(!reports.children.length)reports.textContent="No pending reports.";
}
function showCodes(values){
 const list=get("code-list");list.replaceChildren();
 for(const value of values){const li=document.createElement("li");li.textContent=value;list.append(li);}
 get("codes").hidden=false;get("codes").scrollIntoView({block:"nearest"});
}
get("dismiss-codes").addEventListener("click",()=>{
 get("code-list").replaceChildren();get("codes").hidden=true;
 if(scan)get("pair").querySelector("button").focus();
});
async function passkey(flow,payload,label=""){
 const login=flow==="login",PKC=window.PublicKeyCredential;
 if(!PKC?.parseCreationOptionsFromJSON||!PKC.parseRequestOptionsFromJSON){
  notice("Open this page directly in an up-to-date browser to use a passkey.");return;
 }
 const start=await api("passkeys/"+flow+"/options","POST",payload);
 if(!start.ok){
  notice(flow==="register"&&start.status===403?"Account registration is closed.":flow==="recover"&&start.status===401?
   "The recovery code could not be used.": "Could not start. Sign in again or try later.");return;
 }
 const {options}=await start.json();
 let credential;
 try{credential=login?await navigator.credentials.get({publicKey:PKC.parseRequestOptionsFromJSON(options)}):
  await navigator.credentials.create({publicKey:PKC.parseCreationOptionsFromJSON(options)});}
 catch{notice("No passkey was selected or saved. Try again in your browser.");return;}
 if(!credential?.toJSON){notice("No usable passkey was returned.");return;}
 const response=credential.toJSON();
 const finish=await api("passkeys/"+(login?"login":"register")+"/verify","POST",login?{response}:{response,label});
 if(!finish.ok){notice("The passkey was not confirmed. You may need to sign in again.");return;}
 const result=await finish.json();if(result.recovery_codes)showCodes(result.recovery_codes);
 await refresh();notice(result.recovery_codes?"Save your new recovery codes.":flow==="add"?"Passkey added.":"Signed in.");
}
function control(id,event,handler){
 get(id).addEventListener(event,async ev=>{
  ev.preventDefault();const form=ev.currentTarget;const button=event==="submit"?ev.submitter:form;if(!button)return;
  button.disabled=true;
  try{await handler(form);}catch{notice("Could not connect. Try again.");}finally{button.disabled=false;}
 });
}
control("login","click",()=>passkey("login",{}));
control("enroll","submit",form=>passkey("register",{nickname:form.elements.nickname.value}));
control("recover","submit",form=>passkey("recover",{code:form.elements.code.value}));
control("add","submit",form=>passkey("add",{},form.elements.label.value));
control("pair","submit",async form=>{
 const code=scan||form.elements.code.value.trim().toUpperCase();
 if(!/^[A-Z2-7]{10}$/.test(code)){notice("Enter the 10-character code displayed on your Vita.");return;}
 if(!(await api("device/approve","POST",{user_code:code})).ok){notice("Could not approve. Check the code or get a fresh one on the console.");return;}
 scan="";form.elements.code.value="";form.elements.code.required=true;get("manual").hidden=false;
 notice("Vita approved. Return to your console; it will finish linking.");
});
let commentDraft="", commentRequest="";
control("comment-form","submit",async form=>{
 const body=form.elements.text.value.trim();
 if(body.length<2){notice("Write at least two characters.");return;}
 if(body!==commentDraft){commentDraft=body;commentRequest=crypto.randomUUID();}
 const r=await api("apps/"+encodeURIComponent(appId)+"/comments","POST",{body,parent_id:null,request_id:commentRequest});
 if(!r.ok){notice("The comment could not be posted. Your draft is still here.");return;}
 commentDraft=commentRequest="";form.reset();notice("Comment posted. Go back to the app to see it.");
});
control("rating-form","submit",async form=>{
 const score=Number(form.elements.score.value);
 if(!(await api("apps/"+encodeURIComponent(appId)+"/rating","PUT",{score})).ok){
  notice("Your rating could not be saved.");return;
 }
 notice("Rating saved. Go back to the app to see the updated average.");
});
control("logout","click",async()=>{
 if(!(await api("auth/logout","POST",{})).ok)throw Error();
 location.assign(localPath);
});
refresh().catch(()=>notice("The account service is unavailable."));
`;
