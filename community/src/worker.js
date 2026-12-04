// PSVitaAlive Community API 0.0.3 — public read-only development pilot.
// Single file for dashboard deployment. No credentials or write routes.
const VERSION = "0.0.3";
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

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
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
