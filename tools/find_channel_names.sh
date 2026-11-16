#!/usr/bin/env bash
# Extracts candidate telemetry channel names from the game executable that are
# NOT documented in the SCS SDK headers of this repository.
#
# Usage:
#   tools/find_channel_names.sh "<path to eurotrucks2.exe or eurotrucks2>" > TSTelemetryServer_channels.txt
#
# Copy the result next to the plugin library and start the game. game.log.txt
# then lists which of the names are real channels ("registered as ...").
set -euo pipefail

exe="${1:?Path to the game executable missing}"
repo="$(cd "$(dirname "$0")/.." && pwd)"

# Channel names documented in the SDK headers (trailer channels as "trailer.*")
known="$(grep -rhoE '#define SCS_TELEMETRY_[A-Z_]*CHANNEL_[a-z0-9_]+ +"[^"]+"' "$repo/include/scs_sdk" \
    | sed -E 's/.*"([^"]+)"/\1/' | sort -u)"

echo "# Candidates from $(basename "$exe"), created $(date -I)"
echo "# Documented SDK channels are excluded."
strings -n 6 "$exe" \
    | grep -E '^(truck|trailer|bus|coach|job|car|game|vehicle|passenger|door)[a-z0-9_]*(\.[a-z0-9_]+)+$' \
    | sort -u \
    | while read -r name; do
        generic="$(sed -E 's/^trailer\.[0-9]+\./trailer./' <<<"$name")"
        if ! grep -qxF "$generic" <<<"$known"; then
            echo "$name"
        fi
      done
