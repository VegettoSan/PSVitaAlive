const vm = require("node:vm");
const {readFileSync} = require("node:fs");
const assert = require("node:assert/strict");
const test = require("node:test");
const code = readFileSync(new URL("../js/community-account.js", require("node:url").pathToFileURL(__filename)), "utf8");
function nav(page, search, preview) {
    const anchor = {hidden: true, dataset: {accountPage: page}};
    vm.runInNewContext(code, {
        window: {PSVITAALIVE_CONFIG: {communityPreviewSameOrigin: preview}},
        location: {search}, URL, URLSearchParams,
        document: {getElementById: () => anchor}
    });
    return anchor;
}
test("Account is hidden outside the isolated store preview", () => {
    assert.equal(nav("home", "", false).hidden, true);
});
test("The preview links from its home or an app with only a safe public identifier", () => {
    for (const [page, search, expected] of [
        ["home", "", null],
        ["app", "?title_id=dbtb01178", "DBTB01178"],
        ["app", "?title_id=invalid", null],
        ["home", "?title_id=DBTB01178", null]
    ]) {
        const anchor = nav(page, search, true);
        assert.equal(anchor.hidden, false);
        const target = new URL(anchor.href);
        assert.equal(target.origin, "https://psvitaalive-accounts-beta.juanpinzon500.workers.dev");
        assert.equal(target.pathname, "/beta/");
        assert.equal(target.searchParams.get("from"), "store-preview");
        assert.equal(target.searchParams.get("title_id"), expected);
        assert.equal(target.hash, "");
    }
});
