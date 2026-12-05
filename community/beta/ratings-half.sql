-- Additive migration for the isolated accounts-beta D1 only. Never run against
-- the public D1. Whole-star data stays in ratings as the compatibility view.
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
