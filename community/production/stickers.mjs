const manifestURL="https://vegettosan.github.io/PSVitaAlive/community/stickers.json";
const imageRoot=new URL("stickers/",manifestURL);
const MAX_BYTES=256*1024, MAX_COUNT=512, TTL_MS=60_000, TIMEOUT_MS=2500;
export const validStickerId=value=>typeof value==="string"&&/^[a-z0-9][a-z0-9_-]{0,47}$/.test(value);

function validImage(source) {
 if(typeof source!=="string"||source.length>240)return false;
 const url=new URL(source,new URL("/PSVitaAlive/",manifestURL)),name=url.pathname.slice(imageRoot.pathname.length);
 return url.origin===imageRoot.origin&&url.pathname.startsWith(imageRoot.pathname)&&
   !url.username&&!url.password&&!url.hash&&!url.search&&/^[a-zA-Z0-9_-]+\.png$/.test(name);
}
export function parseStickerRegistry(value) {
 if(!value||value.version!==1||typeof value.enabled!=="boolean"||
    !Array.isArray(value.stickers)||value.stickers.length>MAX_COUNT)throw new TypeError("Invalid sticker manifest");
 const all=new Set(), live=new Set();
 for(const entry of value.stickers){
  if(!entry||!validStickerId(entry.id)||all.has(entry.id)||!["all","es","en"].includes(entry.lang)||
     typeof entry.label!=="string"||!entry.label.trim()||[...entry.label].length>80||
     /[\u0000-\u001f\u007f]/u.test(entry.label)||!validImage(entry.image)||!validImage(entry.thumbnail)||
     (entry.retired!==undefined&&typeof entry.retired!=="boolean"))throw new TypeError("Invalid sticker entry");
  all.add(entry.id);
  if(value.enabled&&!entry.retired)live.add(entry.id);
 }
 return live;
}
async function loadRegistry(fetcher){
 const response=await fetcher(manifestURL,{redirect:"manual",signal:AbortSignal.timeout(TIMEOUT_MS)});
 if(!response.ok||!response.body||Number(response.headers.get("Content-Length"))>MAX_BYTES)
  throw Error("Sticker manifest unavailable");
 const reader=response.body.getReader(),buffer=new Uint8Array(MAX_BYTES);
 let used=0;
 try{
  while(true){
   const {done,value}=await reader.read();
   if(done)break;
   if(used+value.byteLength>MAX_BYTES)throw Error("Sticker manifest too large");
   buffer.set(value,used);used+=value.byteLength;
  }
  return parseStickerRegistry(JSON.parse(new TextDecoder("utf-8",{fatal:true}).decode(buffer.subarray(0,used))));
 }finally{
  await reader.cancel().catch(()=>{});reader.releaseLock();
 }
}
// Only an explicit sticker submission accesses GitHub. A failed lookup
// never breaks text-only comments or permits an unknown/retired sticker.
export function buildStickerValidator(fetcher=globalThis.fetch, now=Date.now){
 let cached=null, until=0, loading=null;
 return async id=>{
  if(!validStickerId(id))return false;
  if(now()<until)return cached?.has(id)??false;
  if(!loading){
   loading=loadRegistry(fetcher).then(value=>{cached=value;until=now()+TTL_MS;})
    .catch(()=>{cached=null;until=now()+5000;}).finally(()=>{loading=null;});
  }
  await loading;
  return cached?.has(id)??false;
 };
}
