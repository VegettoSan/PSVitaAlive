# Community stickers: staged rollout

The Vita selector is for comments and direct replies only. One sticker can be selected, replaced or removed in the local draft. A submission requires text, one approved sticker, or both. The composer opens before the keyboard. Sticker-only submissions send an empty body; legacy readers receive a neutral placeholder while opted-in clients render the sticker alone. The request contains only the existing text/parent/request ID fields and optional `sticker_id`. The image URL is never accepted from a commenter. Existing web and Vita clients keep a text-only response; only new clients opt in with `?stickers=1`, optionally combined with existing pagination parameters.

## Artwork and manifest

The catalog source is [web/community/stickers.json](../../web/community/stickers.json); GitHub Pages serves it with the existing site. The production registry accepts at most 512 stickers and 256 KiB of manifest JSON. It reloads from the canonical Pages origin only when needed to authorize a sticker submission, with a short in-process cache. Text comments do not need that fetch.

Each entry has:
- `id`: 1–48 lowercase ASCII letters, digits, underscores or hyphens; start with a letter or digit. Never recycle IDs.
- `lang`: `all` (no language restriction), `es` or `en`. The picker shows `all` and the active UI language. Already posted stickers are resolved independently of that language.
- `label`: short nonempty accessible name, at most 80 characters.
- `image`, `thumbnail`: direct same-site PNG URLs under `community/stickers/`; use ASCII letters, digits, hyphens or underscores in the filename. No query strings, fragments or redirects.
- Optional `retired: true`: keep the artwork and ID available for earlier comments, but do not offer it for new submissions.

Start with static artwork only, keep the approved master at 256×256 and the transparent Vita thumbnail at no more than 128×128 and 96 KiB. Do not stretch the source; center it on a transparent square. Record permission and credits for each asset before adding it. Do not hotlink or ship artwork inside the VPK.

## Activation checklist (not part of this preparation)

1. Back up the **production Accounts D1** and apply [the additive migration](accounts-stickers.sql) once to that binding only. Do not apply it to beta or the public catalog database.
2. Test the Worker in an isolated or authorized staging setup, then deploy separately if authorized. Keep `ACCOUNTS_STICKERS_ENABLED` off until schema and old-client tests pass. Test stickerless posting with the current worker/client.
3. After approved images are present, activate server capability and then set `enabled: true` in the manifest. Test a comment, reply, one-sticker replacement/removal, and old-client read compatibility.
4. On a Vita, reopen the selector while assets update, in offline mode and under a protected game download. Check that cached images remain available, that focus does not jump, and that image decoding does not interrupt navigation.
5. Do not remove old IDs or artwork. To stop new selection while preserving older comments, retire individual entries. If the artwork supply fails, keep the feature dormant and leave regular comments enabled.

This repository starts with an empty, disabled manifest. No images, database changes, Cloudflare deployment, or GitHub release are required for the preliminary Vita animation and selector test.
