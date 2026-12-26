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
  decision="$(printf '%s\n' "$output" | sed -n -e 's/.*decision_hex=\([0-9a-f]*\).*/\1/p' -e 's/.*"decision_hex":"\([0-9a-f]*\)".*/\1/p' | tail -n 1)"
  if [[ -z "$decision" ]]; then
    printf '%s\n' "$output"
    echo "expected governance decision id"
    exit 1
  fi
  run_cli approve "$decision" "test owner approval" >/dev/null
  printf '%s' "$decision"
}

# Provisioning must be separately unlocked and enabled by owner-approved decisions.
DECISION="$(request_and_approve capability-unlock host.provision)"
run_cli capability-unlock host.provision --decision-id "$DECISION" >/dev/null
DECISION="$(request_and_approve capability-enable host.provision)"
run_cli capability-enable host.provision --decision-id "$DECISION" >/dev/null

# Metadata provisioning is owner-gated and explicitly reports zero runtime instances.
DECISION="$(request_and_approve node-local-ensure-sixteen)"
run_cli node-local-ensure-sixteen --decision-id "$DECISION" | grep -q 'metadata_records=16 runtime_instances=0'
run_cli node-conformance nixos-vm | grep -q 'metadata_contracts_satisfied=16 runtime_instances=0'

# Migration preparation is a governed metadata plan; completion remains unavailable.
run_cli node-register-peer migration-target "local://$DATA_ROOT/migration-target" >/dev/null
DECISION="$(request_and_approve node-migration-prepare development migration-target)"
run_cli node-migration-prepare --decision-id "$DECISION" development migration-target | grep -q 'migration=prepared'
if run_cli node-migration-complete development migration-target >"$DATA_ROOT/migration-complete.log" 2>&1; then
  echo "metadata-only migration unexpectedly completed"
  exit 1
fi
grep -q 'workspace_migration_unavailable' "$DATA_ROOT/migration-complete.log"

TARGET="local:/tmp/sov-safe';touch $MARKER;#"
DECISION="$(request_and_approve node-provision --json "$TARGET" safe-node)"
set +e
run_cli node-provision --json --decision-id "$DECISION" "$TARGET" safe-node \
  >"$DATA_ROOT/node-provision-output.log" 2>&1
RC=$?
set -e

if [[ -e "$MARKER" ]]; then
  echo "SHELL_INJECTION_DETECTED"
  exit 1
fi
if [[ "$RC" -eq 0 ]]; then
  echo "invalid target unexpectedly accepted"
  exit 1
fi
grep -q '"workspace_runtime_provisioned":false' "$DATA_ROOT/node-provision-output.log" || {
  cat "$DATA_ROOT/node-provision-output.log"
  echo "expected fail-closed node provisioning result"
  exit 1
}

run_cli node-register-peer "pack-node-boundary" "local://$DATA_ROOT/pack-node" >/dev/null
rm -f "$MARKER"
DECISION="$(request_and_approve node-install-app --json pack-node-boundary "bad';touch $MARKER;#")"
set +e
run_cli node-install-app --json --decision-id "$DECISION" pack-node-boundary "bad';touch $MARKER;#" \
  >"$DATA_ROOT/node-install-app-output.log" 2>&1
PACK_RC=$?
set -e
if [[ -e "$MARKER" ]]; then
  echo "SHELL_INJECTION_DETECTED_IN_EXTRA_APP"
  exit 1
fi
if [[ "$PACK_RC" -eq 0 ]]; then
  echo "invalid extra application token unexpectedly accepted"
  exit 1
fi
grep -q '"completed":false' "$DATA_ROOT/node-install-app-output.log" || {
  cat "$DATA_ROOT/node-install-app-output.log"
  echo "expected fail-closed node application installation result"
  exit 1
}

echo "NODE_PROVISION_ARG_BOUNDARY_OK"
