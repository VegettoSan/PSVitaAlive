-- Additive migration for the production Accounts D1 only. No historical backfill.
-- Execute after accounts-schema.sql; safe to rerun. A notice is written in the
-- same statement as a new visible reply, including replies from older clients.
CREATE TABLE IF NOT EXISTS accounts_reply_notice_events (
    cursor INTEGER PRIMARY KEY AUTOINCREMENT,
    recipient_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    reply_id TEXT NOT NULL UNIQUE REFERENCES comments(id) ON DELETE CASCADE
);
CREATE INDEX IF NOT EXISTS idx_accounts_reply_notice_inbox
ON accounts_reply_notice_events(recipient_id, cursor DESC, reply_id);
CREATE TRIGGER IF NOT EXISTS accounts_reply_notice_after_insert
AFTER INSERT ON comments
WHEN NEW.parent_comment_id IS NOT NULL AND NEW.status='visible'
BEGIN
    INSERT INTO accounts_reply_notice_events(recipient_id,reply_id)
    SELECT p.user_id,NEW.id FROM comments p
    WHERE p.id=NEW.parent_comment_id AND p.user_id<>NEW.user_id
      AND p.app_id=NEW.app_id AND p.status='visible' AND p.parent_comment_id IS NULL;
END;
-- One monotonic read marker per account; never backfill from the device's
-- older newest-first local cursor, as it may have skipped replies.
CREATE TABLE IF NOT EXISTS accounts_reply_notice_seen (
    recipient_id TEXT PRIMARY KEY REFERENCES users(id) ON DELETE CASCADE,
    seen_cursor INTEGER NOT NULL CHECK (seen_cursor BETWEEN 1 AND 9007199254740991)
) WITHOUT ROWID;
