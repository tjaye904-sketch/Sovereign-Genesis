#!/usr/bin/env bash
set -euo pipefail

CLI="${1:?CLI binary required}"
DATA_ROOT="${2:?test data root required}"
MARKER="${3:?sentinel path required}"
rm -rf "$DATA_ROOT"
mkdir -p "$DATA_ROOT"
rm -f "$MARKER"

run_cli() {
  SOVEREIGN_DATA_ROOT="$DATA_ROOT" "$CLI" "$@"
}
printf '%s
' boundary-owner-secret | run_cli bootstrap-stdin owner >/dev/null
printf '%s
' boundary-owner-secret | run_cli login-stdin owner >/dev/null
request_and_approve() {
  local output decision
  output="$(run_cli "$@")"
  decision="$(printf '%s\n' "$output" | sed -n 's/.*decision_hex=//p' | tail -n 1)"
  if [[ -z "$decision" ]]; then
    printf '%s\n' "$output"
    echo "expected governance decision id"
    exit 1
  fi
  run_cli approve "$decision" "test owner approval" >/dev/null
  printf '%s' "$decision"
}

# Explicitly unlock and enable the execution capability through Governance.
DECISION="$(request_and_approve capability-unlock host.execute)"
run_cli capability-unlock host.execute --decision-id "$DECISION" >/dev/null
DECISION="$(request_and_approve capability-enable host.execute)"
run_cli capability-enable host.execute --decision-id "$DECISION" >/dev/null

run_cli node-register-peer "node-terminal-boundary" "host;touch $MARKER" >/dev/null
DECISION="$(request_and_approve node-terminal node-terminal-boundary true)"
set +e
run_cli node-terminal --decision-id "$DECISION" node-terminal-boundary true \
  >"$DATA_ROOT/node-terminal-output.log" 2>&1
RC=$?
set -e

if [[ -e "$MARKER" ]]; then
  echo "SHELL_INJECTION_DETECTED"
  exit 1
fi
if [[ "$RC" -eq 0 ]]; then
  echo "unsafe SSH target unexpectedly accepted"
  exit 1
fi
grep -q 'invalid SSH target for node terminal' "$DATA_ROOT/node-terminal-output.log" || {
  cat "$DATA_ROOT/node-terminal-output.log"
  echo "expected SSH target validation error"
  exit 1
}

echo "NODE_TERMINAL_ARG_BOUNDARY_OK"
