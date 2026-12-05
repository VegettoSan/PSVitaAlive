-- Apply only to the isolated private account beta, after its base schema.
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
