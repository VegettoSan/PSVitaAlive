import assert from "node:assert/strict";
import { createHash, createHmac, generateKeyPairSync, sign } from "node:crypto";
import { readFileSync } from "node:fs";
import { DatabaseSync } from "node:sqlite";
import test from "node:test";
import { buildCatalogSync } from "../production/catalog-sync-worker.mjs";

const NOW = 1800000000;
const { privateKey, publicKey } = generateKeyPairSync("rsa", { modulusLength: 2048 });
const jwk = { ...publicKey.export({ format: "jwk" }), kid: "known-key", alg: "RS256", use: "sig" };
const claim = {
  iss: "https://token.actions.githubusercontent.com",
  aud: "urn:psvitaalive:catalog-sync",
  repository: "VegettoSan/PSVitaAlive",
  repository_id: "1322416117",
  workflow_ref: "VegettoSan/PSVitaAlive/.github/workflows/sync-production-accounts-catalog.yml@refs/heads/main",
  ref: "refs/heads/main",
  event_name: "repository_dispatch",
  iat: NOW - 5, nbf: NOW - 305, exp: NOW + 295,
};
function token(claimOverrides = {}, headerOverrides = {}) {
  const encode = value => Buffer.from(JSON.stringify(value)).toString("base64url");
  const unsigned = encode({ alg: "RS256", kid: jwk.kid, ...headerOverrides }) + "." + encode({ ...claim, ...claimOverrides });
  return unsigned + "." + sign("RSA-SHA256", Buffer.from(unsigned), privateKey).toString("base64url");
}

function revision(rows) {
  const body = "{" + rows.slice().sort(([a], [b]) => a < b ? -1 : a > b ? 1 : 0)
    .map(pair => pair.map(JSON.stringify).join(":")).join(",") + "}";
  return createHash("sha256").update(body).digest("hex");
}
function payload(rows, apply = false) {
  return { rows, apply, revision: revision(rows) };
}

function harness(issuer = () => Response.json({ keys: [jwk] })) {
  const sqlite = new DatabaseSync(":memory:");
  sqlite.exec(readFileSync(new URL("../migrations/0001_initial.sql", import.meta.url), "utf8"));
  sqlite.exec("CREATE TABLE accounts_scope(singleton INTEGER PRIMARY KEY, purpose TEXT NOT NULL); " +
    "INSERT INTO accounts_scope VALUES(1,'production-accounts-v1');");
  let calls = 0;
  let fetches = 0;
  function prepared(sql, args) {
    return {
      run: () => sqlite.prepare(sql).run(...args),
      all: async () => ({ success: true, results: sqlite.prepare(sql).all(...args) }),
      bind: (...params) => prepared(sql, params),
    };
  }
  const DB = {
    prepare(sql) { calls++; return prepared(sql, []); },
    async batch(operations) {
      sqlite.exec("BEGIN");
      try {
        const results = operations.map(op => ({ success: true, meta: op.run() }));
        sqlite.exec("COMMIT");
        return results;
      } catch (error) {
        sqlite.exec("ROLLBACK");
        throw error;
      }
    },
  };
  const fetcher = async (url, options) => {
    fetches++;
    assert.equal(url, "https://token.actions.githubusercontent.com/.well-known/jwks");
    assert.equal(options.redirect, "error");
    return issuer();
  };
  const worker = buildCatalogSync({ fetcher, clock: () => NOW });
  function request(body, { bearer = token(), route = "/sync", method = "POST", type = "application/json", macHeaders = {}, appKey = "" } = {}) {
    const headers = { "Content-Type": type, ...macHeaders };
    if (bearer) headers.Authorization = "Bearer " + bearer;
    return worker.fetch(new Request("https://catalog-sync.example.test" + route, {
      method, headers, ...(method === "POST" ? { body: JSON.stringify(body) } : {}),
    }), { DB, CATALOG_SYNC_SIGNING_KEY: appKey });
  }
  return { sqlite, request, dbCalls: () => calls, fetches: () => fetches, DB };
}

