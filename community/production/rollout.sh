#!/usr/bin/env bash
set -euo pipefail
: "${CLOUDFLARE_API_TOKEN:?Define the scoped Accounts deployment secret}"
[[ "$CLOUDFLARE_ACCOUNT_ID" == '872fd135441bbb5644fdf79b33771da7' ]]
work=$(mktemp -d)
config=community/production/.rollout.json
db=psvitaalive-accounts
dbid=908af517-0abd-4213-85e2-fad67bdbc037
host=https://accounts.vegettosandev.com
trap 'rm -f "$config"; rm -rf "$work"' EXIT
w() { npx --yes wrangler@4.74.0 "$@"; }
d1() { w d1 execute "$db" --remote --config "$config" "$@"; }
mode() {
 MODE="$1" DBID="$dbid" CONFIG="$config" python3 - <<'PY'
import json,os
from pathlib import Path
data=json.loads(Path("community/production/wrangler.accounts.json.example").read_text())
data["d1_databases"][0]["database_id"]=os.environ["DBID"]
data["compatibility_flags"]=["nodejs_compat"]
phase=os.environ["MODE"]
data["vars"]={key: "true" if phase=="open" or phase=="read" and key=="ACCOUNTS_ENABLED" else "false" for key in data["vars"]}
Path(os.environ["CONFIG"]).write_text(json.dumps(data))
PY
}
healthy() {
 curl -4 -fsS --connect-timeout 7 --max-time 14 "$host/v1/accounts/health" |
   jq -e '.service=="PSVitaAlive Accounts" and .protocol==1' >/dev/null
}
wait_health() {
 for i in $(seq 1 30); do
  if healthy 2>"$work/health.err"; then echo "Accounts public health reachable."; return; fi
  if ((i % 5 == 1)); then
    printf "Public health attempt %s: " "$i"
    curl -4 -sS -o /dev/null --connect-timeout 6 --max-time 8 -w "HTTP %{http_code}\n" "$host/v1/accounts/health" || true
  fi
  sleep 5
 done
 echo 'Accounts health check did not become ready' >&2; return 1
}
mode closed
w d1 list --json --config "$config" > "$work/list.json"
jq -e --arg id "$dbid" --arg db "$db" '[.[] | select(.name==$db and (.uuid // .id)==$id)] | length==1' "$work/list.json" >/dev/null
d1 --json --command="SELECT COUNT(*) AS n FROM sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite_%' AND name NOT LIKE '_cf_%'" > "$work/shape.json"
if jq -e '.[0].results[0].n==0' "$work/shape.json" >/dev/null; then
 cat community/migrations/0001_initial.sql community/migrations/0002_comment_replies.sql community/production/accounts-schema.sql > "$work/schema.sql"
 d1 --file="$work/schema.sql" --yes
fi
d1 --json --command="SELECT purpose FROM accounts_scope WHERE singleton=1" > "$work/marker.json"
jq -e '.[0].results[0].purpose=="production-accounts-v1"' "$work/marker.json" >/dev/null
curl -fsSL --proto '=https' --max-time 30 https://raw.githubusercontent.com/VegettoSan/PSVitaAlive/main/catalog.json -o "$work/catalog.json"
python3 -m community.production.seed_catalog --catalog "$work/catalog.json" > "$work/seed.sql"
d1 --file="$work/seed.sql" --yes
d1 --json --command="SELECT (SELECT COUNT(*) FROM apps WHERE active=1) AS total,(SELECT COUNT(*) FROM apps JOIN app_stats ON app_stats.app_id=apps.id WHERE active=1) AS covered" > "$work/count.json"
jq -e '.[0].results[0] | .total >= 1000 and .total==.covered' "$work/count.json" >/dev/null
d1 --json --command="PRAGMA foreign_key_check" > "$work/fk.json"
jq -e '.[0].results|length==0' "$work/fk.json" >/dev/null
w secret list --format=json --config "$config" > "$work/existing-secrets.json" || printf "[]" > "$work/existing-secrets.json"
if ! jq -e 'any(.[]; .name=="ACCOUNTS_PASSKEY_PEPPER")' "$work/existing-secrets.json" >/dev/null; then
 w deploy --config "$config"
 if ! w secret list --format=json --config "$config" > "$work/secrets.json"; then
   echo 'Could not inspect secret names; no credential was rotated' >&2; exit 1
 fi
 if ! jq -e 'any(.[]; .name=="ACCOUNTS_PASSKEY_PEPPER")' "$work/secrets.json" >/dev/null; then
   openssl rand -hex 32 | w secret put ACCOUNTS_PASSKEY_PEPPER --config "$config"
 fi
 mode read
 w deploy --config "$config"
fi
wait_health
sample=$(jq -r 'map(select(.id=="dragon-ball-tap-battle"))[0].id // empty' "$work/catalog.json")
[[ "$sample" == dragon-ball-tap-battle ]]
endpoint="$host/v1/accounts/apps/$sample"
curl -fsS --max-time 12 -D "$work/cors" -H 'Origin: https://vegettosan.github.io' "$endpoint/stats" > "$work/stats"
grep -qi '^access-control-allow-origin: https://vegettosan\.github\.io' "$work/cors"
jq -e --arg app "$sample" '.id==$app and (.downloads_completed|type)=="number" and (has("my_rating")|not)' "$work/stats" >/dev/null
curl -fsS --max-time 12 "$endpoint/comments?limit=1" | jq -e '.items|type=="array"' >/dev/null
mode open
w deploy --config "$config"
wait_health
curl -fsS --max-time 12 "$host/account/" > "$work/account.html"
grep -q 'id="enroll"><h3>Create an account' "$work/account.html"
unauth=$(curl -sS --max-time 12 -o /dev/null -w '%{http_code}' -H 'Content-Type: application/json' -X POST --data '{}' "$endpoint/download-events")
[[ "$unauth" == 401 ]]
legacy=$(curl -sS --max-time 12 -o /dev/null -w '%{http_code}' "$host/v1/beta/health")
[[ "$legacy" == 404 ]]
echo 'Accounts health, catalog, public read and closed unauthenticated writes verified.'
