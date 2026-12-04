-- PSVitaAlive community / 0001: development schema, no seed data.
-- Apply only to psvitaalive-community-dev during this phase.
CREATE TABLE IF NOT EXISTS apps (
    id TEXT PRIMARY KEY NOT NULL,
    title_id TEXT NOT NULL COLLATE NOCASE UNIQUE,
    active INTEGER NOT NULL DEFAULT 1 CHECK (active IN (0,1)),
    catalog_revision TEXT NOT NULL,
    synced_at INTEGER NOT NULL DEFAULT (unixepoch()),
    CHECK (length(id) BETWEEN 1 AND 128),
    CHECK (length(title_id) > 0)
);

CREATE TABLE IF NOT EXISTS app_stats (
    app_id TEXT PRIMARY KEY NOT NULL REFERENCES apps(id),
    downloads_completed INTEGER NOT NULL DEFAULT 0 CHECK (downloads_completed >= 0),
    web_download_clicks INTEGER NOT NULL DEFAULT 0 CHECK (web_download_clicks >= 0),
    download_requests INTEGER NOT NULL DEFAULT 0 CHECK (download_requests >= 0),
    update_downloads INTEGER NOT NULL DEFAULT 0 CHECK (update_downloads >= 0),
    game_data_downloads INTEGER NOT NULL DEFAULT 0 CHECK (game_data_downloads >= 0),
    installations_completed INTEGER NOT NULL DEFAULT 0 CHECK (installations_completed >= 0),
    comments_count INTEGER NOT NULL DEFAULT 0 CHECK (comments_count >= 0),
    stars_1 INTEGER NOT NULL DEFAULT 0 CHECK (stars_1 >= 0),
    stars_2 INTEGER NOT NULL DEFAULT 0 CHECK (stars_2 >= 0),
    stars_3 INTEGER NOT NULL DEFAULT 0 CHECK (stars_3 >= 0),
    stars_4 INTEGER NOT NULL DEFAULT 0 CHECK (stars_4 >= 0),
    stars_5 INTEGER NOT NULL DEFAULT 0 CHECK (stars_5 >= 0),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch()),
    CHECK (update_downloads <= downloads_completed)
);

CREATE TABLE IF NOT EXISTS users (
    id TEXT PRIMARY KEY NOT NULL,
    provider TEXT NOT NULL,
    provider_subject TEXT NOT NULL,
    display_name TEXT NOT NULL CHECK (length(trim(display_name)) BETWEEN 1 AND 80),
    role TEXT NOT NULL DEFAULT 'user' CHECK (role IN ('user','moderator','admin')),
    status TEXT NOT NULL DEFAULT 'active' CHECK (status IN ('active','blocked','deleted')),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    UNIQUE (provider, provider_subject)
);

CREATE TABLE IF NOT EXISTS sessions (
    token_hash TEXT PRIMARY KEY NOT NULL CHECK (length(token_hash) = 64),
    user_id TEXT NOT NULL REFERENCES users(id),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    expires_at INTEGER NOT NULL,
    revoked_at INTEGER,
    CHECK (expires_at > created_at)
);

CREATE TABLE IF NOT EXISTS comments (
    id TEXT PRIMARY KEY NOT NULL,
    app_id TEXT NOT NULL REFERENCES apps(id),
    user_id TEXT NOT NULL REFERENCES users(id),
    body TEXT NOT NULL CHECK (length(body) <= 500 AND length(trim(body)) > 0),
    status TEXT NOT NULL DEFAULT 'visible' CHECK (status IN ('visible','hidden','deleted')),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
);

CREATE TABLE IF NOT EXISTS ratings (
    app_id TEXT NOT NULL REFERENCES apps(id),
    user_id TEXT NOT NULL REFERENCES users(id),
    score INTEGER NOT NULL CHECK (typeof(score) = 'integer' AND score BETWEEN 1 AND 5),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch()),
    PRIMARY KEY (app_id, user_id)
);

CREATE TABLE IF NOT EXISTS download_events (
    event_id TEXT PRIMARY KEY NOT NULL CHECK (length(event_id) BETWEEN 16 AND 128),
    app_id TEXT NOT NULL REFERENCES apps(id),
    event_type TEXT NOT NULL CHECK (event_type IN (
        'app_completed','update_completed','game_data_completed',
        'installation_completed','download_requested','web_click','bgdl_handoff'
    )),
    source TEXT NOT NULL CHECK (source IN ('vita','web')),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    CHECK ((source = 'web' AND event_type = 'web_click') OR
           (source = 'vita' AND event_type <> 'web_click'))
);

CREATE TABLE IF NOT EXISTS reports (
    id TEXT PRIMARY KEY NOT NULL,
    comment_id TEXT NOT NULL REFERENCES comments(id),
    reporter_id TEXT NOT NULL REFERENCES users(id),
    reason TEXT NOT NULL CHECK (length(trim(reason)) BETWEEN 1 AND 300),
    status TEXT NOT NULL DEFAULT 'pending' CHECK (status IN ('pending','resolved','dismissed')),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    resolved_at INTEGER,
    UNIQUE (comment_id, reporter_id)
);

CREATE TABLE IF NOT EXISTS moderation_logs (
    id TEXT PRIMARY KEY NOT NULL,
    actor_id TEXT NOT NULL REFERENCES users(id),
    action TEXT NOT NULL CHECK (action IN ('hide_comment','restore_comment','delete_comment','block_user','unblock_user','resolve_report','dismiss_report')),
    target_comment_id TEXT REFERENCES comments(id),
    target_user_id TEXT REFERENCES users(id),
    target_report_id TEXT REFERENCES reports(id),
    reason TEXT NOT NULL CHECK (length(trim(reason)) BETWEEN 1 AND 500),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    CHECK ((target_comment_id IS NOT NULL) + (target_user_id IS NOT NULL) + (target_report_id IS NOT NULL) = 1),
    CHECK ((action IN ('hide_comment','restore_comment','delete_comment') AND target_comment_id IS NOT NULL) OR
           (action IN ('block_user','unblock_user') AND target_user_id IS NOT NULL) OR
           (action IN ('resolve_report','dismiss_report') AND target_report_id IS NOT NULL))
);

CREATE INDEX IF NOT EXISTS idx_sessions_user ON sessions(user_id);
CREATE INDEX IF NOT EXISTS idx_sessions_expiry ON sessions(expires_at);
CREATE INDEX IF NOT EXISTS idx_comments_app_status_date ON comments(app_id, status, created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS idx_comments_user ON comments(user_id);
CREATE INDEX IF NOT EXISTS idx_ratings_user ON ratings(user_id);
CREATE INDEX IF NOT EXISTS idx_download_events_app_date ON download_events(app_id, created_at);
CREATE INDEX IF NOT EXISTS idx_download_events_date ON download_events(created_at);
CREATE INDEX IF NOT EXISTS idx_reports_status_date ON reports(status, created_at);
CREATE INDEX IF NOT EXISTS idx_reports_reporter ON reports(reporter_id);
CREATE INDEX IF NOT EXISTS idx_moderation_actor ON moderation_logs(actor_id);
