"use strict";

const { test } = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const dir = __dirname;
const source = fs.readFileSync(path.join(dir, "app-generator.js"), "utf8");
const page = fs.readFileSync(path.join(dir, "index.html"), "utf8");

// Compile the entire production script. The actual browser DOM is not needed
// for this syntax check.
test("generator JavaScript is syntactically valid", () => {
    assert.doesNotThrow(() => new vm.Script(source, { filename: "app-generator.js" }));
});

test("pre-release opt-in is visible and exported only when checked", () => {
    assert.match(page, /id="allow_prereleases"[^>]*type="checkbox"/);
    assert.ok(source.includes('if ($("allow_prereleases").checked) app.allow_prereleases = true;'));
    assert.ok(source.includes('$("allow_prereleases").checked = app.allow_prereleases === true;'));
});

function section(start, end) {
    const from = source.indexOf(start);
    const to = source.indexOf(end, from + start.length);
    assert.ok(from !== -1 && to !== -1, "Could not isolate " + start);
    return source.slice(from, to);
}

// Test production logic, not a duplicated whitelist or validation function.
// The real IIFE's startup loads remote catalogs, so isolate its pure parts.
const executable = [
    section("    const EXTRACT_PATH_TYPES = new Set([", "    const PLUGIN_SECTIONS = ["),
    section("    const SIZE_UNITS = [", "    function linkNeedsExtractPath(type) {"),
    section("    function linkNeedsExtractPath(type) {", "    /** Build Internal ID"),
    section("    function syncLinkExtractPathVisibility(row) {", "    async function loadJson(path) {"),
    section("    function collectLinks() {", "    function collectApp() {"),
    section("    function validateApp(app) {", "    function issueElement(target) {")
].join("\n");

let currentRows = [];
let screenshotRows = [];
const state = {
    ready: true, mode: "create", catalog: [],
    authors: [{ id: "dev" }],
    categories: [{ id: "games", subcategories: [{ id: "action" }] }]
};
const context = {
    state, URL,
    window: { isCreatedAuthor: () => false },
    validUrl: value => {
        try { return ["http:", "https:"].includes(new URL(value).protocol); }
        catch { return false; }
    },
    document: {
        getElementById: id => id === "title_id" ? { value: "GAME12345" } : null,
        querySelectorAll: selector => selector === ".link-item" ? currentRows :
            selector === ".screenshot-url" ? screenshotRows : []
    }
};
const api = vm.runInNewContext(executable +
    "\n({ parseSizeToBytes, bytesToValueUnit, parseLegacySizeField, linkNeedsExtractPath, linkSupportsSize, syncLinkExtractPathVisibility, collectLinks, validateApp })", context);

function visibilityRow(type) {
    const typeEl = { value: type };
    const input = { value: "ux0:data/", title: "" };
    const wrap = { hidden: false, style: {}, querySelector: () => input };
    const sizeWrap = { hidden: false, style: {} };
    const installedHint = { textContent: "" };
    const installedWrap = { hidden: false, style: {}, querySelector: () => installedHint };
    const pluginFields = { style: {} };
    const secSel = { value: "*KERNEL" };
    const custom = { style: {} };
    const elements = {
        ".link-type": typeEl, ".link-extract-wrap": wrap,
        ".link-plugin-fields": pluginFields, ".link-plugin-section": secSel,
        ".link-plugin-section-custom": custom, ".link-size-field": sizeWrap,
        ".link-installed-wrap": installedWrap
    };
    return {
        dataset: {}, typeEl, input, wrap, sizeWrap, installedWrap, pluginFields,
        querySelector: selector => elements[selector] || null,
        querySelectorAll: () => []
    };
}

