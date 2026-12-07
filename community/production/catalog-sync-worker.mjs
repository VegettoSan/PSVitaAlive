// Isolated administrative endpoint. No credentials are shared with Accounts clients.
const ISSUER = "https://token.actions.githubusercontent.com";
const JWKS = ISSUER + "/.well-known/jwks";
const REPO = "VegettoSan/PSVitaAlive";
const REF = "refs/heads/main";
const AUDIENCE = "urn:psvitaalive:catalog-sync";
const WORKFLOW = REPO + "/.github/workflows/sync-production-accounts-catalog.yml@" + REF;
const SCOPE = "production-accounts-v1";
const GUARD = "EXISTS(SELECT 1 FROM accounts_scope WHERE singleton=1 AND purpose='production-accounts-v1')";
const MAX_BYTES = 3 * 1024 * 1024;
const MAX_ROWS = 10000;
const MAX_SCAN = 20000;
const MAX_CHANGES = 300;
const PAGE = 500;
const CHUNK = 25; // D1 permits 100 bound parameters per SQL statement.
const ID = /^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/;
const TITLE = /^[A-Za-z0-9][A-Za-z0-9._ -]{0,127}$/;
const PLATFORM = /^(psvita|psp|ps1)\./i;
const decoder = new TextDecoder("utf-8", { fatal: true });
const encoder = new TextEncoder();

function bytes(part) {
  if (!/^[A-Za-z0-9_-]+$/.test(part) || part.length % 4 === 1) throw Error("invalid JWT");
  const padded = part.replace(/-/g, "+").replace(/_/g, "/") + "=".repeat((4 - part.length % 4) % 4);
  return Uint8Array.from(atob(padded), c => c.charCodeAt(0));
}

function json(data, status = 200) {
  return new Response(JSON.stringify(data), {
    status,
    headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-store" },
  });
}

function fail(error, status) {
  return json({ ok: false, error }, status);
}

async function readBody(request) {
  if (!/^application\/json(?:\s*;|$)/i.test(request.headers.get("content-type") || "")) throw Error("content type");
  const declared = request.headers.get("content-length");
  if (declared !== null && (!/^\d+$/.test(declared) || Number(declared) > MAX_BYTES)) throw Error("size");
  if (!request.body) throw Error("no body");
  const reader = request.body.getReader();
  let size = 0;
  let raw = "";
  const utf8 = new TextDecoder("utf-8", { fatal: true });
  try {
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      size += value.byteLength;
      if (size > MAX_BYTES) throw Error("size");
      raw += utf8.decode(value, { stream: true });
    }
    return raw + utf8.decode();
  } catch (e) {
    await reader.cancel().catch(() => {});
    throw e;
  } finally {
    reader.releaseLock();
  }
}

async function validateBody(body) {
  if (!body || typeof body !== "object" || Object.keys(body).sort().join(",") !== "apply,revision,rows" ||
      typeof body.apply !== "boolean" || typeof body.revision !== "string" || !/^[0-9a-f]{64}$/.test(body.revision) ||
      !Array.isArray(body.rows) || !body.rows.length || body.rows.length > MAX_ROWS) throw Error("shape");
  const refs = new Map();
  const titles = new Set();
  for (const row of body.rows) {
    if (!Array.isArray(row) || row.length !== 2) throw Error("row");
    const [id, title] = row;
    if (typeof id !== "string" || !ID.test(id) || /[^\x20-\x7e]/.test(id) ||
        typeof title !== "string" || /[^\x20-\x7e]/.test(title) ||
        (PLATFORM.test(id) ? title !== "catalog:" + id : !TITLE.test(title))) throw Error("identity");
    const key = title.toUpperCase();
    if (refs.has(id) || titles.has(key)) throw Error("duplicate");
    refs.set(id, title);
    titles.add(key);
  }
  // Construct the map serialization in Python's ASCII lexicographic order,
  // including numeric-only key names (JS objects reorder those).
  const keys = [...refs.keys()].sort();
  const canonical = "{" + keys.map(id => JSON.stringify(id) + ":" + JSON.stringify(refs.get(id))).join(",") + "}";
  const checksum = await crypto.subtle.digest("SHA-256", encoder.encode(canonical));
  const hex = Array.from(new Uint8Array(checksum), b => b.toString(16).padStart(2, "0")).join("");
  if (hex !== body.revision) throw Error("revision");
  return { refs, revision: hex, apply: body.apply };
}

function* groups(ids) {
  for (let i = 0; i < ids.length; i += CHUNK) yield ids.slice(i, i + CHUNK);
}

function statement(db, sql, args = []) {
  const query = db.prepare(sql);
  return args.length ? query.bind(...args) : query;
}

