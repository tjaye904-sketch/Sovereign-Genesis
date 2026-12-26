#!/usr/bin/env bash
set -euo pipefail

CLI="${1:?CLI binary required}"
DATA_ROOT="${2:?test data root required}"
MARKER="${3:?sentinel path required}"
rm -rf "$DATA_ROOT"
mkdir -p "$DATA_ROOT"
rm -f "$MARKER"
printf '%s\n' "TestOwnerSecret!9" | SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" bootstrap-stdin owner-test >/dev/null
printf '%s\n' "TestOwnerSecret!9" | SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" login-stdin owner-test >/dev/null

SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" capability-disable host.execute >/dev/null
SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" capability-check host.execute >"$DATA_ROOT/capability.log"
grep -q 'enabled=0' "$DATA_ROOT/capability.log"
SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" node-register-local terminal-gate >/dev/null

set +e
SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" node-terminal terminal-gate "touch $MARKER" \
  >"$DATA_ROOT/terminal.log" 2>&1
RC=$?
set -e

if [[ "$RC" -ne 3 ]]; then
  cat "$DATA_ROOT/terminal.log"
  echo "disabled terminal capability unexpectedly allowed execution"
  exit 1
fi
if [[ -e "$MARKER" ]]; then
  echo "terminal command ran while host.execute was disabled"
  exit 1
fi
grep -q 'capability_denied id=host.execute' "$DATA_ROOT/terminal.log"
echo "NODE_TERMINAL_CAPABILITY_GATE_OK"