test("only ZIP types and Plugin expose a destination", () => {
    for (const type of ["Data Files", "Game Files", "Mod", "Mod Pack", "Patch"]) {
        assert.equal(api.linkNeedsExtractPath(type), true, type);
        const row = visibilityRow(type);
        api.syncLinkExtractPathVisibility(row);
        assert.equal(row.wrap.hidden, false, type);
    }
    for (const type of ["Download", "PKG", "DLC", "Update", "Mirror",
        "Repository", "Official Website", "Documentation", "Issues", "Community", "Other"]) {
        assert.equal(api.linkNeedsExtractPath(type), false, type);
        const row = visibilityRow(type);
        api.syncLinkExtractPathVisibility(row);
        assert.equal(row.wrap.hidden, true, type);
        assert.equal(row.pluginFields.style.display, "none", type);
    }
    const plugin = visibilityRow("Plugin");
    api.syncLinkExtractPathVisibility(plugin);
    assert.equal(plugin.wrap.hidden, false);
    assert.equal(plugin.pluginFields.style.display, "");
});

test("size control is only available for downloadable links", () => {
    const downloadTypes = ["Download", "Mirror", "PKG", "DLC", "Update", "Patch",
        "Mod", "Mod Pack", "Data Files", "Game Files", "Plugin"];
    const informationalTypes = ["Repository", "Official Website", "Documentation", "Issues", "Community", "Other"];
    for (const type of downloadTypes) {
        assert.equal(api.linkSupportsSize(type), true, type);
        const row = visibilityRow(type);
        api.syncLinkExtractPathVisibility(row);
        assert.equal(row.sizeWrap.hidden, false, type);
    }
    for (const type of informationalTypes) {
        assert.equal(api.linkSupportsSize(type), false, type);
        const row = visibilityRow(type);
        api.syncLinkExtractPathVisibility(row);
        assert.equal(row.sizeWrap.hidden, true, type);
        assert.equal(row.sizeWrap.style.display, "none", type);
    }
    const row = visibilityRow("Download");
    api.syncLinkExtractPathVisibility(row);
    row.typeEl.value = "Community";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.sizeWrap.hidden, true);
    row.typeEl.value = "Game Files";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.sizeWrap.hidden, false);
});

test("ZIP and Plugin destinations survive type changes independently", () => {
    const row = visibilityRow("Download");
    api.syncLinkExtractPathVisibility(row);
    row.typeEl.value = "Data Files";
    api.syncLinkExtractPathVisibility(row);
    row.input.value = "ux0:app/GAME12345/";
    row.typeEl.value = "Plugin";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.input.value, "ur0:tai/");
    row.input.value = "ur0:tai/custom/";
    row.typeEl.value = "Game Files";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.input.value, "ux0:app/GAME12345/");
    row.typeEl.value = "Plugin";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.input.value, "ur0:tai/custom/");
    row.typeEl.value = "Repository";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.wrap.hidden, true);
});

function outputRow(type, url = "https://example.org/file.zip", extractPath = "ux0:data/", size = "", installedPaths = "", sizeUnit = "MB") {
    const elements = {
        ".link-type": { value: type }, ".link-name": { value: "Link" },
        ".link-url": { value: url }, ".link-size-value": { value: size },
        ".link-size-unit": { value: sizeUnit },
        ".link-extract-path": { value: extractPath },
        ".link-installed-paths": { value: installedPaths },
        ".link-plugin-section": { value: "*KERNEL" },
        ".link-plugin-section-custom": { value: "" },
        ".link-plugin-line": { value: "ur0:tai/sample.skprx" },
        ".link-plugin-required": { value: "true" },
        ".link-recommended": { checked: true }
    };
    return { querySelector: selector => elements[selector] || null };
}

test("unrelated links omit extract_path while Plugin retains its schema", () => {
    currentRows = [
        outputRow("Download"), outputRow("Mirror"), outputRow("Repository"),
        outputRow("Game Files", "https://example.org/data.zip", "ux0:app/GAME12345/"),
        outputRow("Plugin", "https://example.org/plugin.skprx", "ur0:tai/")
    ];
    const links = api.collectLinks();
    for (const index of [0, 1, 2]) {
        assert.equal(Object.hasOwn(links[index], "extract_path"), false);
    }
    assert.equal(links[3].extract_path, "ux0:app/GAME12345/");
    assert.equal(links[4].extract_path, "ur0:tai/");
    assert.equal(links[4].section, "*KERNEL");
    assert.equal(links[4].line, "ur0:tai/sample.skprx");
    assert.equal(links[4].required, true);
});

