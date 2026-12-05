-- Production Accounts only. Apply once, before enabling Accounts stickers.
-- Existing comments and all legacy clients retain their text-only behavior.
ALTER TABLE comments ADD COLUMN sticker_id TEXT
  CHECK (sticker_id IS NULL OR (
    length(sticker_id) BETWEEN 1 AND 48
    AND sticker_id GLOB '[a-z0-9]*'
    AND sticker_id NOT GLOB '*[^a-z0-9_-]*'
  ));

-- Keep a neutral body for clients that still require text. Opted-in reads hide it.
ALTER TABLE comments ADD COLUMN sticker_only INTEGER NOT NULL DEFAULT 0
  CHECK (sticker_only IN (0,1) AND (sticker_only=0 OR sticker_id IS NOT NULL));
CREATE TRIGGER IF NOT EXISTS accounts_sticker_only_after_body_update
  AFTER UPDATE OF body ON comments
  WHEN NEW.sticker_only=1
  BEGIN
    UPDATE comments SET sticker_only=0 WHERE id=NEW.id;
  END;
