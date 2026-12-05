-- Accounts-specific extension only for a newly provisioned, empty production Accounts D1.
-- Apply shared migrations 0001 and 0002 first. Do not apply 0003/0004 or any beta
-- schema to this binding and do not attach either existing shared/public or beta DB.
-- The shared authentication tables retain historical SQL names; no test data,
-- experimental routing, external OAuth or download event collector is installed.
CREATE TABLE accounts_scope(singleton INTEGER PRIMARY KEY CHECK(singleton=1), purpose TEXT NOT NULL CHECK(purpose='production-accounts-v1'));
INSERT INTO accounts_scope VALUES(1,'production-accounts-v1');
CREATE TABLE beta_invites(
    subject TEXT PRIMARY KEY,
    enabled INTEGER NOT NULL DEFAULT 1 CHECK(enabled IN (0,1))
);
CREATE TABLE beta_session_context(
    token_hash TEXT PRIMARY KEY REFERENCES sessions(token_hash) ON DELETE CASCADE,
    kind TEXT NOT NULL CHECK(kind IN ('web','vita')),
    public_id TEXT NOT NULL UNIQUE
);
CREATE TABLE beta_device_challenges(
    device_hash TEXT PRIMARY KEY CHECK(length(device_hash)=64),
    user_code_hash TEXT NOT NULL UNIQUE CHECK(length(user_code_hash)=64),
    expires_at INTEGER NOT NULL,
    approved_by TEXT REFERENCES users(id),
    issued_hash TEXT UNIQUE CHECK(issued_hash IS NULL OR length(issued_hash)=64),
    CHECK(issued_hash IS NULL OR approved_by IS NOT NULL)
);
CREATE INDEX beta_device_expiry ON beta_device_challenges(expires_at);
CREATE TABLE beta_budget(
    bucket TEXT NOT NULL,
    minute INTEGER NOT NULL,
    spent INTEGER NOT NULL CHECK(spent>0),
    PRIMARY KEY(bucket, minute)
);
CREATE INDEX beta_budget_minute ON beta_budget(minute);

-- Reconcile only the affected app and never touch download fields.
-- Hidden roots, hidden replies and blocked authors do not contribute.
CREATE VIEW beta_visible_comment_counts AS
 SELECT c.app_id,count(*) AS total FROM comments c
 JOIN users u ON u.id=c.user_id AND u.status='active'
 WHERE c.status='visible' AND (c.parent_comment_id IS NULL OR EXISTS(
    SELECT 1 FROM comments p JOIN users pu ON pu.id=p.user_id AND pu.status='active'
    WHERE p.id=c.parent_comment_id AND p.status='visible' AND p.app_id=c.app_id))
 GROUP BY c.app_id;
CREATE VIEW beta_rating_counts AS
 SELECT r.app_id,r.score,count(*) AS total FROM ratings r
 JOIN users u ON u.id=r.user_id AND u.status='active'
 GROUP BY r.app_id,r.score;
CREATE TRIGGER beta_comments_insert AFTER INSERT ON comments BEGIN
 UPDATE app_stats SET comments_count=coalesce((SELECT total FROM beta_visible_comment_counts WHERE app_id=NEW.app_id),0),updated_at=unixepoch() WHERE app_id=NEW.app_id;
END;
CREATE TRIGGER beta_comments_status AFTER UPDATE OF status ON comments BEGIN
 UPDATE app_stats SET comments_count=coalesce((SELECT total FROM beta_visible_comment_counts WHERE app_id=NEW.app_id),0),updated_at=unixepoch() WHERE app_id=NEW.app_id;
END;
CREATE TRIGGER beta_ratings_insert AFTER INSERT ON ratings BEGIN
 UPDATE app_stats SET
 stars_1=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=1),0),
 stars_2=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=2),0),
 stars_3=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=3),0),
 stars_4=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=4),0),
 stars_5=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=5),0),
 updated_at=unixepoch() WHERE app_id=NEW.app_id;
END;
CREATE TRIGGER beta_ratings_update AFTER UPDATE OF score ON ratings BEGIN
 UPDATE app_stats SET
 stars_1=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=1),0),
 stars_2=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=2),0),
 stars_3=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=3),0),
 stars_4=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=4),0),
 stars_5=coalesce((SELECT total FROM beta_rating_counts WHERE app_id=NEW.app_id AND score=5),0),
 updated_at=unixepoch() WHERE app_id=NEW.app_id;
