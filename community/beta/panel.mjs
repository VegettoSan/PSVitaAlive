export const page=`<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PSVitaAlive private beta</title><link rel="stylesheet" href="/beta/panel.css">
<main><h1>PSVitaAlive private beta</h1><p>For invited testers. Public store downloads and comments are unchanged.</p>
<section id="signed-out"><h2>Sign in</h2><p>Your GitHub username is used as your display name in this beta. No email or repository access is requested.</p><form action="/v1/beta/auth/github/start" method="post"><button>Continue with GitHub</button></form></section>
<section id="signed-in" hidden><h2>Link your Vita</h2>
<form id="pair"><label for="device">Enter the code shown on your Vita</label><input id="device" placeholder="XXXXXXXXXX" pattern="[A-Za-z2-7]{10}" maxlength="10" autocomplete="off" spellcheck="false" required><button>Approve this Vita</button></form>
<h3>Linked devices</h3><ul id="devices"></ul><button id="logout" type="button">Sign out of this browser</button></section>
<section id="moderation" hidden><h2>Moderation queue</h2><p>Private beta reports. Any action requires a reason.</p><div id="reports"></div></section>
<p id="result" role="status" aria-live="polite"></p></main><script src="/beta/panel.js" defer></script></html>`;

export const css=`*{box-sizing:border-box}[hidden]{display:none!important}body{background:#101010;color:#eee;font:1rem/1.55 system-ui,sans-serif;margin:0}main{width:min(42rem,92%);margin:7vh auto;padding:1rem 0}h1,h2{letter-spacing:-.02em}section{background:#202020;border:1px solid #505050;border-radius:.65rem;padding:1rem 1.2rem;margin:1.2rem 0}button,input{font:inherit;min-height:44px;border:1px solid #666;background:#2d2d2d;color:#fff;border-radius:.45rem;padding:.4rem .7rem}input{max-width:100%;min-width:0;text-transform:uppercase;margin:.45rem .5rem .45rem 0}button{cursor:pointer}button:hover{border-color:#63ec40}:focus-visible{outline:2px solid #63ec40;outline-offset:2px}label{display:block}li{overflow-wrap:anywhere;margin:.4rem 0}li button{margin:.45rem}`;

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
Promise.all([devices(),moderation()]).catch(()=>text("Could not load this private beta."));
`;
