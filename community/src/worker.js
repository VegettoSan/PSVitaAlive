// PSVitaAlive Community API 0.0.1 — health-only development endpoint.
// Reference copy of the code provided for the Cloudflare dashboard.
// No authentication or public mutation endpoints yet.
export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.pathname !== "/v1/health") {
      return Response.json({ error: "Not found" }, { status: 404 });
    }
    if (request.method !== "GET") {
      return Response.json({ error: "Method not allowed" },
        { status: 405, headers: { Allow: "GET" } });
    }
    try {
      const result = await env.DB.prepare("SELECT 1 AS ok").first();
      if (result?.ok !== 1) throw new Error("Database unavailable");
      return Response.json({
        service: "PSVitaAlive Community API",
        version: "0.0.1",
        environment: "development",
        status: "online",
        database: "connected"
      });
    } catch {
      return Response.json({ status: "degraded", database: "unavailable" },
        { status: 503 });
    }
  }
};
