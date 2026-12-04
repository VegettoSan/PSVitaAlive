-- 0002: direct replies to root comments, no nested threads.
-- Apply once after 0001; ALTER TABLE is NOT repeatable.
ALTER TABLE comments ADD COLUMN parent_comment_id TEXT REFERENCES comments(id);

CREATE INDEX IF NOT EXISTS idx_comments_app_parent_status_date
ON comments(app_id, parent_comment_id, status, created_at, id);

CREATE TRIGGER IF NOT EXISTS comments_reply_root_insert
BEFORE INSERT ON comments
WHEN NEW.parent_comment_id IS NOT NULL
BEGIN
    SELECT RAISE(ABORT, 'Reply requires a visible root comment in the same app')
    WHERE NEW.parent_comment_id = NEW.id OR NOT EXISTS (
        SELECT 1 FROM comments AS parent
        WHERE parent.id = NEW.parent_comment_id
          AND parent.app_id = NEW.app_id
          AND parent.parent_comment_id IS NULL
          AND parent.status = 'visible'
    );
END;

CREATE TRIGGER IF NOT EXISTS comments_identity_immutable
BEFORE UPDATE OF id, app_id, parent_comment_id ON comments
WHEN NEW.id IS NOT OLD.id
  OR NEW.app_id IS NOT OLD.app_id
  OR NEW.parent_comment_id IS NOT OLD.parent_comment_id
BEGIN
    SELECT RAISE(ABORT, 'Comment identity and parent cannot change');
END;