async function all(query) {
  const result = await query.all();
  if (!result.success || !Array.isArray(result.results)) throw Error("invalid D1 result");
  return result.results;
}

const READ = "SELECT a.id,a.title_id,a.active,s.app_id IS NOT NULL AS has_stats FROM apps a " +
  "LEFT JOIN app_stats s ON s.app_id=a.id";

async function synchronize(db, { refs, revision, apply }) {
  const marker = await all(statement(db, "SELECT purpose FROM accounts_scope WHERE singleton=1"));
  if (marker.length !== 1 || marker[0].purpose !== SCOPE) return fail("invalid_database_scope", 503);
  const existing = new Map();
  const byTitle = new Set();
  let cursor = "";
  for (;;) {
    const rows = await all(statement(db, READ + " WHERE a.id>? ORDER BY a.id LIMIT ?", [cursor, PAGE]));
    if (existing.size + rows.length > MAX_SCAN) return fail("database_scan_limit", 409);
    for (const row of rows) {
      existing.set(row.id, row);
      byTitle.add(row.title_id.toUpperCase());
    }
    if (rows.length < PAGE) break;
    const next = rows.at(-1).id;
    if (next === cursor) throw Error("non-progressing scan");
    cursor = next;
  }
  const fresh = [], stats = [];
  let skipped = 0;
  for (const [id, title] of refs) {
    const row = existing.get(id);
    if (row) {
      if (row.title_id.toUpperCase() !== title.toUpperCase() || row.active !== 1) skipped++;
      else if (!row.has_stats) stats.push(id);
    } else if (byTitle.has(title.toUpperCase())) skipped++;
    else {
      fresh.push(id);
      stats.push(id);
    }
  }
  if (stats.length > MAX_CHANGES) return fail("catalog_change_limit", 409);
  if (apply && stats.length) {
    const batch = [];
    const cte = ids => "WITH candidates(id,title_id) AS (VALUES " + ids.map(() => "(?,?)").join(",") + ") ";
    const args = ids => ids.flatMap(id => [id, refs.get(id)]);
    for (const ids of groups(fresh)) {
      batch.push(statement(db, cte(ids) + "INSERT INTO apps(id,title_id,catalog_revision,active) " +
        "SELECT id,title_id,?,1 FROM candidates WHERE " + GUARD + " ON CONFLICT DO NOTHING", [...args(ids), revision]));
    }
    for (const ids of groups(stats)) {
      batch.push(statement(db, cte(ids) + "INSERT INTO app_stats(app_id) " +
        "SELECT a.id FROM candidates c JOIN apps a ON a.id=c.id AND a.title_id=c.title_id COLLATE NOCASE " +
        "WHERE a.active=1 AND " + GUARD + " ON CONFLICT(app_id) DO NOTHING", args(ids)));
    }
    const results = await db.batch(batch);
    if (results.length !== batch.length || results.some(result => !result.success)) throw Error("batch failure");
    for (const ids of groups(stats)) {
      const checked = await all(statement(db, READ + " WHERE a.id IN (" + ids.map(() => "?").join(",") + ")", ids));
      if (checked.length !== ids.length || checked.some(row => row.active !== 1 || !row.has_stats ||
          row.title_id.toUpperCase() !== refs.get(row.id)?.toUpperCase())) throw Error("verification failure");
    }
  }
  return json({ ok: true, new_apps: fresh.length, missing_stats: stats.length, skipped, applied: apply });
}

const MAC_CONTEXT = "psvitaalive-accounts-catalog-sync-v1\n";
async function verifyScopedSignature(raw, signature, at, key){
  const material = Uint8Array.from(key.match(/../g), digit => parseInt(digit,16));
  const mac = Uint8Array.from(signature.match(/../g), digit => parseInt(digit,16));
  const imported = await crypto.subtle.importKey("raw", material, {name:"HMAC",hash:"SHA-256"},false,["verify"]);
  return crypto.subtle.verify("HMAC", imported, mac, encoder.encode(MAC_CONTEXT+at+"\n"+raw));
}

