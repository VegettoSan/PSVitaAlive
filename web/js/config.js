/**
 * Runtime config for the static store website.
 * Deploy the Worker in web/proxy/ then set vitadbDownloadProxy to its URL.
 */
window.PSVITAALIVE_CONFIG = window.PSVITAALIVE_CONFIG || {
    /**
     * Cloudflare Worker base URL (no trailing slash), e.g.
     * "https://psvitaalive-vitadb-proxy.example.workers.dev"
     * Leave empty until the worker is deployed.
     */
    vitadbDownloadProxy: "",
    // The release candidate must never enable the public feature just by merging.
    // This switch is supplied by the store operator only at actual launch.
    communityReleaseEnabled: false
};
