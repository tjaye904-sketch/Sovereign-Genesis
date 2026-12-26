#!/usr/bin/env bash
set -euo pipefail

CLI="${1:?CLI binary required}"
ROOT="$(mktemp -d /tmp/sov-discovery-boundary.XXXXXX)"
trap 'rm -rf "$ROOT"' EXIT
export SOVEREIGN_DATA_ROOT="$ROOT"

"$CLI" status >/dev/null
LOCAL="$("$CLI" fleet-discover --json)"
printf '%s\n' "$LOCAL" | grep -q '"authority":"none_unenrolled"'

if "$CLI" fleet-discover --json --probe 127.0.0.1:22 >"$ROOT/remote-probe.log" 2>&1; then
    echo "remote discovery unexpectedly bypassed network boundary" >&2
    exit 1
fi
grep -q 'fleet_discover_remote_probe_unavailable' "$ROOT/remote-probe.log"

echo "FEDERATION_NODE_DISCOVERY_BOUNDARY_OK"
