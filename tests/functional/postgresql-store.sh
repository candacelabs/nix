#!/usr/bin/env bash
set -Eeuo pipefail

# Run with a PostgreSQL-enabled nix and nix-store on PATH.
if [[ ${1-} != --run ]]; then
    exec bash src/libstore/pg-test.sh bash src/libstore/pg-001-store.sql "$0" --run
fi

root=$(mktemp -d "${TMPDIR:-/tmp}/nix-store.XXXXXXXX")
trap 'rm -rf "$root"' EXIT
export NIX_CONF_DIR="$root/etc" NIX_USER_CONF_FILES=/dev/null
export NIX_STORE_DIR="$root/store" NIX_STATE_DIR="$root/state" NIX_LOG_DIR="$root/log"
export NIX_REMOTE=local
export NIX_CONFIG='store-db-postgres-service = nix_test'
db="$NIX_STATE_DIR/db"

expect_error() {
    local message=$1
    shift
    if "$@" >"$root/output" 2>&1; then
        printf 'unexpected success from %s\n' "$*" >&2
        exit 1
    fi
    grep -F "$message" "$root/output" || { cat "$root/output" >&2; exit 1; }
}

# A missing service must never create an SQLite store.
expect_error 'cannot connect to PostgreSQL' nix-store --option store-db-postgres-service missing --dump-db
[[ ! -e "$db/db.sqlite" ]]

printf 'payload\n' >"$root/input"
path=$(nix-store --add "$root/input")
[[ $(cat "$db/schema") == postgresql && -s "$db/postgresql" && ! -e "$db/db.sqlite" ]]
nix-store --check-validity "$path"
nix-store --dump-db | grep -Fx "$path"
hash=${path##*/}
[[ $(nix --extra-experimental-features nix-command store path-from-hash-part "${hash:0:32}") == "$path" ]]
nix-store --extra-experimental-features read-only-local-store --store 'local?read-only=true' --check-validity "$path"

# An interrupted claim can resume only with the same identity.
mv "$db/postgresql" "$db/postgresql.pending"
nix-store --check-validity "$path"
[[ -s "$db/postgresql" && ! -e "$db/postgresql.pending" ]]
expect_error 'requires store-db-postgres-service' env NIX_CONFIG= nix-store --dump-db
expect_error 'identity mismatch' env NIX_STORE_DIR="$root/other" NIX_STATE_DIR="$root/other-state" nix-store --dump-db

# A cycle fails after insertion. A new process must observe the rollback.
a="$NIX_STORE_DIR/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-a"
b="$NIX_STORE_DIR/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-b"
touch "$a" "$b"
printf '%s\n\n1\n%s\n%s\n\n1\n%s\n' "$a" "$b" "$b" "$a" >"$root/cycle"
expect_error 'cycle detected in the references' nix-store --register-validity <"$root/cycle"
[[ $(nix-store --check-validity --print-invalid "$a" "$b") == "$a"$'\n'"$b" ]]

printf '%s\n\n1\n%s\n' "$a" "$path" | nix-store --register-validity
[[ $(nix-store -q --references "$a") == "$path" ]]
[[ $(nix-store -q --referrers "$path") == "$a" ]]
nix-store --delete "$a"
[[ $(nix-store --check-validity --print-invalid "$a") == "$a" ]]
nix-store --check-validity "$path"

# An existing SQLite store requires an explicit offline migration.
export NIX_STORE_DIR="$root/sqlite" NIX_STATE_DIR="$root/sqlite-state"
env NIX_CONFIG= nix-store --dump-db
[[ -f "$NIX_STATE_DIR/db/db.sqlite" ]]
expect_error 'offline migration required' nix-store --dump-db
