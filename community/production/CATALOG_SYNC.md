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

If the external identity provider is temporarily unreachable from Workers, the
one optional alternative is a dedicated 256-bit HMAC key. Configure the same
key as `CATALOG_SYNC_SIGNING_KEY` on this Worker and
`PSVA_CATALOG_SYNC_SIGNING_KEY` in Actions. This key is not a Cloudflare account
token and cannot call Cloudflare APIs, query D1 directly, or deploy a Worker.
It signs one timestamped payload at a time for this endpoint. When configured,
the Worker accepts that mode exclusively. Do not copy any existing secret into
this setting.
