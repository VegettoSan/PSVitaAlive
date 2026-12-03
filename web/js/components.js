/**
 * Shared VitaHub UI components.
 */

function formatFileSize(bytes) {
    if (bytes === null || bytes === undefined || bytes === "") {
        return "Unknown size";
    }

    const value = Number(bytes);

    if (!Number.isFinite(value) || value < 0) {
        return "Unknown size";
    }

    if (value < 1024) return `${value} B`;
    if (value < 1024 * 1024) return `${(value / 1024).toFixed(1)} KB`;
    if (value < 1024 * 1024 * 1024) {
        return `${(value / (1024 * 1024)).toFixed(1)} MB`;
    }

    return `${(value / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

function getCategoryName(categoryId) {
    const category = getCategoryById(categoryId);
    return category ? category.name : (categoryId || "Unknown");
}

/**
 * VitaDB blocks cross-site <img> embeds (Sec-Fetch / anti-hotlink).
 * Proxy icon and screenshot files hosted on rinnegatamante.eu so the store
 * website can display them; downloads and other hosts are left unchanged.
 */
function proxyVitaDbMediaUrl(url) {
    if (!url || typeof url !== "string") {
        return url;
    }

    if (url.includes("images.weserv.nl")) {
        return url;
    }

    const isVitaDbHost = /(?:^|\/\/)(?:www\.)?rinnegatamante\.eu\//i.test(url);
    const isMediaPath =
        /\/vitadb\/icons\//i.test(url) ||
        /\/vitadb\/screenshots\//i.test(url);

    if (!isVitaDbHost || !isMediaPath) {
        return url;
    }

    return `https://images.weserv.nl/?url=${encodeURIComponent(url)}`;
}

/**
 * Rewrite VitaDB download URLs so the browser does not hit anti-hotlink 403.
 * Uses Cloudflare Worker when configured; otherwise falls back to VitaDB info page.
 */
function resolveDownloadUrl(url) {
    if (!url || typeof url !== "string") {
        return url;
    }

    const isVitaDbHost = /(?:^|\/\/)(?:www\.)?rinnegatamante\.eu\//i.test(url);
    const isDownloadPath =
        /\/vitadb\/get_hb_url\.php/i.test(url) ||
        /\/files\/vitadb\//i.test(url);

    if (!isVitaDbHost || !isDownloadPath) {
        return url;
    }

    const cfg =
        (typeof window !== "undefined" && window.PSVITAALIVE_CONFIG) || {};
    const proxy =
        typeof cfg.vitadbDownloadProxy === "string"
            ? cfg.vitadbDownloadProxy.trim().replace(/\/$/, "")
            : "";

    if (proxy) {
        return `${proxy}/?url=${encodeURIComponent(url)}`;
    }

    const idMatch = url.match(/[?&]id=(\d+)/i);
    if (idMatch) {
        return `https://www.rinnegatamante.eu/vitadb/#/info/${idMatch[1]}`;
    }

    return url;
}

function resolveAssetPath(path) {
    if (!path) return null;

    let resolved;

    if (
        path.startsWith("http://") ||
        path.startsWith("https://") ||
        path.startsWith("data:") ||
        path.startsWith("/")
    ) {
        resolved = path;
    } else if (path.startsWith("../")) {
        resolved = `${VITAHUB_RAW_BASE}/${path.substring(3)}`;
    } else {
        resolved = `${VITAHUB_RAW_BASE}/${path}`;
    }

    return proxyVitaDbMediaUrl(resolved);
}

function getCategoryIconFallback(categoryId) {
    if (!categoryId) {
        return "https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/authors/icon/autoricon.png";
    }

    return (
        "https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/" +
        `categories/icons/${encodeURIComponent(categoryId)}.png`
    );
}

/**
 * Additional content available in the catalog, not an installation status.
 * Match link types (never link names or requirements) and group aliases/mirrors.
 */
function getCardContentTypes(item) {
    const labels = [
        ["Game Files", ["gamefiles", "gamefile"]],
        ["Data Files", ["datafiles", "datafile", "data"]],
        ["DLC", ["dlc", "dlcs"]],
        ["Updates", ["update", "updates", "patch", "patches"]],
        ["Mods", ["mod", "mods", "modding", "modpack", "modpacks"]],
        ["Plugins", ["plugin", "plugins"]]
    ];
    const links = item && (item.links ?? item.l);
    const types = new Set();
    if (Array.isArray(links)) {
        for (const link of links) {
            if (!link || typeof link !== "object") continue;
            const url = link.url ?? link.u;
            const type = link.type ?? link.t;
            if (typeof url !== "string" || !url.trim() || typeof type !== "string") continue;
            types.add(type.trim().toLowerCase().replace(/[\s_-]+/g, ""));
        }
    }
    return labels.filter(([, aliases]) => aliases.some(alias => types.has(alias)))
        .map(([label]) => label);
}

function renderCardContentBadges(item) {
    const labels = getCardContentTypes(item);
    if (!labels.length) return null;

    const row = document.createElement("div");
    row.className = "app-card-content-badges";
    row.setAttribute("role", "group");
    row.setAttribute("aria-label", "Additional content available");
    for (const label of labels) {
        const badge = document.createElement("span");
        badge.className = "app-card-content-badge";
        badge.textContent = label;
        row.appendChild(badge);
    }
    return row;
}