END;
CREATE TRIGGER beta_user_status AFTER UPDATE OF status ON users WHEN OLD.status<>NEW.status BEGIN
 UPDATE app_stats SET
 comments_count=coalesce((SELECT total FROM beta_visible_comment_counts v WHERE v.app_id=app_stats.app_id),0),
 stars_1=coalesce((SELECT total FROM beta_rating_counts v WHERE v.app_id=app_stats.app_id AND v.score=1),0),
 stars_2=coalesce((SELECT total FROM beta_rating_counts v WHERE v.app_id=app_stats.app_id AND v.score=2),0),
 stars_3=coalesce((SELECT total FROM beta_rating_counts v WHERE v.app_id=app_stats.app_id AND v.score=3),0),
 stars_4=coalesce((SELECT total FROM beta_rating_counts v WHERE v.app_id=app_stats.app_id AND v.score=4),0),
 stars_5=coalesce((SELECT total FROM beta_rating_counts v WHERE v.app_id=app_stats.app_id AND v.score=5),0),
 updated_at=unixepoch() WHERE app_id IN(SELECT app_id FROM comments WHERE user_id=NEW.id UNION SELECT app_id FROM ratings WHERE user_id=NEW.id);
END;

CREATE TABLE beta_passkey_invites (
 hash TEXT PRIMARY KEY CHECK(length(hash)=64), expires_at INTEGER NOT NULL,
 redeemed_by TEXT REFERENCES users(id), claim TEXT, redeemed_at INTEGER
);
CREATE TABLE beta_passkey_challenges (
 hash TEXT PRIMARY KEY CHECK(length(hash)=64), challenge TEXT NOT NULL,
 kind TEXT NOT NULL CHECK(kind IN ('login','invite','recover','add')),
 user_id TEXT NOT NULL, subject TEXT NOT NULL, display_name TEXT NOT NULL,
 authority_hash TEXT NOT NULL, expires_at INTEGER NOT NULL
);
CREATE INDEX beta_passkey_challenges_expiry ON beta_passkey_challenges(expires_at);
CREATE TABLE beta_passkey_credentials (
 id TEXT PRIMARY KEY, user_id TEXT NOT NULL REFERENCES users(id), public_key TEXT NOT NULL,
 counter INTEGER NOT NULL CHECK(counter>=0), label TEXT NOT NULL,
 created_at INTEGER NOT NULL DEFAULT(unixepoch()), revoked_at INTEGER, auth_mark TEXT
);
CREATE INDEX beta_passkey_credentials_user ON beta_passkey_credentials(user_id,revoked_at);
CREATE TABLE beta_passkey_recovery (
 hash TEXT PRIMARY KEY CHECK(length(hash)=64), user_id TEXT NOT NULL REFERENCES users(id),
 used_at INTEGER, revoked_at INTEGER, claim TEXT
);
CREATE INDEX beta_passkey_recovery_user ON beta_passkey_recovery(user_id,revoked_at,used_at);

CREATE TABLE beta_passkey_session (
 token_hash TEXT PRIMARY KEY REFERENCES sessions(token_hash) ON DELETE CASCADE,
 credential_id TEXT NOT NULL REFERENCES beta_passkey_credentials(id)
);
CREATE INDEX beta_passkey_session_credential ON beta_passkey_session(credential_id);

CREATE TABLE IF NOT EXISTS beta_exact_ratings (
 app_id TEXT NOT NULL,
 user_id TEXT NOT NULL,
 ticks INTEGER NOT NULL CHECK(typeof(ticks)='integer' AND ticks BETWEEN 1 AND 10),
 PRIMARY KEY(app_id,user_id),
 FOREIGN KEY(app_id,user_id) REFERENCES ratings(app_id,user_id) ON DELETE CASCADE
);
-- Older Worker versions can still edit ratings. An older vote must invalidate
-- any exact override, even if its compatibility bucket did not change.
CREATE TRIGGER IF NOT EXISTS beta_exact_ratings_reset AFTER UPDATE OF score ON ratings BEGIN
 DELETE FROM beta_exact_ratings WHERE app_id=NEW.app_id AND user_id=NEW.user_id;
END;

-- Native transfer events in this Accounts database only. No fixture rows.
CREATE TABLE accounts_download_events (
 event_id TEXT PRIMARY KEY NOT NULL CHECK(length(event_id)=36),
 app_id TEXT NOT NULL REFERENCES apps(id),
 user_id TEXT NOT NULL REFERENCES users(id),
 utc_day INTEGER NOT NULL CHECK(typeof(utc_day)='integer' AND utc_day>=0)
);
CREATE TABLE accounts_download_budget (
 utc_day INTEGER NOT NULL CHECK(typeof(utc_day)='integer' AND utc_day>=0),
 bucket TEXT NOT NULL,
 spent INTEGER NOT NULL CHECK(typeof(spent)='integer' AND spent>0),
 PRIMARY KEY(utc_day,bucket)
);
CREATE TRIGGER accounts_download_count AFTER INSERT ON accounts_download_events BEGIN
 UPDATE app_stats SET downloads_completed=downloads_completed+1,updated_at=unixepoch() WHERE app_id=NEW.app_id;
 INSERT INTO accounts_download_budget(utc_day,bucket,spent) VALUES(NEW.utc_day,'total',1),(NEW.utc_day,'user:'||NEW.user_id,1)
  ON CONFLICT(utc_day,bucket) DO UPDATE SET spent=spent+1;
END;
