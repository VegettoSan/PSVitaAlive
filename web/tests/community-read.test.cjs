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
