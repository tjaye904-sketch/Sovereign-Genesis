#!/usr/bin/env bash
set -euo pipefail

cli="$1"
data_root="$2"
rm -rf "$data_root"
mkdir -p "$data_root"
export SOVEREIGN_DATA_ROOT="$data_root"

password='test-owner-passphrase-123'
if "$cli" bootstrap owner-test "argv-password-forbidden" 2>"$data_root/bootstrap-argv.err"; then
    echo "bootstrap accepted a command-line password" >&2
    exit 1
fi
grep -q "password_on_command_line_forbidden" "$data_root/bootstrap-argv.err"
if "$cli" login owner-test "argv-password-forbidden" 2>"$data_root/login-argv.err"; then
    echo "login accepted a command-line password" >&2
    exit 1
fi
grep -q "password_on_command_line_forbidden" "$data_root/login-argv.err"
if "$cli" operator-create owner-test "argv-password-forbidden" 2>"$data_root/operator-create-argv.err"; then
    echo "operator-create accepted a command-line password" >&2
    exit 1
fi
grep -q "password_on_command_line_forbidden" "$data_root/operator-create-argv.err"
printf '%s\n' "$password" | "$cli" bootstrap-stdin owner-test >/dev/null
login_output="$(printf '%s\n' "$password" | "$cli" login-stdin owner-test)"
unset password
session_id="$(printf '%s\n' "$login_output" | sed -n 's/^session_id=//p' | tail -n 1)"
[[ "$session_id" =~ ^[0-9a-fA-F]{32}$ ]]

# Prove a caller can authenticate an explicit session without relying on the
# service account's mutable cli_session.hex file.
rm -f "$data_root/cli_session.hex"
SOVEREIGN_ACTIVE_SESSION_ID="$session_id" "$cli" pending-decisions >/dev/null

if "$cli" pending-decisions >/dev/null 2>&1; then
    echo "pending-decisions unexpectedly accepted a missing session" >&2
    exit 1
fi
if SOVEREIGN_ACTIVE_SESSION_ID="not-a-session" "$cli" pending-decisions >/dev/null 2>&1; then
    echo "pending-decisions unexpectedly accepted a malformed session" >&2
    exit 1
fi
if SOVEREIGN_ACTIVE_SESSION_ID="00000000000000000000000000000000" "$cli" pending-decisions >/dev/null 2>&1; then
    echo "pending-decisions unexpectedly accepted an unknown session" >&2
    exit 1
fi

echo "CLI_SESSION_OVERRIDE_OK"
