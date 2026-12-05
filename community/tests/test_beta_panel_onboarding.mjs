import test from "node:test";
import assert from "node:assert/strict";
import vm from "node:vm";
import {page,script} from "../beta/panel.mjs";

function harness({finishStatus=401, rejectPrompt=false, fragment="", search=""}={}){
 const elements={},calls=[];
 function element(id){
  return elements[id]??={id,handlers:{},children:[],value:"",textContent:"",
   addEventListener(event,handler){this.handlers[event]=handler;},
   querySelector(){return this.button??=(element(id+"-button"));},
   focus(){this.focused=true;},
   reset(){this.resetCalled=true;},
   replaceChildren(){this.children=[];},
   append(...children){this.children.push(...children);},
   scrollIntoView(){},
  };
 }
 function Cred(){}
 Cred.parseCreationOptionsFromJSON=Cred.parseRequestOptionsFromJSON=x=>x;
 let cleaned=false;
 const ctx={URLSearchParams,location:{hash:fragment,search},history:{replaceState(_,__,url){assert.equal(url,"/beta/");cleaned=true;}},document:{getElementById:element,createElement:()=>element("create-"+(Object.keys(elements).length))},
  window:{PublicKeyCredential:Cred},PublicKeyCredential:Cred,
  FormData:class {constructor(form){return Object.entries(form.data??{});}},
  navigator:{credentials:{get:async()=>{throw Object.assign(Error(),{name:"NotAllowedError"});}, create:async()=>{
   if(rejectPrompt)throw Object.assign(Error(),{name:"NotAllowedError"});return {toJSON:()=>({id:"fake"})};
  }}},
  fetch:async(path,init)=>{
   calls.push({path,body:init.body?JSON.parse(init.body):undefined});
   const status=path.endsWith("register/verify")?finishStatus:path.endsWith("/options")?200:401;
   return {ok:status===200,status,json:async()=>({options:{}})};
  }};
 vm.runInNewContext(script,ctx);
 async function submit(id,data,value){
  const form=element(id);form.data=data;if(value!==undefined)element("device").value=value;
  await form.handlers.submit({preventDefault(){},currentTarget:form});
 }
 const posts=()=>calls.filter(x=>x.body);
 return {element,submit,posts,cleaned};
}

test("registration is the first step and distinguishes both codes",async()=>{
 assert.ok(page.indexOf("Create your account")<page.indexOf("Already have an account?"));
 assert.match(page,/Step 2 of 2/);assert.match(page,/Not the 10-character code on your Vita/);
 const h=harness();
 await h.submit("create-passkey",{nickname:"VitaFan",invite:"ABCDEF2345"});
 assert.match(h.element("create-result").textContent,/That is your Vita code.*Link your Vita/);
 assert.equal(h.posts().length,0);
 await h.submit("pair",{},"a".repeat(64));
 assert.match(h.element("pair-result").textContent,/That's a beta invitation/);
 assert.equal(h.posts().length,0);
});

test("format accepts pasted whitespace and distinguishes declined device prompt",async()=>{
 const h=harness({rejectPrompt:true});
 await h.submit("create-passkey",{nickname:"Sombra",invite:"  "+"AB".repeat(32)+"  "});
 assert.equal(h.posts()[0].body.invite,"ab".repeat(32));
 assert.match(h.element("create-result").textContent,/No passkey was saved/);
 assert.equal(h.element("create-passkey").resetCalled,undefined);
 assert.equal(h.posts().length,1);
});

test("failed verification is reported beside the form",async()=>{
 const h=harness();
 await h.submit("create-passkey",{nickname:"Sombra",invite:"ab".repeat(32)});
 assert.match(h.element("create-result").textContent,/passkey was not confirmed/);
 assert.equal(h.posts().length,2);
});

test("scanned code is held in memory, preselects Vita and needs no invitation field",async()=>{
 const h=harness({fragment:"#vita=ABCDEF2345"});
 assert.equal(h.cleaned,true);
 assert.equal(h.element("invite-fields").hidden,true);
 assert.equal(h.element("device-fields").hidden,true);
 assert.match(h.element("account-intro").textContent,/1\. Create an account or sign in here\. 2\. Approve this Vita/);
 assert.match(h.element("pair-instructions").textContent,/return to the Account screen/);
 assert.ok(page.indexOf('id="signed-in"')<page.indexOf('id="trusted-passkeys"'));
 await h.submit("create-passkey",{nickname:"Sombra"});
 assert.match(h.posts()[0].path,/passkeys\/qr\/options$/);
 assert.equal(h.posts()[0].body.user_code,"ABCDEF2345");
 assert.ok(!("invite" in h.posts()[0].body));
 await h.submit("pair",{});
 assert.equal(h.posts().at(-1).body.user_code,"ABCDEF2345");
});

test("return to the store stays on a fixed origin and preserves a valid catalog title",()=>{
 const app=harness({search:"?from=store-preview&title_id=dbtb01178"});
 assert.match(page,/id="back-to-store" href="https:\/\/vegettosan\.github\.io\/PSVitaAlive\/"/);
 assert.equal(app.element("back-to-store").href,"https://psvitaalive-web-community-preview.juanpinzon500.workers.dev/app?title_id=DBTB01178");
 assert.equal(app.element("back-to-store").textContent,"Back to app");
 const home=harness({search:"?from=store-preview&title_id=not-a-title"});
 assert.equal(home.element("back-to-store").href,"https://psvitaalive-web-community-preview.juanpinzon500.workers.dev/");
 assert.equal(harness({search:"?title_id=DBTB01178"}).element("back-to-store").href,undefined);
});
