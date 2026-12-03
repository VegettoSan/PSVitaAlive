const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

class Element {
    constructor(tag) {
        this.tagName = tag;
        this.children = [];
        this.attributes = {};
        this.classList = { add() {} };
    }
    appendChild(child) { this.children.push(child); return child; }
    setAttribute(name, value) { this.attributes[name] = value; }
    addEventListener() {}
    find(className) {
        if (this.className === className) return this;
        for (const child of this.children) {
            const match = child.find(className);
            if (match) return match;
        }
        return null;
    }
}

const context = vm.createContext({
    document: { createElement: tag => new Element(tag) },
    getAuthorsByIds: () => [],
    getCategoryById: () => null
});
for (const filename of ["catalog-schema-v2.js", "components.js"]) {
    vm.runInContext(fs.readFileSync(path.join(__dirname, "../js", filename), "utf8"), context);
}
const types = item => Array.from(context.getCardContentTypes(item));
const link = (type, url = "https://example.com/file.zip") => ({ type, url });

assert.deepEqual(types({}), []);
assert.deepEqual(types(null), []);
assert.deepEqual(types({ links: null }), []);
assert.deepEqual(types({ links: [null, {}, link("Game Files", ""), link("Data Files", "  "), { name: "DLC", url: "https://example.com" }] }), []);
assert.deepEqual(types({ links: [link("Download"), link("Mirror"), link("Repository"), link("Official Website")] }), []);
const mixed = { links: [
    link("DLCs"), link(" data-file "), link("Game Files"), link("GAMEFILES"),
    link("patch"), link("updates"), link("mod_pack"), link("Plugin"),
    link("Mod"), link("DLC")
] };
const expected = ["Game Files", "Data Files", "DLC", "Updates", "Mods", "Plugins"];
assert.deepEqual(types(mixed), expected);
const compact = context.PSVitaAliveCatalogSchemaV2.toV2(mixed);
assert.deepEqual(types(compact), expected);
assert.deepEqual(types(context.PSVitaAliveCatalogSchemaV2.toV1(compact)), expected);

for (const render of [context.renderAppCard, context.renderOfficialGameCard]) {
    const card = render({ id: "example", title_id: "EXAM00001", name: "Test", ...mixed });
    const row = card.find("app-card-content-badges");
    assert.ok(row);
    assert.equal(row.attributes["aria-label"], "Additional content available");
    assert.deepEqual(row.children.map(badge => badge.textContent), expected);
    const content = card.find("app-card-content");
    assert.ok(content.children.indexOf(row) < content.children.indexOf(card.find("app-card-meta")));
    const emptyCard = render({ id: "example", title_id: "EXAM00001", links: [link("Download")] });
    assert.equal(emptyCard.find("app-card-content-badges"), null);
}
console.log("Card content badge tests passed");
