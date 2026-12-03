#!/usr/bin/env bash
# Fails if any tracked (or staged) file looks like ROM, save, firmware,
# proprietary toolchain or credential material. Run before every commit
# and in CI.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

pattern='\.(nds|srl|dsi|ids|sav|dsv|bios|firmware|pem|key)$|(^|/)(bios7|bios9|firmware)\.bin$|(^|/)license\.dat$|(^|/)id_(rsa|ed25519)|(^|/)\.env(\..*)?$|^(orig|roms?|extract(ed)?|generated|saves|private)/'

bad=$( { git ls-files; git diff --cached --name-only; } | sort -u | grep -Ei "$pattern" || true)

big=$(git ls-files -z | xargs -0 -r du -k 2>/dev/null | awk '$1 > 4096 {print $2}' || true)

if [[ -n "$bad" ]]; then
    echo "ERROR: prohibited files are tracked or staged:" >&2
    echo "$bad" >&2
    exit 1
fi
if [[ -n "$big" ]]; then
    echo "ERROR: unexpectedly large files (>4 MiB) tracked; verify they contain no game data:" >&2
    echo "$big" >&2
    exit 1
fi
echo "OK: no prohibited files tracked."