test("verifies the issuer key and claims before any operation", async () => {
  const ctx = harness();
  const body = payload([["app", "ABCDE1234"]]);
  assert.equal((await ctx.request(body, { bearer: "" })).status, 401);
  for (const bad of [{ iss: "https://example.test" }, { aud: "not-sync" }, { repository_id: "other" },
    { repository: "attacker/PSVitaAlive" }, { ref: "refs/pull/5/merge" }, { workflow_ref: "different" },
    { event_name: "pull_request_target" }, { iat: NOW + 60 }, { nbf: NOW + 60 },
    { exp: NOW }, { exp: NOW + 3600 }]) {
    assert.equal((await ctx.request(body, { bearer: token(bad) })).status, 401);
  }
  assert.equal((await ctx.request(body, { bearer: token({}, { alg: "none" }) })).status, 401);
  const parts = token().split(".");
  parts[2] = Buffer.alloc(256, 0).toString("base64url");
  assert.equal((await ctx.request(body, { bearer: parts.join(".") })).status, 401);
  assert.equal((await ctx.request(body, { bearer: token({}, { kid: "unknown" }) })).status, 401);
  assert.equal(ctx.dbCalls(), 0);
  assert.equal(ctx.fetches(), 1);
  assert.equal((await ctx.request(body, { route: "/anything-else" })).status, 404);
  const options = await ctx.request(body, { method: "OPTIONS" });
  assert.equal(options.status, 405);
  assert.equal(options.headers.get("access-control-allow-origin"), null);
  assert.equal(ctx.dbCalls(), 0);
});

test("dry run and apply preserve conflicts, active state and existing counters", async () => {
  const ctx = harness();
  ctx.sqlite.exec("INSERT INTO apps(id,title_id,catalog_revision,active) VALUES " +
    "('old','OLD000001','original',1),('inactive','INA000001','original',0)," +
    "('same-id','DIFF00001','original',1),('same-title','COLLIDE01','original',1)," +
    "('repair','Repair ID ','original',1); INSERT INTO app_stats(app_id,comments_count) VALUES('old',9);");
  const rows = [
    ["200", "NUM000200"], ["1000", "NUM001000"], ["inactive", "INA000001"], ["same-id", "OTHER0001"],
    ["same-title-new", "collide01"], ["old", "old000001"], ["repair", "Repair ID "],
    ["psvita.newgame", "catalog:psvita.newgame"],
  ];
  let res = await ctx.request(payload(rows));
  assert.equal(res.status, 200);
  assert.deepEqual(await res.json(), { ok: true, new_apps: 3, missing_stats: 4, skipped: 3, applied: false });
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM apps").get().n, 5);
  res = await ctx.request(payload(rows, true));
  assert.equal(res.status, 200);
  assert.deepEqual(await res.json(), { ok: true, new_apps: 3, missing_stats: 4, skipped: 3, applied: true });
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM app_stats").get().n, 5);
  assert.equal(ctx.sqlite.prepare("SELECT comments_count FROM app_stats WHERE app_id='old'").get().comments_count, 9);
  assert.equal(ctx.sqlite.prepare("SELECT active FROM apps WHERE id='inactive'").get().active, 0);
  assert.equal(ctx.sqlite.prepare("SELECT title_id FROM apps WHERE id='same-id'").get().title_id, "DIFF00001");
  assert.equal(ctx.sqlite.prepare("SELECT catalog_revision FROM apps WHERE id='repair'").get().catalog_revision, "original");
  assert.equal(ctx.sqlite.prepare("SELECT catalog_revision FROM apps WHERE id='200'").get().catalog_revision, revision(rows));
  res = await ctx.request(payload(rows, true));
  assert.deepEqual(await res.json(), { ok: true, new_apps: 0, missing_stats: 0, skipped: 3, applied: true });
});

test("invalid, oversized, or ambiguous catalog rejected before accessing D1", async () => {
  const ctx = harness();
  const malformed = [
    payload([]), payload([["ps1.title", "ABCDE1234"]]), payload([["title", "catalog:ps1.title"]]),
    payload([["bad/id", "ABCDE1234"]]), payload([["a", "ABCDE1234"], ["a", "ABCDE1235"]]),
    payload([["a", "ABCDE1234"], ["b", "abcde1234"]]), payload([["a\n", "ABCDE1234"]]),
    payload([["a", "b".repeat(3 * 1024 * 1024)]]),
    { ...payload([["app", "ABCDE1234"]]), revision: "0".repeat(64) },
  ];
  for (const body of malformed) {
    assert.equal((await ctx.request(body)).status, 400);
  }
  assert.equal(ctx.dbCalls(), 0);
});

test("wrong scope or too many changes stops before inserts", async () => {
  const ctx = harness();
  ctx.sqlite.exec("UPDATE accounts_scope SET purpose='test'");
  let res = await ctx.request(payload([["app", "ABCDE1234"]], true));
  assert.equal(res.status, 503);
  assert.equal((await res.json()).error, "invalid_database_scope");
  ctx.sqlite.exec("UPDATE accounts_scope SET purpose='production-accounts-v1'");
  res = await ctx.request(payload(Array.from({ length: 301 }, (_, i) => ["app" + i, "TID" + i]), true));
  assert.equal(res.status, 409);
  assert.equal((await res.json()).error, "catalog_change_limit");
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM apps").get().n, 0);
});

