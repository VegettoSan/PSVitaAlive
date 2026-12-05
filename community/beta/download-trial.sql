-- Isolated accounts beta only; do not apply to the public Community database.
-- No game id, account id, or reusable session credential is retained here.
CREATE TABLE IF NOT EXISTS beta_vita_download_trial (
    event_id TEXT NOT NULL PRIMARY KEY,
    created_at INTEGER NOT NULL DEFAULT (unixepoch())
) WITHOUT ROWID;

CREATE INDEX IF NOT EXISTS beta_vita_download_trial_by_time
ON beta_vita_download_trial(created_at);
