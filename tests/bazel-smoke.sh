#!/usr/bin/env bash
set -euo pipefail

nix=$1
version=$(cat "$2")
reported=$("$nix" --version)
if [[ $reported != "nix (Nix) $version"* ]]; then
    printf 'Expected Nix %s, got %s\n' "$version" "$reported" >&2
    exit 1
fi

value=$("$nix" --extra-experimental-features nix-command eval --store dummy:// --expr '1 + 1')
test "$value" = 2
