#!/usr/bin/env bash
# Purpose: Select the baseline boot build stages and preserve a recoverable validated release.
set -eu
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
exec python3 "$root/tools/boot_build.py" "$@"
