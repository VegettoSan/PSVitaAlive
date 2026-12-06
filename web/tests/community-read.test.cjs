const { test } = require('node:test');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const fs = require('node:fs');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../js/community-read.js'), 'utf8');
const id = 'dragon-ball-tap-battle';
const sample = {id:'psva-preview-root',author:'A & B',body:'First line\n<b>not HTML</b>',created_at:1796404552,reply_count:1};
function harness(handler, options) {
    const calls = [];
    const sandbox = {
        AbortController, setTimeout, clearTimeout,
        fetch(url, init) { calls.push({url, ...init}); return handler(url, init); }
    };
    vm.runInNewContext(source, sandbox);
    return {reader:sandbox.PSVitaAliveCommunityRead.createReader(options), calls};
}
const json = (value, init) => Response.json(value, init);
test('the canonical app slug and cursor are used with anonymous GET only', async () => {
    const {reader,calls} = harness(() => json({app_id:id,items:[sample],next_cursor:'abc_1'},
        {headers:{'x-psva-preview':'synthetic'}}));
    const out = await reader.comments(id);
    assert.equal(out.value.items[0].body, sample.body);
    assert.equal(out.synthetic, true);
    assert.equal(calls[0].url,`https://api-psvitaalive.vegettosandev.com/v1/apps/${id}/comments?limit=6`);
    assert.equal(calls[0].method,'GET');
    assert.equal(calls[0].credentials,'omit');
    assert.equal(calls[0].redirect,'error');
    await assert.rejects(reader.comments(id,'abc_1'), /Invalid comment page/);
    assert.throws(() => reader.comments(id,'../../xxx'), /Invalid community page scope/);
    assert.throws(() => reader.comments('..'), /Invalid community page scope/);
});
test('replies are scoped to the exact requested root, with a separate cursor', async () => {
    const {reader,calls} = harness(() => json({root_id:'other-root',items:[],next_cursor:null}));
    await assert.rejects(reader.replies(sample.id,'a2'), /Invalid comment page/);
    assert.match(calls[0].url,/\/v1\/comments\/psva-preview-root\/replies\?limit=6&cursor=a2$/);
});
test('missing scopes are not fabricated as zero ratings; invalid histograms are rejected', async () => {
    let result = json({}, {status:404});
    const {reader} = harness(() => result);
    assert.equal(await reader.ratings(id),null);
    result = json({id,ratings_count:2,average_rating:4.5,rating_histogram:[0,0,0,1,1]});
    assert.equal((await reader.ratings(id)).value.average_rating,4.5);
    result = json({id,ratings_count:0,average_rating:0,rating_histogram:[0,0,0,0,0]});
    await assert.rejects(reader.ratings(id), /Invalid community ratings/);
});
test('canonical Accounts reads use explicit routes and never carry browser credentials', async () => {
    const root = "https://accounts.vegettosandev.com";
    const {reader,calls} = harness(url => {
        if (url.includes("/replies")) return json({root_id:"a-root",items:[],next_cursor:null});
        if (url.endsWith("/stats")) return json({id,ratings_count:0,average_rating:null,rating_histogram:[0,0,0,0,0]});
        return json({app_id:id,items:[],next_cursor:null});
    },{root,route:"/v1/accounts"});
    await reader.comments(id);
    await reader.replies("a-root");
    await reader.ratings(id);
    assert.deepEqual(calls.map(call=>call.url),[
        root + "/v1/accounts/apps/" + id + "/comments?limit=6",
        root + "/v1/accounts/comments/a-root/replies?limit=6",
        root + "/v1/accounts/apps/" + id + "/stats"
    ]);
    assert.ok(calls.every(call=>call.method==="GET"&& call.credentials==="omit"&&call.redirect==="error"));
});
test('read errors are isolated from the catalog and do not mutate links', () => {
    const controller = fs.readFileSync(path.join(__dirname, '../js/app-page.js'), 'utf8');
    const template = fs.readFileSync(path.join(__dirname, '../app.html'), 'utf8');
    assert.match(controller, /renderLinks\(app\);[\s\S]+PSVitaAliveCommunityRead\?\.mount\(app\.id/);
    assert.match(template, /id="app-community".*hidden/);
    assert.doesNotMatch(source,/innerHTML|Authorization|cookie\s*=/i);
});
test('the public release can be disabled and never renders synthetic comments or votes', async () => {
    const config = fs.readFileSync(path.join(__dirname, '../js/config.js'), 'utf8');
    const sandbox = {window:{},setTimeout,clearTimeout,AbortController,URL};
    vm.runInNewContext(config,sandbox);
    assert.equal(sandbox.window.PSVITAALIVE_CONFIG.communityReleaseEnabled,true);
    sandbox.window.PSVITAALIVE_CONFIG.communityReleaseEnabled=false;
    sandbox.PSVITAALIVE_CONFIG=sandbox.window.PSVITAALIVE_CONFIG;
    vm.runInNewContext(source,sandbox);
    const make=()=>({hidden:true,children:[],classList:{add(){},remove(){}},
        textContent:"",append(...children){this.children.push(...children);},
        addEventListener(){}, setAttribute(){}, replaceChildren(...children){this.children=children;}});
    const root=make(), children=new Map();
    root.querySelector=name=>{
        if (!children.has(name)) children.set(name, make());
        return children.get(name);
    };
    root.ownerDocument={createElement:make};
    const fixture={ratings(){return {synthetic:true,value:{ratings_count:20}};},
        comments(){return {synthetic:true, value:{items:[sample],next_cursor:'abc_1'}};}};
    const {mount}=sandbox.PSVitaAliveCommunityRead;
    mount(id,root,fixture,"dbtb01178");
    assert.equal(root.hidden,true);
    assert.equal(children.size,0);
    sandbox.PSVITAALIVE_CONFIG.communityReleaseEnabled=true;
    mount(id,root,fixture,"dbtb01178");
    await new Promise(resolve=>setImmediate(resolve));
    assert.equal(root.hidden,false);
    assert.equal(root.querySelector("#community-synthetic").hidden,true);
    assert.equal(root.querySelector("#community-root-list").children.length,0);
    assert.equal(root.querySelector("#community-root-more").hidden,true);
    assert.equal(root.querySelector("#community-rating-overview").textContent,"No ratings yet.");
    assert.equal(root.querySelector("#community-participate").href,
        "https://accounts.vegettosandev.com/account/?title_id=DBTB01178&app_id=dragon-ball-tap-battle");
});
test('staging preview forwards only the three anonymous reads, never writes or credentials', async () => {
    const {default:worker} = await import('../../community/web-preview/worker.mjs');
    const seen = [];
    const bindings = {COMMUNITY_READ:{async fetch(request) {
        seen.push(request);
        return json({app_id:id,items:[],next_cursor:null},{headers:{'X-PSVA-Preview':'synthetic'}});
    }}};
    const base = 'https://preview.example/';
    const route = `v1/apps/${id}/comments?limit=6`;
    const signed = new Request(base+route,{headers:{Authorization:'Bearer not-forwarded',Cookie:'private=1'}});
    const response = await worker.fetch(signed,bindings);
    assert.equal(response.status,200);
    assert.equal(response.headers.get('X-PSVA-Preview'),'synthetic');
    assert.equal(response.headers.get('Cache-Control'),'no-store');
    assert.equal(seen[0].url,"https://api-psvitaalive.vegettosandev.com/"+route);
    assert.equal(seen[0].headers.get('Accept'),'application/json');
    assert.equal(seen[0].redirect,'manual');
    assert.equal(seen[0].headers.get('Cookie'),null);
    assert.equal(seen[0].headers.get('Authorization'),null);
    assert.equal((await worker.fetch(new Request(base+route,{method:'POST'}),bindings)).status,405);
    assert.equal((await worker.fetch(new Request(base+'v1/internal/review-pilot'),bindings)).status,404);
    assert.equal(seen.length,1);
    const redirect = {COMMUNITY_READ:{fetch:async () => Response.redirect('https://example.test')}};
    const ignored = await worker.fetch(new Request(base+route), redirect);
    assert.equal(ignored.status,503);
    assert.equal(ignored.headers.get('Location'),null);
});

test('styled reply threads stay inside their parent comment and collapse natively', () => {
    const css = fs.readFileSync(path.join(__dirname, '../css/community-read.css'), 'utf8');
    assert.match(source, /node\("details", "community-reply-group"\)/);
    assert.match(source, /details\.append\(summary, thread\);\s*content\.append\(details\);/);
    assert.match(source, /if \(!opened && details\.open\)/);
    assert.match(source, /createTextNode\("Replies to "\).*row\.author/);
    assert.match(css, /\.community-comment-body[^\n]*white-space:\s*pre-wrap/);
    assert.match(css, /\.community-reply-group\[open\]/);
    assert.match(css, /@media \(max-width:\s*760px\)/);
});
test('sticker-only reads accept a canonical ID, never an image URL in its place', async () => {
    let sticker_id = "0000", body = "";
    const {reader,calls} = harness(() => json({app_id:id,items:[{...sample,body,sticker_id}],next_cursor:null}),
        {root:"https://accounts.vegettosandev.com",route:"/v1/accounts",stickers:true});
    assert.equal((await reader.comments(id)).value.items[0].sticker_id,"0000");
    assert.match(calls[0].url,/comments\?limit=6&stickers=1$/);
    sticker_id = "https://example.org/sticker.png";
    await assert.rejects(reader.comments(id),/Invalid community comment/);
    sticker_id = null;
    await assert.rejects(reader.comments(id),/Invalid community comment/);
    body = "Ordinary text";
    assert.equal((await reader.comments(id)).value.items[0].body,"Ordinary text");
});
test('older Accounts endpoints can reject sticker negotiation without breaking reads', async () => {
    const {reader,calls} = harness(url => url.endsWith("&stickers=1")
        ? json({}, {status:400})
        : json({root_id:"a-root",items:[sample],next_cursor:null}),{stickers:true});
    assert.equal((await reader.replies("a-root")).value.items.length,1);
    assert.equal(calls.length,2);
    assert.match(calls[1].url,/replies\?limit=6$/);
});
test('compact Accounts readings preserve stickers and negotiate old Workers only once', async () => {
    const origin="https://accounts.vegettosandev.com", route="/v1/accounts";
    const {reader,calls}=harness(url => {
        if(url.includes("&view=compact")) return json({error:"Invalid comment page parameters"},{status:400});
        return url.includes("/replies?")
            ? json({root_id:"a-root",items:[{...sample,body:"",sticker_id:"0000"}],next_cursor:null})
            : json({app_id:id,items:[{...sample,body:"",sticker_id:"0000"}],next_cursor:null});
    },{root:origin,route,stickers:true,compact:true});
    const [roots,replies]=await Promise.all([reader.comments(id),reader.replies("a-root","next_cursor")]);
    assert.equal(roots.value.items[0].sticker_id,"0000");
    assert.equal(replies.value.items[0].sticker_id,"0000");
    assert.equal(calls.length,3);
    assert.equal(calls.filter(c=>c.url.endsWith("&view=compact")).length,1);
    assert.ok(calls.every(c=>c.url.includes("&stickers=1")));
    assert.match(calls[2].url,/replies\?limit=6&cursor=next_cursor&stickers=1$/);
});
test('compact reader does not retry service outages or unknown apps', async () => {
    for(const status of [404,503]){
        const {reader,calls}=harness(()=>json({}, {status}),{compact:true,stickers:true});
        if(status===404) assert.equal(await reader.comments(id),null);
        else await assert.rejects(reader.comments(id),/Community read failed/);
        assert.equal(calls.length,1);
    }
});
test('only canonical same-site manifest PNGs are accepted', () => {
    const box = {};
    vm.runInNewContext(source,box);
    const {parseStickers} = box.PSVitaAliveCommunityRead;
    const manifest = JSON.parse(fs.readFileSync(path.join(__dirname,"../community/stickers.json"),"utf8"));
    assert.equal(parseStickers(manifest).entries.size,manifest.stickers.length);
    const item = {id:"0000",label:"0000",lang:"all",image:"community/stickers/0000.png",thumbnail:"community/stickers/0000-128.png"};
    assert.equal(parseStickers({version:1,enabled:true,stickers:[item]}).entries.get("0000").image,item.image);
    for (const image of ["https://elsewhere.example/0000.png","community/stickers/../0000.png","community/stickers/0000.png?bad=true"]) {
        assert.throws(() => parseStickers({version:1,enabled:true,stickers:[{...item,image}]}),/Invalid sticker entry/);
    }
});
test('web gallery is lazy and shares image URLs with comment rendering', async () => {
    const box = {AbortController,AbortSignal,URL,PSVITAALIVE_CONFIG:{communityReleaseEnabled:true}};
    let requests = 0;
    const item = {id:"0000",label:"0000",lang:"all",image:"community/stickers/0000.png",thumbnail:"community/stickers/0000-128.png"};
    box.fetch = async url => {
        assert.equal(url,"community/stickers.json");
        ++requests;
        return json({version:1,enabled:true,stickers:[item,{...item,id:"0001",lang:"es"}]});
    };
    vm.runInNewContext(source,box);
    const make = (tag) => ({tag,hidden:true,children:[],handlers:{},textContent:"",
        classList:{add(){},remove(){}},append(...c){this.children.push(...c);},
        replaceChildren(...c){this.children=c;},setAttribute(){},addEventListener(k, cb){this.handlers[k]=cb;}});
    const app = make("section"), nodes = new Map();
    app.querySelector = key => {
        if (!nodes.has(key)) nodes.set(key,make(key));
        return nodes.get(key);
    };
    app.ownerDocument = {createElement:make,documentElement:{lang:"en"}};
    const reader = {ratings:async()=>null,comments:async()=>({value:{items:[],next_cursor:null}})};
    box.PSVitaAliveCommunityRead.mount(id,app,reader);
    await new Promise(resolve=>setImmediate(resolve));
    assert.equal(requests,0);
    const gallery = app.querySelector("#community-stickers");
    assert.equal(gallery.hidden,false);
    gallery.open = true; gallery.handlers.toggle();
    await new Promise(resolve=>setImmediate(resolve));
    const grid = app.querySelector("#community-sticker-grid");
    assert.equal(grid.children.length,1,app.querySelector("#community-sticker-status").textContent);
    assert.equal(grid.children[0].children[0].src,item.thumbnail);
    reader.comments = async()=>({value:{items:[{...sample,id:"sticker-test",body:"",sticker_id:"0000",reply_count:0}],next_cursor:null}});
    box.PSVitaAliveCommunityRead.mount(id,app,reader);
    await new Promise(resolve=>setImmediate(resolve));
    const row = app.querySelector("#community-root-list").children[0];
    assert.equal(row.children[1].children[1].children[0].src,item.image);
});

function viewportHarness(reader, options) {
    const observed = [];
    let disconnected = 0;
    const sandbox = {
        URL,
        PSVITAALIVE_CONFIG: {communityReleaseEnabled:true},
        IntersectionObserver: class {
            constructor(callback) { this.callback = callback; }
            observe(target) { observed.push({target, callback:this.callback}); }
            disconnect() { ++disconnected; }
        }
    };
    vm.runInNewContext(source, sandbox);
    const make = () => ({
        hidden:true, children:[], handlers:{}, textContent:"",
        classList:{add(){},remove(){}},
        append(...children){this.children.push(...children);},
        replaceChildren(...children){this.children=children;},
        addEventListener(event, fn){this.handlers[event]=fn;},
        setAttribute(){}
    });
    const panel = make(), elements = new Map();
    panel.querySelector = selector => {
        if (!elements.has(selector)) elements.set(selector, make());
        return elements.get(selector);
    };
    panel.ownerDocument = {createElement: make};
    sandbox.PSVitaAliveCommunityRead.mount(id, panel, reader, undefined, options);
    return {panel, find:name => panel.querySelector("#"+name), observed,
        show(isIntersecting) { observed[0].callback([{target:panel,isIntersecting}]); },
        disconnected:() => disconnected};
}
const flush = () => new Promise(resolve => setImmediate(resolve));
test('the mounted panel fetches only when first visible; retries and pagination stay explicit', async () => {
    const calls = [];
    let failRatings = true;
    const view = viewportHarness({
        async ratings(app) {
            calls.push(["ratings",app]);
            if (failRatings) throw Error("Offline");
            return {value:{ratings_count:0}};
        },
        async comments(app,cursor) {
            calls.push(["comments",app,cursor]);
            return {value:{items:[], next_cursor:cursor?null:"more_1"}};
        }
    });
    assert.equal(view.panel.hidden,false);
    assert.equal(view.observed.length,1);
    assert.equal(view.observed[0].target,view.panel);
    view.show(false);
    await flush();
    assert.deepEqual(calls,[]);
    view.show(true);
    await flush();
    assert.deepEqual(calls,[["ratings",id],["comments",id,null]]);
    assert.equal(view.disconnected(),1);
    assert.equal(view.find("community-ratings-retry").hidden,false);
    view.show(false);
    view.show(true);
    assert.equal(calls.length,2);
    failRatings = false;
    view.find("community-ratings-retry").handlers.click();
    view.find("community-root-more").handlers.click();
    await flush();
    assert.deepEqual(calls.slice(2),[["ratings",id],["comments",id,"more_1"]]);
    assert.equal(view.find("community-rating-overview").textContent,"No ratings yet.");
});
test('Vita, PSP and PS1 web details defer the scope check and do not load unknown comments', async () => {
    const controller = fs.readFileSync(path.join(__dirname,"../js/game-page.js"),"utf8");
    assert.match(controller,/community\.mount\(key,[\s\S]+\{hideIfMissing: true\}/);
    assert.doesNotMatch(controller,/reader\.ratings\(key\)/);
    const calls = [];
    const view = viewportHarness({
        async ratings(app){calls.push(["ratings",app]);return null;},
        async comments(app){calls.push(["comments",app]);return null;}
    }, {hideIfMissing:true});
    assert.deepEqual(calls,[]);
    view.show(true);
    await flush();
    assert.deepEqual(calls,[["ratings",id]]);
    assert.equal(view.panel.hidden,true);
});
test('game scope check reuses the first ratings read and a transient error leaves retry available', async () => {
    const calls = [];
    let unavailable = true;
    const view = viewportHarness({
        async ratings(app) {
            calls.push(["ratings",app]);
            if (unavailable) throw Error("Temporary error");
            return {value:{ratings_count:0}};
        },
        async comments(app,cursor) {
            calls.push(["comments",app,cursor]);
            return {value:{items:[],next_cursor:null}};
        }
    }, {hideIfMissing:true});
    view.show(true);
    await flush();
    assert.equal(view.panel.hidden,false);
    assert.deepEqual(calls,[["ratings",id],["comments",id,null]]);
    assert.equal(view.find("community-ratings-retry").hidden,false);
    unavailable = false;
    view.find("community-ratings-retry").handlers.click();
    await flush();
    assert.deepEqual(calls.slice(2),[["ratings",id]]);
    assert.equal(view.find("community-ratings-retry").hidden,true);
});
