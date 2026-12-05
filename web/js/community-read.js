/* Anonymous community reader shared by app details and the development preview. */
(function (global) {
    "use strict";
    const PUBLIC_ORIGIN = "https://api-psvitaalive.vegettosandev.com";
    const ACCOUNTS_ORIGIN = "https://accounts.vegettosandev.com";
    const PAGE_SIZE = 6;
    const MAX_BYTES = 48 * 1024;
    const idOK = id => typeof id === "string" && id.length > 0 && id.length <= 128 &&
        id === id.trim() && !/[\u0000-\u001f\u007f]/u.test(id) && id !== "." && id !== "..";
    const cursorOK = cursor => typeof cursor === "string" && /^[A-Za-z0-9_-]{1,512}$/.test(cursor);
    const natural = value => Number.isSafeInteger(value) && value >= 0;
    const tests = id => /^psva-preview-/.test(id);

    function createReader({fetcher = global.fetch, root = PUBLIC_ORIGIN, route = "/v1"} = {}) {
        async function get(path, validate) {
            const controller = new AbortController();
            const timer = setTimeout(() => controller.abort(), 9000);
            try {
                const res = await fetcher(root + path, {
                    method: "GET", credentials: "omit", redirect: "error",
                    cache: "no-store", signal: controller.signal
                });
                if (res.status === 404) return null;
                if (!res.ok) throw new Error("Community read failed");
                const length = Number(res.headers.get("content-length"));
                if (length > MAX_BYTES) throw new Error("Community response too large");
                const body = await res.text();
                if (body.length > MAX_BYTES) throw new Error("Community response too large");
                return {
                    value: validate(JSON.parse(body)),
                    synthetic: res.headers.get("X-PSVA-Preview") === "synthetic"
                };
            } finally {
                clearTimeout(timer);
            }
        }

        function page(kind, id, cursor = null) {
            if (!idOK(id) || (cursor !== null && !cursorOK(cursor))) {
                throw new TypeError("Invalid community page scope");
            }
            const replies = kind === "replies";
            const base = replies ? route + "/comments/" : route + "/apps/";
            const path = base + encodeURIComponent(id) + "/" + kind + "?limit=" + PAGE_SIZE +
                (cursor ? "&cursor=" + encodeURIComponent(cursor) : "");
            return get(path, data => {
                if (data?.[replies ? "root_id" : "app_id"] !== id ||
                    !Array.isArray(data.items) || data.items.length > PAGE_SIZE ||
                    !(data.next_cursor === null || cursorOK(data.next_cursor)) ||
                    data.next_cursor !== null && (data.next_cursor === cursor || data.items.length === 0)) {
                    throw new Error("Invalid comment page");
                }
                for (const row of data.items) {
                    if (!idOK(row?.id) || typeof row.author !== "string" || !row.author ||
                        row.author.length > 160 || typeof row.body !== "string" || !row.body ||
                        row.body.length > 2000 || !natural(row.created_at) ||
                        (!replies && !natural(row.reply_count))) {
                        throw new Error("Invalid community comment");
                    }
                }
                return data;
            });
        }

        return {
            comments: (id, cursor) => page("comments", id, cursor),
            replies: (id, cursor) => page("replies", id, cursor),
            ratings(id) {
                if (!idOK(id)) throw new TypeError("Invalid community application");
                return get(route + "/apps/" + encodeURIComponent(id) + "/stats", data => {
                    if (data?.id !== id || !natural(data.ratings_count) ||
                        !Array.isArray(data.rating_histogram) || data.rating_histogram.length !== 5 ||
                        !data.rating_histogram.every(natural) ||
                        data.rating_histogram.reduce((sum, n) => sum + n, 0) !== data.ratings_count ||
                        (data.ratings_count === 0 ? data.average_rating !== null :
                            !Number.isFinite(data.average_rating) || data.average_rating < 1 || data.average_rating > 5)) {
                        throw new Error("Invalid community ratings");
                    }
                    return data;
                });
            }
        };
    }

    function mount(appId, panel, reader, titleId) {
        if (!panel || !idOK(appId)) return;
        const production = global.PSVITAALIVE_CONFIG?.communityReleaseEnabled === true;
        const preview = global.PSVITAALIVE_CONFIG?.communityPreviewSameOrigin === true;
        if (production === preview) return;
        reader ??= preview ? createReader({root: ""})
            : createReader({root: ACCOUNTS_ORIGIN, route: "/v1/accounts"});
        const doc = panel.ownerDocument;
        const find = id => panel.querySelector("#" + id);
        const participate = find("community-participate");
        if (participate && production && /^[-a-z0-9_]{1,128}$/i.test(appId)) {
            const accounts = new URL("/account/", ACCOUNTS_ORIGIN);
            if (typeof titleId === "string" && /^[a-z0-9]{9}$/i.test(titleId)) {
                accounts.searchParams.set("title_id", titleId.toUpperCase());
            }
            accounts.searchParams.set("app_id", appId);
            participate.href = accounts.href;
            participate.hidden = false;
        }
        const node = (tag, cls, value) => {
            const result = doc.createElement(tag);
            if (cls) result.className = cls;
            // User text never enters an HTML, URL or CSS context.
            if (value !== undefined) result.textContent = value;
            return result;
        };
        const markTest = () => { find("community-synthetic").hidden = false; };
        const comment = (row, replies) => {
            const li = node("li", replies ? "community-comment community-comment-reply" : "community-comment");
            const content = node("div", "community-comment-inner");
            const head = node("header", "community-comment-head");
            const initials = row.author.trim().split(/\s+/u).filter(Boolean).slice(0, 2)
                .map(word => Array.from(word)[0]).join("").toLocaleUpperCase() || "?";
            const avatar = node("span", "community-avatar", initials);
            avatar.setAttribute("aria-hidden", "true");
            head.append(node("span", "community-comment-author", row.author));
            if (preview && tests(row.id)) head.append(node("span", "community-badge", "Test"));
            const date = new Date(row.created_at * 1000);
            if (!Number.isNaN(date.getTime())) {
                const time = node("time", null, date.toLocaleDateString(undefined, {
                    month: "short", day: "numeric", year: "numeric"
                }));
                time.dateTime = date.toISOString();
                head.append(time);
            }
            content.append(head, node("p", "community-comment-body", row.body));
            li.append(avatar, content);
            if (!replies && row.reply_count > 0) {
                const details = node("details", "community-reply-group");
                const word = row.reply_count === 1 ? "reply" : "replies";
                const count = row.reply_count.toLocaleString();
                const summary = node("summary");
                const icon = node("span", "community-reply-icon");
                icon.setAttribute("aria-hidden", "true");
                const caret = node("span", "community-reply-caret");
                caret.setAttribute("aria-hidden", "true");
                summary.append(icon, node("span", "community-reply-label", `${count} ${word}`), caret);
                summary.setAttribute("aria-label", `${count} ${word} to ${row.author}`);
                const thread = node("div", "community-replies");
                const info = node("p", "community-status");
                info.setAttribute("role", "status");
                const list = node("ol", "community-comment-list");
                const more = node("button", "community-button", "Load more replies");
                more.type = "button";
                more.hidden = true;
                const title = node("h4", "community-thread-title");
                title.append(doc.createTextNode("Replies to "), node("b", null, row.author));
                thread.append(title, info, list, more);
                details.append(summary, thread);
                content.append(details);

                const load = pager({loadPage: cursor => reader.replies(row.id, cursor),
                    status: info, list, more, kind: "replies"});
                let opened = false;
                details.addEventListener("toggle", () => {
                    if (!opened && details.open) { opened = true; void load(); }
                });
            }
            return li;
        };

        function pager({loadPage, status, list, more, kind}) {
            let next = null, busy = false;
            const seen = new Set();
            more.addEventListener("click", () => { void load(); });
            return load;
            async function load() {
                if (busy) return;
                busy = true;
                more.disabled = true;
                status.classList.remove("community-status-announcement");
                status.textContent = `Loading ${kind}…`;
                try {
                    const response = await loadPage(next);
                    if (response === null) {
                        status.textContent = kind === "comments" ?
                            "Community comments aren’t available for this app yet." : "This thread is no longer available.";
                        more.hidden = true;
                        return;
                    }
                    const data = response.value;
                    if (preview && (response.synthetic || data.items.some(row => tests(row.id)))) markTest();
                    let appended = 0;
                    // An accidentally configured synthetic upstream must not
                    // expose fixtures or test labels in the release view.
                    const visible = production
                        ? response.synthetic ? [] : data.items.filter(row => !tests(row.id))
                        : data.items;
                    for (const row of visible) {
                        if (seen.has(row.id)) continue;
                        seen.add(row.id);
                        list.append(comment(row, kind === "replies"));
                        appended++;
                    }
                    const singular = kind === "replies" ? "reply" : "comment";
                    status.textContent = !seen.size ? `No ${kind} yet.` :
                        `${appended.toLocaleString()} ${appended === 1 ? singular : kind} loaded.`;
                    if (seen.size) status.classList.add("community-status-announcement");
                    next = production && response.synthetic ? null : data.next_cursor;
                    more.hidden = next === null;
                    more.textContent = `Load more ${kind}`;
                } catch {
                    status.textContent = `Couldn’t load ${kind}. Please try again.`;
                    more.hidden = false;
                    more.textContent = `Retry ${kind}`;
                } finally {
                    busy = false;
                    more.disabled = false;
                }
            }
        }

        const stars = find("community-rating-overview");
        const breakdown = find("community-rating-breakdown");
        const ratingRetry = find("community-ratings-retry");
        async function renderRatings() {
            ratingRetry.disabled = true;
            ratingRetry.hidden = true;
            stars.textContent = "Loading ratings…";
            try {
                const response = await reader.ratings(appId);
                if (response === null) {
                    stars.textContent = "Community ratings aren’t available for this app yet.";
                    return;
                }
                const data = response.value;
                if (response.synthetic) {
                    if (preview) markTest();
                    else { stars.textContent = "No ratings yet."; return; }
                }
                if (!data.ratings_count) {
                    stars.textContent = "No ratings yet.";
                    return;
                }
                const visual = node("span", "community-rating-stars", "★★★★★");
                visual.setAttribute("aria-hidden", "true");
                visual.style.setProperty("--community-star-fill", `${data.average_rating * 20}%`);
                const average = data.average_rating.toLocaleString(undefined, {maximumFractionDigits: 2});
                const votes = data.ratings_count.toLocaleString();
                const summary = node("strong", null, `${average} / 5 · ${votes} ${data.ratings_count === 1 ? "rating" : "ratings"}`);
                stars.replaceChildren(visual, summary);
                for (let score = 5; score >= 1; score--) {
                    const count = data.rating_histogram[score - 1];
                    const li = node("li");
                    const label = `${score} ${score === 1 ? "star" : "stars"}`;
                    const meter = node("meter");
                    meter.min = 0; meter.max = data.ratings_count; meter.value = count;
                    meter.setAttribute("aria-label", label);
                    li.append(node("span", null, label), meter, node("span", null, count.toLocaleString()));
                    breakdown.append(li);
                }
                breakdown.hidden = false;
            } catch {
                stars.textContent = "Couldn’t load ratings. Please try again.";
                ratingRetry.hidden = false;
            } finally {
                ratingRetry.disabled = false;
            }
        }

        panel.hidden = false;
        ratingRetry.addEventListener("click", () => { void renderRatings(); });
        void renderRatings();
        void pager({loadPage: cursor => reader.comments(appId, cursor),
            status: find("community-root-status"), list: find("community-root-list"),
            more: find("community-root-more"), kind: "comments"})();
    }
    global.PSVitaAliveCommunityRead = Object.freeze({createReader, mount});
})(globalThis);
