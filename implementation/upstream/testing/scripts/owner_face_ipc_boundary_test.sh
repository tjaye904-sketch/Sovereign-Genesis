#!/usr/bin/env bash
set -euo pipefail

root="${1:?repository root required}"
daemon="$root/apps/daemon/main.cpp"
camera="$root/apps/presence/camera/camera_portal_probe.cpp"
module="$root/nix/modules/sovereign-system.nix"

fail() { printf 'OWNER_FACE_IPC_BOUNDARY_FAIL: %s\n' "$1" >&2; exit 1; }
contains() { grep -Fq -- "$2" "$1" || fail "missing expected boundary: $2 in $1"; }

# Core rejects proof/enrollment/revocation requests on the general Presence socket.
contains "$daemon" 'owner_face_helper_channel_required'
contains "$daemon" 'request.rfind("owner-face-", 0) == 0'
contains "$daemon" 'static_cast<uid_t>(-1), 4096'

# Dedicated helper socket accepts only Owner-face operations and is filesystem
# restricted to the camera-helper group plus the configured desktop UID.
contains "$daemon" '"/run/sovereign/owner-face.sock"'
contains "$daemon" '"SOVEREIGN_OWNER_FACE_SOCKET"'
contains "$daemon" '"sovereign-camera"'
contains "$daemon" 'face_allowed_uid, 10 * 1024 * 1024'
contains "$daemon" 'owner_face_socket.PollOnce()'
contains "$daemon" 'owner_face_socket.Close()'

# Camera helper routes every owner-face operation to the dedicated socket;
# non-face Presence operations retain their existing control channel.
contains "$camera" 'owner_face_request'
contains "$camera" '"SOVEREIGN_OWNER_FACE_SOCKET"'
contains "$camera" '"SOVEREIGN_MISSION_CONTROL_SOCKET"'
contains "$camera" '"/run/sovereign/owner-face.sock"'
contains "$camera" 'randomized eight-action, 17-frame verification'
contains "$camera" '"/run/sovereign/mission-control.sock"'

# Desktop account receives only the Presence-control group. The setgid wrapper
# is the sole route to the private camera-helper group.
if [[ -f "$module" ]]; then
  contains "$module" '[ "sovereign-presence-control" ]'
  contains "$module" 'group = "sovereign-camera";'
  contains "$module" 'setgid = true;'
  contains "$module" 'permissions = "2551";'
  if grep -Fq '[ "sovereign-camera" ] ++' "$module"; then
    fail "desktop user is still directly assigned to the camera-helper group"
  fi
else
  printf 'OWNER_FACE_IPC_NIX_WRAPPER_CHECK_DEFERRED: module excluded from package source closure\n'
fi

printf 'OWNER_FACE_IPC_BOUNDARY_OK\n'
