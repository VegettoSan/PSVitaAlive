const vm = require("node:vm");
const {readFileSync} = require("node:fs");
const assert = require("node:assert/strict");
const test = require("node:test");
const code = readFileSync(new URL("../js/community-account.js", require("node:url").pathToFileURL(__filename)), "utf8");
function nav(page, search, config, previewPage = true) {
    const anchor = {hidden: true, dataset: {accountPage: page,
        ...(previewPage ? {accountPreview: ""} : {})}};
    vm.runInNewContext(code, {
        window: {PSVITAALIVE_CONFIG: config},
        location: {search}, URL, URLSearchParams,
        document: {getElementById: () => anchor}
    });
    return anchor;
}
test("Account is hidden by default, in ambiguous modes, and on new pages of the old preview", () => {
    assert.equal(nav("home", "", {communityReleaseEnabled: false}).hidden, true);
    assert.equal(nav("home", "", {communityReleaseEnabled: "true"}).hidden, true);
    assert.equal(nav("home", "", {communityReleaseEnabled: true,communityPreviewSameOrigin: true}).hidden, true);
    assert.equal(nav("home", "", {communityPreviewSameOrigin: true}, false).hidden, true);
});
test("The preview links from its home or an app with only a safe public identifier", () => {
    for (const [page, search, expected] of [
        ["home", "", null],
        ["app", "?title_id=dbtb01178", "DBTB01178"],
        ["app", "?title_id=invalid", null],
        ["home", "?title_id=DBTB01178", null]
    ]) {
        const anchor = nav(page, search, {communityPreviewSameOrigin: true});
        assert.equal(anchor.hidden, false);
        const target = new URL(anchor.href);
        assert.equal(target.origin, "https://psvitaalive-accounts-beta.juanpinzon500.workers.dev");
        assert.equal(target.pathname, "/beta/");
        assert.equal(target.searchParams.get("from"), "store-preview");
        assert.equal(target.searchParams.get("title_id"), expected);
        assert.equal(target.hash, "");
    }
});
test("The approved release points only at the production Accounts origin with safe return state", () => {
    for (const [page,search,title] of [
        ["home","?title_id=DBTB01178",null],
        ["app","?title_id=dbtb01178&return_to=https://evil.example&token=secret","DBTB01178"],
        ["app","?title_id=DBTB01178&title_id=DBTB01178",null],
        ["app","?title_id=%20DBTB01178",null],
        ["app","?title_id=https%3A%2F%2Fevil.example",null]
    ]) {
        const anchor = nav(page, search, {communityReleaseEnabled: true}, false);
        assert.equal(anchor.hidden,false);
        assert.equal(anchor.rel,"noreferrer");
        const expected = "https://accounts.vegettosandev.com/account/"
            + (title ? "?title_id="+title : "");
        assert.equal(anchor.href,expected);
    }
});
