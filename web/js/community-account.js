(() => {
    // Only the isolated preview enables this entry. No session or pairing values cross hosts.
    if (window.PSVITAALIVE_CONFIG?.communityPreviewSameOrigin !== true) return;
    const link = document.getElementById("community-account");
    if (!link) return;
    const params = new URLSearchParams(location.search);
    const titleId = link.dataset.accountPage === "app" ? (params.get("title_id") || "").toUpperCase() : "";
    const target = new URL("https://psvitaalive-accounts-beta.juanpinzon500.workers.dev/beta/");
    target.searchParams.set("from", "store-preview");
    if (/^[A-Z0-9]{9}$/.test(titleId)) target.searchParams.set("title_id", titleId);
    link.href = target.href;
    link.hidden = false;
})();
