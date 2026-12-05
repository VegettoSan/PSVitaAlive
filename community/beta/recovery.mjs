// Use a per-deployment server Secret, never the WebAuthn private key.
const alphabet="0123456789ABCDEFGHJKMNPQRSTVWXYZ";
const encoder=new TextEncoder();
export const validPepper=value=>typeof value==="string"&&/^[a-f0-9]{64}$/.test(value);
export function canonicalRecovery(value){
 if(typeof value!=="string"||value.length>30)return null;
 const code=value.toUpperCase().replace(/[ -]/g,"").replace(/O/g,"0").replace(/[IL]/g,"1");
 return /^[0-9A-HJKMNP-TV-Z]{12}$/.test(code)?code:null;
}
export function recoveryCodes(){
 const pack=new Set();
 while(pack.size<6){
  const compact=Array.from(crypto.getRandomValues(new Uint8Array(12)),b=>alphabet[b&31]).join("");
  pack.add(compact.slice(0,4)+"-"+compact.slice(4,8)+"-"+compact.slice(8));
 }
 return [...pack];
}
export async function codeDigest(pepper,type,value){
 if(!validPepper(pepper)||!["invite","recovery"].includes(type))throw Error("Invalid configuration");
 const raw=Uint8Array.from(pepper.match(/../g),v=>parseInt(v,16));
 const key=await crypto.subtle.importKey("raw",raw,{name:"HMAC",hash:"SHA-256"},false,["sign"]);
 raw.fill(0);
 const bytes=new Uint8Array(await crypto.subtle.sign("HMAC",key,encoder.encode("psva-beta-"+type+":"+value)));
 return Array.from(bytes,b=>b.toString(16).padStart(2,"0")).join("");
}
