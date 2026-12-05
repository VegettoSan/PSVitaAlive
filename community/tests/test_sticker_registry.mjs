import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {parseStickerRegistry,buildStickerValidator} from "../production/stickers.mjs";

const image="community/stickers/wave.png";
const row={id:"vita_wave",lang:"es",label:"Saludo",image,thumbnail:"community/stickers/wave-128.png"};
const valid={version:1,enabled:true,stickers:[row]};
test("manifest permits approved artwork and rejects duplicates, arbitrary URLs, and unsupported metadata",()=>{
 assert.deepEqual([...parseStickerRegistry(valid)],["vita_wave"]);
 const deployed=JSON.parse(readFileSync(new URL("../../web/community/stickers.json",import.meta.url)));
 const active=parseStickerRegistry(deployed);
 if(deployed.enabled)assert.ok(active.size>0);
 else assert.equal(active.size,0);
 assert.deepEqual([...parseStickerRegistry({...valid,stickers:[{...row,retired:true}]})],[]);
 for(const bad of [{...row,id:"-invalid"},{...row,lang:"de"},{...row,image:"https://example.net/wave.png"},
   {...row,image:"community/stickers/../test.png"},{...row,image:image+"?v=2"},{...row,thumbnail:"community/stickers/x.svg"},
   {...row,label:"one\ntwo"}]){
  assert.throws(()=>parseStickerRegistry({...valid,stickers:[bad]}),TypeError);
 }
 assert.throws(()=>parseStickerRegistry({...valid,stickers:[row,row]}),TypeError);
});
test("validator coalesces requests, expires cleanly and never allows stale IDs after a fetch failure",async()=>{
 let tick=0,count=0;
 const fetcher=async(url,options)=>{
  count++;
  assert.equal(url,"https://vegettosan.github.io/PSVitaAlive/community/stickers.json");
  assert.equal(options.redirect,"manual");
  return count===1?Response.json(valid):new Response(null,{status:503});
 };
 const verify=buildStickerValidator(fetcher,()=>tick);
 assert.deepEqual(await Promise.all([verify("vita_wave"),verify("not_known")]),[true,false]);
 assert.equal(count,1);
 assert.equal(await verify("VITA"),false);
 tick=61_000;
 assert.equal(await verify("vita_wave"),false);
 assert.equal(await verify("vita_wave"),false);
 assert.equal(count,2);
});

test("catalog image files exist with bounded dimensions and static PNG thumbnails",()=>{
 const manifest=JSON.parse(readFileSync(new URL("../../web/community/stickers.json",import.meta.url)));
 parseStickerRegistry(manifest);
 const signature=Buffer.from([137,80,78,71,13,10,26,10]);
 const pages=new URL("https://vegettosan.github.io/PSVitaAlive/");
 for(const {image,thumbnail} of manifest.stickers){
  for(const [source,max] of [[image,256],[thumbnail,128]]){
   const url=new URL(source,pages);
   const bytes=readFileSync(new URL("../../web/"+url.pathname.slice(pages.pathname.length),import.meta.url));
   assert.ok(bytes.length>=33&&bytes.subarray(0,8).equals(signature));
   assert.equal(bytes.toString("ascii",12,16),"IHDR");
   assert.ok(bytes.readUInt32BE(16)>0&&bytes.readUInt32BE(16)<=max);
   assert.ok(bytes.readUInt32BE(20)>0&&bytes.readUInt32BE(20)<=max);
   if(max===128)assert.ok(bytes.length<=96*1024,"Vita thumbnail byte budget");
   let at=8, ended=false;
   while(at+12<=bytes.length){
    const size=bytes.readUInt32BE(at), type=bytes.toString("ascii",at+4,at+8);
    at+=12+size;
    assert.ok(at<=bytes.length,"complete PNG chunk");
    assert.notEqual(type,"acTL","animated PNGs are not enabled");
    if(type==="IEND"){ended=true;break;}
   }
   assert.ok(ended&&at===bytes.length,"complete PNG");
  }
 }
});

test("workerd manual redirects reject 3xx without following the remote Location",async()=>{
 let calls=0;
 const verify=buildStickerValidator(async(url,options)=>{
  calls++;
  assert.equal(options.redirect,"manual");
  assert.equal(url,"https://vegettosan.github.io/PSVitaAlive/community/stickers.json");
  return Response.redirect("https://example.net/stickers.json",302);
 });
 assert.equal(await verify("vita_wave"),false);
 assert.equal(calls,1);
});
