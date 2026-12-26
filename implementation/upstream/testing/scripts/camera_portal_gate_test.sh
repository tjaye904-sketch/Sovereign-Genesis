#!/usr/bin/env bash
set -euo pipefail

CAMERA_BIN="${1:?camera portal binary required}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

run_denied_capture() {
  local label="$1"
  shift
  set +e
  SOVEREIGN_MISSION_CONTROL_SOCKET="$TMP/no-mission-control.sock" \
    SOVEREIGN_OWNER_SESSION_ID=0123456789abcdef0123456789abcdef \
    "$CAMERA_BIN" "$@" >"$TMP/$label.stdout" 2>"$TMP/$label.stderr"
  local rc=$?
  set -e

  test "$rc" -eq 3
  grep -q 'Core host.camera capability is not authorized' "$TMP/$label.stderr"
  grep -q 'No camera portal request was made' "$TMP/$label.stderr"
  ! grep -q 'CAMERA_PERMISSION_REQUESTED' "$TMP/$label.stderr"
}

run_denied_capture capture-once --capture-once
run_denied_capture enrollment --owner-face-enroll owner-face-primary

# Visual presence must obtain Core host.camera authorization before asking
# the desktop portal for camera permission. An unavailable Core preflight fails closed.
set +e
XDG_RUNTIME_DIR="$TMP" SOVEREIGN_CAPS_PORT=1 \
  "$CAMERA_BIN" --visual-activity \
  >"$TMP/visual.stdout" 2>"$TMP/visual.stderr"
rc=$?
set -e
test "$rc" -eq 3
grep -q 'No camera portal request was made' "$TMP/visual.stderr"
! grep -q 'CAMERA_PERMISSION_REQUESTED' "$TMP/visual.stderr"
! grep -q 'CAMERA_ACTIVE' "$TMP/visual.stderr"
grep -q ':ERROR' "$TMP/sovereign-visual-activity.status"

# Owner presence also fails closed before the OS portal when Core preflight
# is unavailable; the six-pose challenge is never started in this case.
rm -f "$TMP/sovereign-visual-activity.status"
set +e
XDG_RUNTIME_DIR="$TMP" SOVEREIGN_CAPS_PORT=1 \
  "$CAMERA_BIN" --owner-face-presence owner-face-primary \
  >"$TMP/owner-presence.stdout" 2>"$TMP/owner-presence.stderr"
rc=$?
set -e
test "$rc" -eq 3
grep -q 'No camera portal request was made' "$TMP/owner-presence.stderr"
! grep -q 'CAMERA_PERMISSION_REQUESTED' "$TMP/owner-presence.stderr"
grep -q ':ERROR' "$TMP/sovereign-visual-activity.status"

# A stale status record for an unrelated live process must never let the
# camera helper signal that PID. The helper identity and start-time tuple
# are required before check/stop is accepted.
printf '%s:1:ACTIVE\n' "$$" > "$TMP/sovereign-visual-activity.status"
chmod 600 "$TMP/sovereign-visual-activity.status"
set +e
XDG_RUNTIME_DIR="$TMP" "$CAMERA_BIN" --control check "$$"
check_rc=$?
XDG_RUNTIME_DIR="$TMP" "$CAMERA_BIN" --control stop "$$"
stop_rc=$?
set -e
test "$check_rc" -eq 1
test "$stop_rc" -eq 1
kill -0 "$$"

# A face-authenticated Owner session is a bearer credential. The helper must
# refuse to start without a private inherited pipe and must never print it.
set +e
SOVEREIGN_MISSION_CONTROL_SOCKET="$TMP/no-mission-control.sock" \
  "$CAMERA_BIN" --owner-face-verify owner-face-primary \
  >"$TMP/verification-no-pipe.stdout" 2>"$TMP/verification-no-pipe.stderr"
rc=$?
set -e
test "$rc" -eq 3
grep -q 'requires a private inherited pipe' "$TMP/verification-no-pipe.stderr"
! grep -q 'CAMERA_PERMISSION_REQUESTED' "$TMP/verification-no-pipe.stderr"
test ! -s "$TMP/verification-no-pipe.stdout"

# With a correctly typed private pipe, Core capability denial still happens
# before any OS portal prompt or frame capture.
mkfifo "$TMP/session.pipe"
cat "$TMP/session.pipe" > /dev/null &
session_reader_pid=$!
exec 3>"$TMP/session.pipe"
set +e
SOVEREIGN_MISSION_CONTROL_SOCKET="$TMP/no-mission-control.sock" \
  SOVEREIGN_OWNER_SESSION_FD=3 \
  "$CAMERA_BIN" --owner-face-verify owner-face-primary \
  3>&3 >"$TMP/verification.stdout" 2>"$TMP/verification.stderr"
rc=$?
set -e
exec 3>&-
wait "$session_reader_pid"
test "$rc" -eq 3
grep -q 'Core host.camera capability is not authorized' "$TMP/verification.stderr"
! grep -q 'CAMERA_PERMISSION_REQUESTED' "$TMP/verification.stderr"
test ! -s "$TMP/verification.stdout"

"$CAMERA_BIN" --help > "$TMP/help"
grep -q -- '--capture-once' "$TMP/help"
grep -q -- '--visual-activity' "$TMP/help"
grep -q -- '--owner-face-presence' "$TMP/help"
grep -q -- '--control' "$TMP/help"
grep -q -- '--owner-face-enroll' "$TMP/help"
grep -q -- '--owner-face-verify' "$TMP/help"
grep -q -- '--owner-face-revoke' "$TMP/help"
echo CAMERA_PORTAL_GATE_OK
