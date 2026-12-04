// PSVitaAlive Community API 0.0.5 — public read-only API plus protected synthetic self-test.
// Single file for dashboard deployment. No embedded credentials or public write routes.
const VERSION = "0.0.5";
const MAX_IDS = 25;
// Links opened from external apps may carry analytics parameters.
// Ignore only these known nonfunctional keys, never use them in SQL.
const TRACKING_KEYS = new Set(["utm_source", "utm_medium", "utm_campaign",
  "utm_content", "utm_term", "utm_id"]);
const WEB_ORIGIN = "https://vegettosan.github.io";
const STATS_SQL = "SELECT a.id, s.downloads_completed, s.web_download_clicks, " +
  "s.download_requests, s.update_downloads, s.game_data_downloads, " +
  "s.installations_completed, s.comments_count, s.stars_1, s.stars_2, " +
  "s.stars_3, s.stars_4, s.stars_5, s.updated_at " +
  "FROM apps a JOIN app_stats s ON s.app_id=a.id WHERE a.active=1 AND a.id IN ";

function json(request, body, status = 200, cache = false, extra = {}) {
  const headers = new Headers({
    "Cache-Control": cache ? "public, max-age=60" : "no-store",
    "X-Content-Type-Options": "nosniff",
    "Vary": "Origin",
    ...extra
  });
  if (request.headers.get("Origin") === WEB_ORIGIN) {
    headers.set("Access-Control-Allow-Origin", WEB_ORIGIN);
  }
  return Response.json(body, {status, headers});
}

function validId(id) {
  return typeof id === "string" && id.length >= 1 && id.length <= 128 &&
    id.trim() === id && !/[\u0000-\u001f\u007f]/u.test(id);
}

function serialize(row) {
  const histogram = [row.stars_1, row.stars_2, row.stars_3, row.stars_4, row.stars_5];
  const count = histogram.reduce((a, b) => a + b, 0);
  return {
    id: row.id,
    downloads_completed: row.downloads_completed,
    web_download_clicks: row.web_download_clicks,
    download_requests: row.download_requests,
    update_downloads: row.update_downloads,
    game_data_downloads: row.game_data_downloads,
    installations_completed: row.installations_completed,
    comments_count: row.comments_count,
    ratings_count: count,
    average_rating: count ? Math.round(histogram.reduce((n, v, i) => n + v * (i + 1), 0) / count * 100) / 100 : null,
    rating_histogram: histogram,
    updated_at: row.updated_at
  };
}

// Incoming HTTP POSTs may expose a non-null stream containing zero bytes.
// Never buffer an arbitrary request body; reject on the first nonempty chunk.
async function emptyPilotBody(request) {
  const length = request.headers.get("Content-Length");
  if (length !== null && !/^0+$/.test(length)) return false;
  if (request.body === null) return true;
  let reader;
  try {
    reader = request.body.getReader();
    // Bound empty chunks as well; network streams normally finish immediately.
    for (let i = 0; i < 16; i++) {
      const {done, value} = await reader.read();
      if (done) return true;
      if (!(value instanceof Uint8Array) || value.byteLength !== 0) break;
    }
    await reader.cancel();
    return false;
  } catch {
    return false;
  } finally {
    if (reader) reader.releaseLock();
  }
}

