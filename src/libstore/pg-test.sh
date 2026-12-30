#!/usr/bin/env bash
set -Eeuo pipefail

tmp=$(mktemp -d "${TMPDIR:-/tmp}/nix-pg.XXXXXXXX")
cleanup() {
    if [[ -f "$tmp/data/postmaster.pid" ]]; then
        pg_ctl -D "$tmp/data" -m fast -w stop
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT

initdb -D "$tmp/data" --no-locale --encoding=UTF8 -U nix_test --auth-local=trust --auth-host=reject
pg_ctl -D "$tmp/data" -l "$tmp/server.log" -o "-k $tmp -h ''" -w start
export PGSERVICEFILE="$tmp/services"
printf '[nix_test]\nhost=%s\nuser=nix_test\ndbname=postgres\nconnect_timeout=5\n' "$tmp" > "$PGSERVICEFILE"
psql -X --single-transaction -v ON_ERROR_STOP=1 'service=nix_test' -f "$2"
"$1" "${@:3}"
