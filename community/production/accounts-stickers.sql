-- Production Accounts only. Apply once, before enabling Accounts stickers.
-- Existing comments and all legacy clients retain their text-only behavior.
ALTER TABLE comments ADD COLUMN sticker_id TEXT
  CHECK (sticker_id IS NULL OR (
    length(sticker_id) BETWEEN 1 AND 48
    AND sticker_id GLOB '[a-z0-9]*'
    AND sticker_id NOT GLOB '*[^a-z0-9_-]*'
  ));
