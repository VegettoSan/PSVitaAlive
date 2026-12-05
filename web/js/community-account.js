(() => {
    "use strict";
    const config = window.PSVITAALIVE_CONFIG;
    const production = config?.communityReleaseEnabled === true;
    const preview = config?.communityPreviewSameOrigin === true;
    // Fail closed rather than mixing production Accounts with test comments.
    if (production === preview) return;
    const link = document.getElementById("community-account");
    if (!link || (preview && !Object.hasOwn(link.dataset, "accountPreview"))) return;
    const target = new URL(production
        ? "https://accounts.vegettosandev.com/account/"
        : "https://psvitaalive-accounts-beta.juanpinzon500.workers.dev/beta/");
    if (preview) target.searchParams.set("from", "store-preview");
    // This is the only return state. Accounts reconstructs the destination on
    // the fixed public store rather than accepting caller-provided URLs.
    if (link.dataset.accountPage === "app") {
        const titles = new URLSearchParams(location.search).getAll("title_id");
        const titleId = titles.length === 1 && /^[a-z0-9]{9}$/i.test(titles[0]) ? titles[0].toUpperCase() : null;
        if (titleId) target.searchParams.set("title_id", titleId);
    }
    link.rel = "noreferrer";
    link.href = target.href;
    link.hidden = false;
})();
