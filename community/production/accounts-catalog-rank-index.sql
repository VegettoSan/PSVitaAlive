-- Optional performance-only index for production Accounts D1. Apply separately
-- after confirming the Accounts D1 binding, opening a recovery bookmark, and
-- measuring baseline reads. The ranking Worker is compatible without it.
-- Match the ranking candidates predicate exactly so SQLite can use the
-- partial index; rows whose two counters are zero need no index entry.
CREATE INDEX IF NOT EXISTS idx_accounts_rank_activity
 ON app_stats(app_id)
 WHERE downloads_completed>0 OR comments_count>0;
