# Production catalog identity synchronization

GitHub Actions authenticates each run to the dedicated `psvitaalive-catalog-sync`
Worker using a short-lived OIDC identity. The sync workflow stores no Cloudflare
D1 API credential. It accepts only the public official catalog files from main;
the receiving Worker accepts the single pinned GitHub repository/branch/workflow
with the fixed audience, and has only the production Accounts D1 binding.

The Worker refuses other databases and large changes, adds missing identities or
stats only, and verifies the new rows. It does not modify existing identities,
activate retired entries, expose users, or deploy the Accounts Worker. The
optional `verify_only` manual run calculates changes without writing. For normal
runs, the workflow records the UTC D1 Time Travel recovery point before applying
any additions. In the event of failure, review the run and D1 Time Travel; do not
restore the entire database automatically, as that could discard newer community
activity.

Deploy or update this isolated Worker with **Deploy isolated Accounts catalog
sync**. Only that explicit maintenance operation uses the repository's existing
Worker deployment credential. Scheduled and catalog-triggered syncs use OIDC.
No account-wide D1 token is stored or needed for synchronization.