// Fixed development-only self-test; never accepts a real app or arbitrary SQL.
async function pilot(request, env, url) {
  if (typeof env.COMMUNITY_PILOT_TOKEN !== "string" ||
      !/^[0-9a-f]{64}$/.test(env.COMMUNITY_PILOT_TOKEN))
    return json(request, {error: "Not found"}, 404);
  if (request.method !== "POST")
    return json(request, {error: "Method not allowed"}, 405, false, {Allow: "POST"});
  const auth = request.headers.get("Authorization") || "";
  const match = /^Bearer ([0-9a-f]{64})$/.exec(auth);
  if (!match) return json(request, {error: "Unauthorized"}, 401);
  let diff = 0;
  for (let i = 0; i < 64; i++) diff |= match[1].charCodeAt(i) ^ env.COMMUNITY_PILOT_TOKEN.charCodeAt(i);
  if (diff !== 0) return json(request, {error: "Unauthorized"}, 401);
  if (url.search || !(await emptyPilotBody(request)))
    return json(request, {error: "Pilot accepts no parameters or body"}, 400);
  const id = "__community_pilot__" + crypto.randomUUID();
  const tid = "PILOT-" + crypto.randomUUID();
  const event = (key, kind, source = "vita") => env.DB.prepare(
    "INSERT INTO download_events(event_id,app_id,event_type,source) VALUES (?,?,?,?) ON CONFLICT(event_id) DO NOTHING"
  ).bind(id + "-" + key, id, kind, source);
  try {
    // One D1 batch = one transaction. Fixture is created and removed inside it.
    // Plain INSERT prevents any existing row from being overwritten.
    const p = (sql, ...args) => env.DB.prepare(sql).bind(...args);
    const results = await env.DB.batch([
      p("INSERT INTO apps(id,title_id,catalog_revision) VALUES (?,?,?)", id, tid, "pilot"),
      p("INSERT INTO app_stats(app_id) VALUES (?)", id),
      event("app", "app_completed"),
      event("app", "app_completed"),
      event("update", "update_completed"),
      event("data", "game_data_completed"),
      event("install", "installation_completed"),
      event("request", "download_requested"),
      event("web", "web_click", "web"),
      event("bgdl", "bgdl_handoff"),
      event("app", "game_data_completed"),
      p("SELECT downloads_completed,update_downloads,game_data_downloads,installations_completed,download_requests,web_download_clicks,comments_count,stars_1,stars_2,stars_3,stars_4,stars_5 FROM app_stats WHERE app_id=?", id),
      p("SELECT COUNT(*) AS total FROM download_events WHERE app_id=?", id),
      p("DELETE FROM download_events WHERE app_id=?", id),
      p("DELETE FROM app_stats WHERE app_id=?", id),
      p("DELETE FROM apps WHERE id=?", id),
      p("SELECT (SELECT COUNT(*) FROM apps WHERE id=?) + (SELECT COUNT(*) FROM app_stats WHERE app_id=?) + (SELECT COUNT(*) FROM download_events WHERE app_id=?) AS total", id, id, id)
    ]);
    if (results.length !== 17 || results.some(r => r.success !== true)) throw new Error();
    const stats = results[11].results[0];
    const events = results[12].results[0].total;
    const remaining = results[16].results[0].total;
    const passed = stats && stats.downloads_completed === 2 && stats.update_downloads === 1 &&
      stats.game_data_downloads === 1 && stats.installations_completed === 1 &&
      stats.download_requests === 1 && stats.web_download_clicks === 1 &&
      stats.comments_count === 0 && [1,2,3,4,5].every(i => stats["stars_"+i] === 0) &&
      events === 7 && remaining === 0;
    return json(request, {status: passed ? "passed" : "failed", synthetic_test: true,
      counters: stats, unique_events: events, remaining_fixture_rows: remaining}, passed ? 200 : 503);
  } catch {
    return json(request, {status:"failed", error:"Pilot transaction unavailable"}, 503);
  }
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.pathname === "/v1/internal/download-pilot") return pilot(request, env, url);
    const single = /^\/v1\/apps\/([^/]+)\/stats$/.exec(url.pathname);
    const batch = url.pathname === "/v1/apps/stats";
    const health = url.pathname === "/v1/health";
    if (!single && !batch && !health)
      return json(request, {error: "Not found"}, 404);
    if (request.method !== "GET")
      return json(request, {error: "Method not allowed"}, 405, false, {Allow: "GET"});
    if (health) {
      try {
        const result = await env.DB.prepare("SELECT 1 AS ok").first();
        if (result?.ok !== 1) throw new Error("Database unavailable");
        return json(request, {service: "PSVitaAlive Community API", version: VERSION,
          environment: "development", status: "online", database: "connected"});
      } catch {
        return json(request, {status: "degraded", database: "unavailable"}, 503);
      }
    }
    let ids;
    try {
      if (url.search.length > 8192) throw new Error();
      const params = new URLSearchParams(url.search);
      for (const key of TRACKING_KEYS) params.delete(key);
      if (single) {
        if ([...params.keys()].length) throw new Error();
        ids = [decodeURIComponent(single[1])];
      } else {
        // Repeated ids parameters avoid ambiguity in IDs containing commas.
        if ([...params.keys()].some(key => key !== "id")) throw new Error();
        ids = params.getAll("id");
      }
      if (!ids.length || ids.length > MAX_IDS || !ids.every(validId)) throw new Error();
      ids = [...new Set(ids)];
    } catch {
      return json(request, {error: "Invalid app IDs", max_ids: MAX_IDS}, 400);
    }
    try {
      const query = STATS_SQL + "(" + ids.map(() => "?").join(",") + ")";
      const result = await env.DB.prepare(query).bind(...ids).all();
      if (result.success !== true || !Array.isArray(result.results)) throw new Error();
      const byId = new Map(result.results.map(row => [row.id, serialize(row)]));
      if (single) {
        const stats = byId.get(ids[0]);
        if (!stats) return json(request, {error: "Stats not found"}, 404);
        return json(request, stats, 200, true);
      }
      return json(request, {
        apps: ids.filter(id => byId.has(id)).map(id => byId.get(id)),
        missing_ids: ids.filter(id => !byId.has(id))
      }, 200, true);
    } catch {
      return json(request, {error: "Statistics unavailable"}, 503);
    }
  }
};
