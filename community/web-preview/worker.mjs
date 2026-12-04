// Optional, separate development-only preview. Never deploy onto production.
const LIVE_READ_API = "https://api-psvitaalive.vegettosandev.com";
const publicRead = /^\/v1\/(?:apps\/(?:[^/]+)\/(?:comments|stats)|comments\/[^/]+\/replies)$/;
const headers = {"Cache-Control": "no-store", "X-Robots-Tag": "noindex, nofollow"};
export default {
    async fetch(request, env) {
        const url = new URL(request.url);
        if (request.method !== "GET") return new Response("Read only", {status: 405, headers});
        if (!url.pathname.startsWith("/v1/")) {
            if (url.pathname === "/") {
                return new Response(null, {status: 302, headers: {
                    ...headers, Location: "/app.html?title_id=DBTB01178"
                }});
            }
            const asset = await env.ASSETS.fetch(request);
            const finalHeaders = new Headers(asset.headers);
            finalHeaders.set("X-Robots-Tag", "noindex, nofollow");
            return new Response(asset.body, {status: asset.status, headers: finalHeaders});
        }
        if (!publicRead.test(url.pathname) || url.search.length > 2048) {
            return new Response("Not found", {status: 404, headers});
        }
        try {
            // Forward neither headers nor credentials. No writes, redirects or arbitrary hosts.
            const upstream = new Request(LIVE_READ_API + url.pathname + url.search, {
                method: "GET", redirect: "manual", headers: {Accept: "application/json"}
            });
            const reply = await env.COMMUNITY_READ.fetch(upstream);
            if (reply.status >= 300 && reply.status <= 399) throw new Error("Unexpected upstream redirect");
            const responseHeaders = new Headers({
                ...headers, "Content-Type": "application/json; charset=utf-8",
                "X-Content-Type-Options": "nosniff"
            });
            if (reply.headers.get("X-PSVA-Preview") === "synthetic") {
                responseHeaders.set("X-PSVA-Preview", "synthetic");
            }
            return new Response(reply.body, {status: reply.status, headers: responseHeaders});
        } catch {
            return Response.json({error: "Community read unavailable"}, {status: 503, headers});
        }
    }
};