test("per-link size is emitted only for downloadable types, even when hidden fields contain data", () => {
    currentRows = [
        outputRow("Repository", "https://example.org/source", "", "12"),
        outputRow("Community", "https://example.org/chat", "", "13"),
        outputRow("Download", "https://example.org/main.vpk", "", "14"),
        outputRow("Mirror", "https://example.org/mirror.vpk", "", "15"),
        outputRow("Plugin", "https://example.org/plugin.skprx", "ur0:tai/", "16")
    ];
    const links = api.collectLinks();
    assert.equal(Object.hasOwn(links[0], "size"), false);
    assert.equal(Object.hasOwn(links[1], "size"), false);
    assert.equal(links[2].size, 14 * 1048576);
    assert.equal(links[3].size, 15 * 1048576);
    assert.equal(links[4].size, 16 * 1048576);
});

test("validation identifies the missing main size and correct link field", () => {
    currentRows = [outputRow("Download")];
    const app = {
        id: "example", title_id: "EXAM00001", name: "Example",
        description: "Short", long_description: "Full",
        author_ids: ["dev"], category_id: "games", subcategory_ids: ["action"],
        version: "1.0", version_date: "2026-10-24", requirements: "None",
        size: 1048576, status: "Verified",
        links: [{ type: "Download", name: "Link", url: "https://example.org/file.vpk" }]
    };
    assert.equal(api.validateApp(app).length, 0);
    const withData = { ...app, dr: 2, links: [...app.links, { type: "Game Files", name: "Game files", url: "https://example.org/data.zip", extract_path: "ux0:data/", installed_paths: ["example"] }] };
    assert.equal(api.validateApp(withData).length, 0);
    for (const dr of [0, -1, 1.5, 65536, NaN, "2"]) {
        assert.ok(api.validateApp({ ...withData, dr }).some(error => error.target === "dr"), String(dr));
    }
    assert.ok(api.validateApp({ ...app, dr: 2 }).some(error => error.target === "dr"));
    assert.ok(page.includes('id="dr"'));
    assert.ok(source.includes('if (drInput !== "") app.dr = Number(drInput);'));
    assert.ok(source.includes('$("dr").value = app.dr ?? "";'));
    assert.ok(api.validateApp({ ...app, size: 0 }).some(error => error.target === "size"));
    assert.ok(api.validateApp({ ...app, author_ids: [] }).some(error => error.target === "authors"));
    assert.ok(api.validateApp({ ...app, links: [{ ...app.links[0], url: "bad url" }] })
        .some(error => error.target === "link:0:url"));
    assert.ok(api.validateApp({ ...app, source_url: "not-a-url" })
        .some(error => error.target === "source_url"));
});

test("the page exposes jump targets, a bottom reset, and an export status", () => {
    for (const id of ["section-identity", "section-authors", "section-release",
        "section-media", "section-links", "validation-summary",
        "create-another", "download-status"]) {
        assert.ok(page.includes('id="' + id + '"'), id);
    }
    assert.ok(source.includes('navigateToIssue(button.dataset.target)'));
    assert.ok(source.includes('$("create-another").addEventListener("click", startNewApp)'));
});

test("installed_paths are emitted only for Game/Data Files and preserve alternatives", () => {
    currentRows = [
        outputRow("Game Files", "https://example.org/en.zip", "ux0:data/", "", "game"),
        outputRow("Game Files", "https://example.org/es.zip", "ux0:data/", "", "game"),
        outputRow("Data Files", "https://example.org/voices.zip", "ux0:data/", "", "game/voices\nconfig.dat"),
        outputRow("Data Files", "https://example.org/extra.zip", "ux0:data/", "", ""),
        outputRow("Download", "https://example.org/game.vpk", "", "", "should/not/export"),
        outputRow("Game Files", "https://example.org/embedded.zip", "ux0:app/", "", "should/not/export"),
        outputRow("Game Files", "https://example.org/embedded2.zip", "ux0:app/GAME12345/", "", "should/not/export")
    ];
    const rows = api.collectLinks();
    assert.deepEqual(Array.from(rows[0].installed_paths), ["game"]);
    assert.deepEqual(Array.from(rows[1].installed_paths), ["game"]);
    assert.deepEqual(Array.from(rows[2].installed_paths), ["game/voices", "config.dat"]);
    for (const i of [3, 4, 5, 6])
        assert.equal(Object.hasOwn(rows[i], "installed_paths"), false, String(i));
});

