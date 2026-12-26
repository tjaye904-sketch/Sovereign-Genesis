#!/usr/bin/env bash
set -euo pipefail
CLI="${1:?sovereign-cli path required}"
ROOT="$(mktemp -d /tmp/sovereign-voice-retention.XXXXXX)"
trap 'rm -rf "$ROOT"' EXIT
SENTINEL="SOVEREIGN_PRIVATE_VOICE_SENTINEL_7f31c9"
SOVEREIGN_DATA_ROOT="$ROOT" "$CLI" status >/dev/null
SOVEREIGN_DATA_ROOT="$ROOT" "$CLI" capability-seed >/dev/null
printf "%s" "$SENTINEL" | SOVEREIGN_DATA_ROOT="$ROOT" "$CLI" voice-route --json listen --stdin > "$ROOT/voice-result.json"
grep -q '"routed":true' "$ROOT/voice-result.json"
if grep -R -a -q "$SENTINEL" "$ROOT"; then
  echo "voice transcript unexpectedly persisted to audit or memory storage" >&2
  exit 1
fi
echo VOICE_TRANSCRIPT_RETENTION_OK