test("scope is required inside writes, and write verification fails when rows do not land", async () => {
  const ctx = harness();
  const batch = ctx.DB.batch;
  ctx.DB.batch = async ops => {
    ctx.sqlite.exec("UPDATE accounts_scope SET purpose='other'");
    return batch(ops);
  };
  const res = await ctx.request(payload([["app", "ABCDE1234"]], true));
  assert.equal(res.status, 503);
  assert.equal((await res.json()).error, "catalog_sync_failed");
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM apps").get().n, 0);
});

test("paginates through existing identities and verifies multiple write chunks", async () => {
  const ctx = harness();
  const already = ctx.sqlite.prepare("INSERT INTO apps(id,title_id,catalog_revision,active) VALUES(?,?,?,1)");
  const stats = ctx.sqlite.prepare("INSERT INTO app_stats(app_id) VALUES(?)");
  for (let i = 0; i < 515; i++) {
    const id = "current-" + String(i).padStart(4, "0");
    already.run(id, "EXIST" + i, "original");
    stats.run(id);
  }
  const rows = Array.from({ length: 51 }, (_, i) => ["new-" + i, "NEW" + i]);
  rows.push(["title-conflict", "EXIST514"]);
  const res = await ctx.request(payload(rows, true));
  assert.equal(res.status, 200);
  assert.deepEqual(await res.json(), { ok: true, new_apps: 51, missing_stats: 51, skipped: 1, applied: true });
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM app_stats").get().n, 566);
});

test("reports bounded diagnostics for issuer outage, unknown key, and failed signature without touching D1", async () => {
  const body = payload([["app", "ABCDE1234"]]);
  const unavailable = harness(() => { throw Error("upstream internal details"); });
  const failure = await unavailable.request(body);
  assert.equal(failure.status, 503);
  assert.deepEqual(await failure.json(), { ok: false, error: "issuer_keys_unavailable" });
  assert.equal(unavailable.dbCalls(), 0);
  const invalidKey = harness(() => Response.json({ keys: [{ ...jwk, n: undefined }] }));
  const malformed = await invalidKey.request(body);
  assert.equal(malformed.status, 503);
  assert.deepEqual(await malformed.json(), { ok: false, error: "signature_verification_unavailable" });
  assert.equal(invalidKey.dbCalls(), 0);
  const ctx = harness();
  const unknown = await ctx.request(body, { bearer: token({}, { kid: "unknown" }) });
  assert.equal(unknown.status, 401);
  assert.deepEqual(await unknown.json(), { ok: false, error: "unknown_signing_key" });
  const parts = token().split(".");
  parts[2] = Buffer.alloc(256, 0).toString("base64url");
  const badSignature = await ctx.request(body, { bearer: parts.join(".") });
  assert.equal(badSignature.status, 401);
  assert.deepEqual(await badSignature.json(), { ok: false, error: "invalid_token_signature" });
  assert.equal(ctx.dbCalls(), 0);
});

test("an endpoint-scoped app key requires its exact short-lived body signature", async () => {
  const ctx = harness(() => { throw Error("OIDC should not be called here"); });
  const body = payload([["app", "ABCDE1234"]], true);
  const key = "12".repeat(32);
  const headersFor = (timestamp, signedBody) => {
    const signature = createHmac("sha256", Buffer.from(key,"hex")).update(
      "psvitaalive-accounts-catalog-sync-v1\n"+timestamp+"\n"+JSON.stringify(signedBody)).digest("hex");
    return { "X-PSVA-Sync-Time": String(timestamp), "X-PSVA-Sync-Signature": signature };
  };
  for (const [stamp, provided, actual] of [
    [NOW-121, key, body], [NOW+121, key, body], [NOW, "23".repeat(32), body],
    [NOW, key, payload([["other","ABCDE1235"]], true)],
  ]) {
    const denied = await ctx.request(actual,{bearer:"",macHeaders:headersFor(stamp,body),appKey:provided});
    assert.equal(denied.status,401);
  }
  assert.equal(ctx.dbCalls(), 0);
  assert.equal(ctx.fetches(), 0);
  const accepted=await ctx.request(body,{bearer:"",macHeaders:headersFor(NOW,body),appKey:key});
  assert.equal(accepted.status,200);
  assert.equal((await accepted.json()).applied,true);
  assert.equal(ctx.sqlite.prepare("SELECT count(*) AS n FROM app_stats").get().n,1);
});
