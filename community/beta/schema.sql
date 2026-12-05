-- Isolated beta D1 only, after schema 0001–0004 on a FRESH database.
-- Runtime also checks this marker and refuses the production DB binding.
CREATE TABLE beta_scope(singleton INTEGER PRIMARY KEY CHECK(singleton=1), purpose TEXT NOT NULL CHECK(purpose='isolated-accounts-v1'));
INSERT INTO beta_scope VALUES(1,'isolated-accounts-v1');
CREATE TABLE beta_invites(
    subject TEXT PRIMARY KEY,
    enabled INTEGER NOT NULL DEFAULT 1 CHECK(enabled IN (0,1))
);
CREATE TABLE beta_session_context(
    token_hash TEXT PRIMARY KEY REFERENCES sessions(token_hash) ON DELETE CASCADE,
    kind TEXT NOT NULL CHECK(kind IN ('web','vita')),
    public_id TEXT NOT NULL UNIQUE
);
CREATE TABLE beta_oauth_challenges(
    state_hash TEXT PRIMARY KEY CHECK(length(state_hash)=64),
    expires_at INTEGER NOT NULL
);
CREATE INDEX beta_oauth_expiry ON beta_oauth_challenges(expires_at);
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