function renderAppCard(app) {
    const article = document.createElement("article");
    article.className = "app-card";

    const iconContainer = document.createElement("div");
    iconContainer.className = "app-card-icon";

    const icon = document.createElement("img");
    const fallbackUrl =
        getCategoryIconFallback(app.category_id);

    icon.src =
        resolveAssetPath(app.icon) ||
        fallbackUrl;

    icon.alt = `${app.name || "Application"} icon`;
    icon.loading = "lazy";

    let fallbackUsed = false;

    icon.addEventListener("error", () => {
        if (!fallbackUsed && icon.src !== fallbackUrl) {
            fallbackUsed = true;
            icon.src = fallbackUrl;
            return;
        }

        icon.remove();

        iconContainer.innerHTML = `
            <div class="placeholder-icon">
                APP
            </div>
        `;
    });

    iconContainer.appendChild(icon);

    const content = document.createElement("div");
    content.className = "app-card-content";

    const authors =
        getAuthorsByIds(app.author_ids);

    const top = document.createElement("div");
    top.className = "app-card-top";

    const status = document.createElement("span");
    status.className = "status-badge";
    status.textContent = app.status || "Unknown";

    top.appendChild(status);

    const title = document.createElement("h3");
    title.textContent =
        app.name || "Unknown application";

    const authorsContainer =
        document.createElement("div");

    authorsContainer.className =
        "app-card-authors";

    if (authors.length > 0) {
        authors.forEach((author, index) => {
            const authorLink =
                document.createElement("a");

            authorLink.className =
                "app-card-author";

            authorLink.href =
                `author.html?id=${encodeURIComponent(author.id)}`;

            authorLink.textContent =
                author.name;

            authorsContainer.appendChild(
                authorLink
            );

            if (index < authors.length - 1) {
                const separator =
                    document.createElement("span");

                separator.className =
                    "app-card-author-separator";

                separator.textContent =
                    ", ";

                authorsContainer.appendChild(
                    separator
                );
            }
        });
    } else {
        const unknownAuthor =
            document.createElement("span");

        unknownAuthor.className =
            "app-card-author";

        unknownAuthor.textContent =
            "Unknown author";

        authorsContainer.appendChild(
            unknownAuthor
        );
    }

    const description =
        document.createElement("p");

    description.className =
        "app-card-description";

    description.textContent =
        app.description ||
        "No description available.";

    const meta =
        document.createElement("div");

    meta.className =
        "app-card-meta";

    const version =
        document.createElement("span");

    version.textContent =
        app.version
            ? `v${app.version}`
            : "Unknown version";

    const size =
        document.createElement("span");

    size.textContent =
        formatFileSize(app.size);

    const category =
        document.createElement("a");

    category.className =
        "app-card-category";

    category.href =
        `category.html?id=${encodeURIComponent(app.category_id)}`;

    category.textContent =
        getCategoryName(app.category_id);

    meta.appendChild(version);
    meta.appendChild(size);
    meta.appendChild(category);

    content.appendChild(top);
    content.appendChild(title);
    content.appendChild(authorsContainer);
    content.appendChild(description);
    const contentBadges = renderCardContentBadges(app);
    if (contentBadges) content.appendChild(contentBadges);
    content.appendChild(meta);

    article.appendChild(iconContainer);
    article.appendChild(content);

    article.classList.add("app-card-clickable");

    article.addEventListener("click", event => {
        if (event.target.closest("a")) return;
        if (!app.title_id) return;

        window.location.href =
            `app.html?title_id=${encodeURIComponent(app.title_id)}`;
    });

    return article;
}

function renderOfficialGameCard(game) {
    const article = document.createElement("article");
    article.className =
        "app-card official-game-card app-card-clickable";

    const coverContainer =
        document.createElement("div");

    coverContainer.className =
        "app-card-icon official-game-cover";

    if (game.cover) {
        const cover =
            document.createElement("img");

        cover.src = game.cover;
        cover.alt = `${game.name} cover`;
        cover.loading = "lazy";

        cover.addEventListener("error", () => {
            cover.remove();
            coverContainer.innerHTML = `
                <div class="placeholder-icon">
                    GAME
                </div>
            `;
        });

        coverContainer.appendChild(cover);
    } else {
        coverContainer.innerHTML = `
            <div class="placeholder-icon">
                GAME
            </div>
        `;
    }

    const content =
        document.createElement("div");

    content.className =
        "app-card-content";

    const top =
        document.createElement("div");

    top.className =
        "app-card-top";

    const badge =
        document.createElement("span");

    badge.className =
        "status-badge official-game-badge";

    badge.textContent =
        "PS Vita Game";

    top.appendChild(badge);

    const title =
        document.createElement("h3");

    title.textContent =
        game.name || "Unknown game";

    const description =
        document.createElement("p");

    description.className =
        "app-card-description";

    description.textContent =
        game.description ||
        "No description available.";

    const meta =
        document.createElement("div");

    meta.className =
        "app-card-meta";

    const version =
        document.createElement("span");

    version.textContent =
        game.version
            ? `v${game.version}`
            : "Unknown version";

    const size =
        document.createElement("span");

    size.textContent =
        formatFileSize(game.size);

    const category =
        document.createElement("span");

    category.textContent =
        getCategoryName(game.category_id);

    meta.appendChild(version);
    meta.appendChild(size);
    meta.appendChild(category);

    content.appendChild(top);
    content.appendChild(title);
    content.appendChild(description);
    const contentBadges = renderCardContentBadges(game);
    if (contentBadges) content.appendChild(contentBadges);
    content.appendChild(meta);

    article.appendChild(coverContainer);
    article.appendChild(content);

    article.addEventListener("click", () => {
        window.location.href =
            `game.html?id=${encodeURIComponent(game.id)}`;
    });

    return article;
}
