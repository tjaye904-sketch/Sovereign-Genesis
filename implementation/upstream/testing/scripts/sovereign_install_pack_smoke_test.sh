#!/usr/bin/env bash
set -euo pipefail
ROOT="${1:?repository root required}"
SCRIPT="$ROOT/scripts/sovereign-install-pack.sh"
TMP="$(mktemp -d /tmp/sovereign-install-pack-test.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

# Local and remote targets both default to manifest-only; no package manager or SSH runs.
HOME="$TMP/home-local" SOVEREIGN_INSTALL_APPROVED=1 bash "$SCRIPT" "local:$TMP/node" automation >"$TMP/local.out"
grep -q 'PACK_MANIFEST_WRITTEN' "$TMP/local.out"
! grep -q 'PACK_INSTALLED' "$TMP/local.out"
python3 - "$TMP/home-local/.config/sovereign/node-packs/automation.json" <<'PY'
import json,sys
x=json.load(open(sys.argv[1]))
assert x['install_enabled'] is False and x['status']=='plan_only'
assert x['app_store_contract']=='sovereign-cli'
assert 'repoman' not in x['requested_packages']
assert 'yq:cli_semantics_review_required' in x['excluded_unresolved_package_intents']
PY

mkdir -p "$TMP/bin"
cat > "$TMP/bin/ssh" <<EOF
#!/usr/bin/env bash
printf 'unexpected ssh invocation\\n' >> "$TMP/ssh-called"
exit 99
EOF
chmod +x "$TMP/bin/ssh"
HOME="$TMP/home-remote" PATH="$TMP/bin:$PATH" SOVEREIGN_INSTALL_APPROVED=1 \
  bash "$SCRIPT" "worker.example" knowledge >"$TMP/remote.out"
grep -q 'PACK_MANIFEST_WRITTEN' "$TMP/remote.out"
! grep -q 'PACK_INSTALLED' "$TMP/remote.out"
test ! -e "$TMP/ssh-called"
python3 - "$TMP/home-remote/.config/sovereign/node-packs/knowledge.json" <<'PY'
import json,sys
x=json.load(open(sys.argv[1]))
assert x['install_enabled'] is False and x['status']=='plan_only'
assert 'firefox-esr:owner_alias_approval_required' in x['excluded_unresolved_package_intents']
assert 'zotero:external_artifact_and_license_review_required' in x['excluded_unresolved_package_intents']
PY

# Partial execution authorization must fail closed before any package-manager call.
set +e
HOME="$TMP/home-partial" SOVEREIGN_INSTALL_APPROVED=1 SOVEREIGN_INSTALL_EXECUTION_ENABLED=1 \
  bash "$SCRIPT" "local:$TMP/node" automation >"$TMP/partial.out" 2>&1
partial_rc=$?
set -e
test "$partial_rc" -eq 4
grep -q 'verified_os_specific_package_manifest_required' "$TMP/partial.out"

# Execution flags without the owner approval token must fail closed.
set +e
HOME="$TMP/home-no-owner" SOVEREIGN_INSTALL_EXECUTION_ENABLED=1 \
  SOVEREIGN_PACKAGE_MANIFEST_VERIFIED=1 SOVEREIGN_RESOLVED_PACKAGE_LIST='curl' \
  bash "$SCRIPT" "local:$TMP/node" automation >"$TMP/no-owner.out" 2>&1
owner_rc=$?
set -e
test "$owner_rc" -eq 3
grep -q 'owner_approval_required' "$TMP/no-owner.out"

# User-supplied package names are validated before they can enter a package plan.
set +e
HOME="$TMP/home-invalid" bash "$SCRIPT" "local:$TMP/node" automation 'curl;touch-pwned' >"$TMP/invalid.out" 2>&1
invalid_rc=$?
set -e
test "$invalid_rc" -eq 2

echo INSTALL_PACK_SMOKE_OK