test("installed_paths visibility is conditional on Game/Data and extract_path", () => {
    const row = visibilityRow("Game Files");
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.installedWrap.hidden, false);
    row.input.value = "ux0:app/";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.installedWrap.hidden, true);
    row.input.value = "ux0:app/GAME12345/";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.installedWrap.hidden, true);
    row.typeEl.value = "Data Files";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.installedWrap.hidden, false);
    row.typeEl.value = "Repository";
    api.syncLinkExtractPathVisibility(row);
    assert.equal(row.installedWrap.hidden, true);
});

test("installed paths validation requires safe external Game Files on new apps", () => {
    const base = {
        id: "example", title_id: "GAME12345", name: "Example",
        description: "Short", long_description: "Full", author_ids: ["dev"],
        category_id: "games", subcategory_ids: ["action"],
        version: "1.0", version_date: "2026-10-24", requirements: "None",
        size: 1048576, status: "Verified"
    };
    const link = {type: "Game Files", name: "Game Files", url: "https://example.org/files.zip", extract_path: "ux0:data/"};
    assert.ok(api.validateApp({...base, links: [link]}).some(e => e.target === "link:0:installed"));
    assert.equal(api.validateApp({...base, links: [{...link, installed_paths: ["mygame"]}]}).length, 0);
    assert.equal(api.validateApp({...base, links: [{...link, extract_path: "ux0:app/"}]}).length, 0);
    assert.ok(api.validateApp({...base, links: [{...link, installed_paths: ["../bad"]}]}).some(e => e.target === "link:0:installed"));
    assert.ok(api.validateApp({...base, links: [{...link, installed_paths: ["game", "game"]}]}).some(e => e.target === "link:0:installed"));
    assert.equal(api.validateApp({...base, links: [{
        type: "Data Files", name: "Data Files", url: "https://example.org/extra.zip", extract_path: "ux0:data/"
    }]}).length, 0);
});

test("real size converter handles all four units and decimal inputs", () => {
    for (const [value, unit, bytes] of [
        ["52196822", "B", 52196822], ["1.5", "KB", 1536],
        ["2.4", "MB", 2516582], ["2.4", "GB", 2576980378],
        ["1.4", "GB", 1503238554], ["2,4", "GB", 2576980378]
    ]) assert.equal(api.parseSizeToBytes(value, unit), bytes);
    assert.equal(api.parseSizeToBytes("", "GB"), null);
    assert.equal(api.parseSizeToBytes("-1", "MB"), null);
});

test("imported integer sizes survive repeated imports and exports exactly", () => {
    for (const bytes of [
        0, 1, 1023, 1024, 1025, 1048575, 1048576, 1048577,
        52196822, 8719901, 1073741823, 1073741824, 1073741825,
        1503238554, 2576980378, 5905580032, Number.MAX_SAFE_INTEGER
    ]) {
        for (const original of [bytes, String(bytes)]) {
            let current = original;
            for (let cycle = 0; cycle < 20; cycle++) {
                const parts = api.parseLegacySizeField(current);
                current = api.parseSizeToBytes(parts.value, parts.unit);
                assert.equal(current, bytes, String(bytes));
            }
        }
    }
});

test("imported link sizes are exported exactly and manual edits still work", () => {
    const samples = [["Download", 52196822], ["Game Files", 1503238554],
        ["Data Files", 8719901], ["Mirror", 2576980378]];
    currentRows = samples.map(([type, bytes]) => {
        const parts = api.parseLegacySizeField(bytes);
        return outputRow(type, "https://example.org/file.zip", "ux0:data/",
            parts.value, "game", parts.unit);
    });
    const links = api.collectLinks();
    samples.forEach(([, bytes], i) => assert.equal(links[i].size, bytes));
    currentRows[1].querySelector(".link-size-value").value = "2.4";
    currentRows[1].querySelector(".link-size-unit").value = "GB";
    assert.equal(api.collectLinks()[1].size, 2576980378);
});
