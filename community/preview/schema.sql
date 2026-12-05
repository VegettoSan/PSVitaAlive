-- Fresh, dedicated D1 only. Intentionally not idempotent: applying to an
-- existing app database must stop at the first CREATE rather than adopt it.
CREATE TABLE apps (id TEXT PRIMARY KEY, title_id TEXT NOT NULL UNIQUE, active INTEGER NOT NULL CHECK (active IN (0,1)));
CREATE TABLE app_stats (
    app_id TEXT PRIMARY KEY REFERENCES apps(id),
    downloads_completed INTEGER NOT NULL DEFAULT 0,
    web_download_clicks INTEGER NOT NULL DEFAULT 0,
    download_requests INTEGER NOT NULL DEFAULT 0,
    update_downloads INTEGER NOT NULL DEFAULT 0,
    game_data_downloads INTEGER NOT NULL DEFAULT 0,
    installations_completed INTEGER NOT NULL DEFAULT 0,
    comments_count INTEGER NOT NULL DEFAULT 0,
    stars_1 INTEGER NOT NULL DEFAULT 0,
    stars_2 INTEGER NOT NULL DEFAULT 0,
    stars_3 INTEGER NOT NULL DEFAULT 0,
    stars_4 INTEGER NOT NULL DEFAULT 0,
    stars_5 INTEGER NOT NULL DEFAULT 0,
    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
);
CREATE TABLE users (
    id TEXT PRIMARY KEY,
    display_name TEXT NOT NULL,
    status TEXT NOT NULL CHECK (status IN ('active','blocked','deleted'))
);
CREATE TABLE comments (
    id TEXT PRIMARY KEY,
    app_id TEXT NOT NULL REFERENCES apps(id),
    user_id TEXT NOT NULL REFERENCES users(id),
    status TEXT NOT NULL CHECK (status IN ('visible','hidden','deleted')),
    body TEXT NOT NULL CHECK (length(body) BETWEEN 1 AND 500),
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    parent_comment_id TEXT REFERENCES comments(id)
);
CREATE INDEX idx_comments_app_parent_status_date ON comments(app_id,parent_comment_id,status,created_at,id);

CREATE TABLE psva_comment_preview_window (
    singleton INTEGER PRIMARY KEY CHECK (singleton = 1),
    marker TEXT NOT NULL DEFAULT '',
    vita_code_hash TEXT NOT NULL DEFAULT '',
    vita_code_until INTEGER NOT NULL DEFAULT 0,
    expires_at INTEGER NOT NULL DEFAULT 0,
    closed INTEGER NOT NULL DEFAULT 0 CHECK (closed IN (0,1))
);

CREATE TABLE ratings (
    app_id TEXT NOT NULL REFERENCES apps(id),
    user_id TEXT NOT NULL REFERENCES users(id),
    score INTEGER NOT NULL CHECK (score BETWEEN 1 AND 5),
    PRIMARY KEY(app_id,user_id)
);
CREATE TRIGGER preview_comment_stats AFTER INSERT ON comments
WHEN NEW.status='visible'
BEGIN
    UPDATE app_stats SET comments_count=comments_count+1, updated_at=unixepoch() WHERE app_id=NEW.app_id;
END;
CREATE TRIGGER preview_comment_stats_remove AFTER DELETE ON comments
WHEN OLD.status='visible'
BEGIN
    UPDATE app_stats SET comments_count=comments_count-1, updated_at=unixepoch() WHERE app_id=OLD.app_id;
END;

INSERT INTO apps(id,title_id,active) VALUES ('dragon-ball-tap-battle','DBTB01178',1);
INSERT INTO app_stats(app_id) VALUES ('dragon-ball-tap-battle');
INSERT INTO users(id,display_name,status) VALUES
    ('psva-preview-operator','PSVitaAlive Test','active'),
    ('psva-preview-replier','PSVitaAlive Test Reply','active'),
    ('psva-preview-vita','PSVitaAlive Vita Test','active');
INSERT INTO psva_comment_preview_window(singleton) VALUES (1);
