-- Performance-only index verified on production Accounts D1 on 2026-12-06 UTC.
-- Keep the existing expiry/delete predicate and only index unredeemed grants.
-- Does not delete data or change enrollment behavior. Roll back this index only
-- with DROP INDEX IF EXISTS idx_accounts_passkey_invites_unredeemed_expiry.
CREATE INDEX IF NOT EXISTS idx_accounts_passkey_invites_unredeemed_expiry
 ON beta_passkey_invites(expires_at)
 WHERE redeemed_by IS NULL;