export function buildCatalogSync({ fetcher = (url, options) => fetch(url, options), clock = () => Math.floor(Date.now() / 1000) } = {}) {
  let cache;
  // Cache settled values only; Cloudflare request-scoped I/O cannot be
  // awaited in another concurrent request. A miss won't force a refresh.
  async function jwks(now) {
    if (cache && now < cache.expires) {
      if (!cache.keys) throw Error("jwks unavailable");
      return cache.keys;
    }
    try {
      const response = await fetcher(JWKS, { redirect: "error", headers: {
        accept: "application/json", "user-agent": "PSVitaAlive catalog synchronization"
      } });
      if (!response.ok) {
        console.warn("Catalog sync identity provider HTTP status", response.status);
        throw Error("jwks unavailable");
      }
      const { keys } = await response.json();
      if (!Array.isArray(keys) || !keys.length || keys.length > 50) throw Error("jwks invalid");
      cache = { keys, expires: now + 120 };
      return keys;
    } catch (error) {
      console.warn("Catalog sync could not fetch issuer keys:", error instanceof Error ? error.name : "unknown");
      if (!cache?.keys || now >= cache.expires) cache = { expires: now + 10 };
      throw error;
    }
  }

  async function authorized(request) {
    const header = request.headers.get("authorization") || "";
    const token = /^Bearer ([A-Za-z0-9_.-]{1,8192})$/i.exec(header)?.[1];
    if (!token) return [401, "authorization_required"];
    const parts = token.split(".");
    if (parts.length !== 3 || parts.some(part => !part)) return [401, "invalid_token_format"];
    const [h, p, s] = parts;
    const jwtHeader = JSON.parse(decoder.decode(bytes(h)));
    const claims = JSON.parse(decoder.decode(bytes(p)));
    const now = clock();
    if (jwtHeader.alg !== "RS256" || typeof jwtHeader.kid !== "string" ||
        !/^[A-Za-z0-9_-]{1,256}$/.test(jwtHeader.kid) || jwtHeader.crit !== undefined ||
        claims.iss !== ISSUER || claims.aud !== AUDIENCE || claims.repository !== REPO ||
        claims.repository_id !== "1322416117" || claims.ref !== REF || claims.workflow_ref !== WORKFLOW ||
        !["workflow_dispatch", "repository_dispatch", "schedule", "push"].includes(claims.event_name) ||
        ![claims.exp, claims.iat, claims.nbf].every(Number.isSafeInteger) ||
        claims.exp <= now || claims.iat > now + 30 || claims.nbf > now + 30 ||
        claims.nbf >= claims.exp || claims.exp <= claims.iat || claims.exp - claims.iat > 600) return [401, "invalid_token_claims"];
    const signature = bytes(s);
    let keys;
    try {
      keys = (await jwks(now)).filter(key => key && key.kid === jwtHeader.kid && key.kty === "RSA" &&
        (key.use === undefined || key.use === "sig") && (key.alg === undefined || key.alg === "RS256"));
    } catch {
      return [503, "issuer_keys_unavailable"];
    }
    if (keys.length !== 1) return [401, "unknown_signing_key"];
    try {
      // Only pass RSA public parameters to WebCrypto. Ignore optional X.509
      // metadata; trust comes from the pinned issuer and exact key selection.
      const { kty, n, e } = keys[0];
      const key = await crypto.subtle.importKey("jwk", { kty, n, e }, { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" }, false, ["verify"]);
      return await crypto.subtle.verify("RSASSA-PKCS1-v1_5", key, signature, encoder.encode(h + "." + p))
        ? null : [401, "invalid_token_signature"];
    } catch {
      return [503, "signature_verification_unavailable"];
    }
  }

  return {
    async fetch(request, env) {
      const url = new URL(request.url);
      if (url.pathname !== "/sync" || url.search) return fail("not_found", 404);
      if (request.method !== "POST") return fail("method_not_allowed", 405);
      // Optional service-specific key: only verifies signatures for this one
      // additive endpoint. The key is not a Cloudflare or D1 credential.
      const signature = request.headers.get("X-PSVA-Sync-Signature");
      const at = request.headers.get("X-PSVA-Sync-Time");
      if(env.CATALOG_SYNC_SIGNING_KEY || signature!==null || at!==null){
        if(!/^[0-9a-f]{64}$/.test(env.CATALOG_SYNC_SIGNING_KEY||"") ||
           !/^[0-9a-f]{64}$/.test(signature||"") || !/^[1-9][0-9]{8,10}$/.test(at||"") ||
           Math.abs(clock()-Number(at))>120) return fail("invalid_scoped_signature",401);
      }else{
        const rejection = await authorized(request).catch(() => [401, "invalid_token_format"]);
        if (rejection) return fail(rejection[1], rejection[0]);
      }
      let raw, body;
      try {
        raw=await readBody(request);
      } catch {
        return fail("invalid_catalog",400);
      }
      if(signature!==null && !await verifyScopedSignature(raw,signature,at,env.CATALOG_SYNC_SIGNING_KEY).catch(()=>false))
        return fail("invalid_scoped_signature",401);
      try {
        body=await validateBody(JSON.parse(raw));
      } catch {
        return fail("invalid_catalog",400);
      }
      try {
        return await synchronize(env.DB, body);
      } catch {
        return fail("catalog_sync_failed", 503);
      }
    },
  };
}

export default buildCatalogSync();
