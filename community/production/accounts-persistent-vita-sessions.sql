-- Upgrade only production Vita sessions that are still valid. Do not revive
-- revoked or expired credentials or touch any of the web sessions.
-- The WHERE clause makes retrying the migration idempotent.
UPDATE sessions
SET expires_at = 253402300799
WHERE revoked_at IS NULL
  AND expires_at > unixepoch()
  AND expires_at < 253402300799
  AND EXISTS (SELECT 1 FROM accounts_scope WHERE singleton=1 AND purpose='production-accounts-v1')
  AND EXISTS (SELECT 1 FROM beta_session_context c WHERE c.token_hash=sessions.token_hash AND c.kind='vita')
  AND EXISTS (
    SELECT 1 FROM users u JOIN beta_invites i ON i.subject=u.provider_subject AND i.enabled=1
    WHERE u.id=sessions.user_id AND u.provider='passkey' AND u.status='active'
  );
