#!/usr/bin/env bash
set -euo pipefail
ROOT="${1:?repository root required}"
SCRIPT="$ROOT/scripts/sovereign-voice-talk.sh"
TMP="$(mktemp -d /tmp/sovereign-voice-talk-test.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/home" "$TMP/bin"
cat > "$TMP/bin/sovereign-cli" <<'SH'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "$VOICE_TEST_CLI_LOG"
if [[ "$*" == *"voice-route"* && "$*" == *"--stdin" ]]; then
  ROUTED_TEXT="$(cat)"
  printf '%s\n' "$ROUTED_TEXT" >> "$VOICE_TEST_CLI_STDIN_LOG"
fi
if [[ "$*" == "capability-gate-check host.microphone" ]]; then
  printf '%s\n' "$*" >> "$VOICE_TEST_GATE_LOG"
  printf 'gate\n' >> "$VOICE_TEST_ORDER_LOG"
  if [[ "${VOICE_TEST_DENY_GATE:-0}" == "1" ]]; then
    echo 'capability_id=host.microphone allowed=0 lock_state=locked reason=capability_disabled'
    exit 3
  fi
  echo 'capability_id=host.microphone allowed=1 lock_state=unlocked reason=allowed'
fi
if [[ "${VOICE_TEST_DENY_LISTEN:-0}" == "1" && "$*" == *"voice-route --json listen "* ]]; then
  echo '{"routed":false,"reason":"capability_denied:host.voice"}'
  exit 1
fi
if [[ "$*" == *"voice-route --json speak "* ]]; then
  if [[ "${VOICE_TEST_TTS_OK:-1}" == "1" ]]; then
    echo '{"routed":true,"reason":"routed_and_spoken_piper"}'
  else
    echo '{"routed":true,"reason":"routed_on_same_router"}'
  fi
else
  echo '{"routed":true,"reason":"routed_on_same_router"}'
fi
SH
cat > "$TMP/bin/sovereign-presence-chat" <<'SH'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "$VOICE_TEST_CHAT_LOG"
if [[ "$*" == "--stdin" ]]; then
  CHAT_TEXT="$(cat)"
  printf '%s\n' "$CHAT_TEXT" >> "$VOICE_TEST_CHAT_STDIN_LOG"
fi
if [[ "${VOICE_TEST_CHAT_FAIL:-0}" == "1" ]]; then
  echo "simulated chat failure" >&2
  exit 42
fi
echo 'content=This is a local test reply.'
SH
chmod +x "$TMP/bin/"*
export HOME="$TMP/home"
export PATH="$TMP/bin:$PATH"
export SOVEREIGN_CLI="$TMP/bin/sovereign-cli"
export SOVEREIGN_PRESENCE_CHAT="$TMP/bin/sovereign-presence-chat"
export VOICE_TEST_CLI_LOG="$TMP/cli.log"
export VOICE_TEST_CLI_STDIN_LOG="$TMP/cli-stdin.log"
export VOICE_TEST_CHAT_LOG="$TMP/chat.log"
export VOICE_TEST_CHAT_STDIN_LOG="$TMP/chat-stdin.log"
export VOICE_TEST_GATE_LOG="$TMP/gate.log"
export VOICE_TEST_ORDER_LOG="$TMP/order.log"

printf "%s" "hello sovereign" | bash "$SCRIPT" --text-stdin > "$TMP/success.out"
! grep -q 'hello sovereign' "$TMP/success.out"
grep -q 'reply: This is a local test reply.' "$TMP/success.out"
grep -q 'VOICE_TALK_TURN_OK' "$TMP/success.out"
test ! -s "$TMP/gate.log"
grep -q 'voice-route --json listen --stdin' "$TMP/cli.log"
grep -q 'voice-route --json speak --stdin' "$TMP/cli.log"
! grep -q 'hello sovereign' "$TMP/cli.log"
! grep -q 'hello sovereign' "$TMP/chat.log"
grep -q 'hello sovereign' "$TMP/cli-stdin.log"
grep -q 'hello sovereign' "$TMP/chat-stdin.log"

# Denied capability must stop before recorder or Whisper is invoked.
cat > "$TMP/bin/arecord" <<'SH'
#!/usr/bin/env bash
echo invoked >> "$VOICE_TEST_ALSA_LOG"
exit 99
SH
cat > "$TMP/bin/pw-record" <<'SH'
#!/usr/bin/env bash
echo invoked >> "$VOICE_TEST_CAPTURE_LOG"
printf 'capture\n' >> "$VOICE_TEST_ORDER_LOG"
printf 'fake wav' > "${@: -1}"
SH
cat > "$TMP/bin/whisper-cli" <<'SH'
#!/usr/bin/env bash
echo invoked >> "$VOICE_TEST_WHISPER_LOG"
printf 'transcribe\n' >> "$VOICE_TEST_ORDER_LOG"
echo 'captured words'
SH
chmod +x "$TMP/bin/arecord" "$TMP/bin/pw-record" "$TMP/bin/whisper-cli"
export VOICE_TEST_ALSA_LOG="$TMP/alsa.log"
export VOICE_TEST_CAPTURE_LOG="$TMP/capture.log"
export VOICE_TEST_WHISPER_LOG="$TMP/whisper.log"
export SOVEREIGN_WHISPER_MODEL="$TMP/whisper-model.bin"
printf 'stub model' > "$SOVEREIGN_WHISPER_MODEL"
: > "$TMP/cli.log"
: > "$TMP/gate.log"
: > "$TMP/alsa.log"
: > "$TMP/capture.log"
: > "$TMP/whisper.log"
: > "$TMP/order.log"
set +e
VOICE_TEST_DENY_GATE=1 bash "$SCRIPT" > "$TMP/denied-before-capture.out" 2>&1
gate_rc=$?
set -e
test "$gate_rc" -eq 3
grep -q 'Microphone capability is not authorized' "$TMP/denied-before-capture.out"
test ! -s "$TMP/capture.log"
test ! -s "$TMP/whisper.log"
grep -q 'capability-gate-check host.microphone' "$TMP/gate.log"

# With authorization, capture and transcription happen only after the gate.
: > "$TMP/cli.log"
: > "$TMP/gate.log"
: > "$TMP/alsa.log"
: > "$TMP/capture.log"
: > "$TMP/whisper.log"
: > "$TMP/order.log"
set +e
bash "$SCRIPT" > "$TMP/capture-success.out" 2>&1
capture_rc=$?
set -e
test "$capture_rc" -eq 0
grep -q 'capability-gate-check host.microphone' "$TMP/gate.log"
test -s "$TMP/capture.log"
test ! -s "$TMP/alsa.log"
test -s "$TMP/whisper.log"
grep -q 'voice-route --json listen --stdin' "$TMP/cli.log"
! grep -q 'captured words' "$TMP/cli.log"
grep -q 'captured words' "$TMP/cli-stdin.log"
! grep -q 'captured words' "$TMP/capture-success.out"
test "$(sed -n '1p' "$TMP/order.log")" = gate
test "$(sed -n '2p' "$TMP/order.log")" = capture
test "$(sed -n '3p' "$TMP/order.log")" = transcribe

: > "$TMP/cli.log"
: > "$TMP/chat.log"
set +e
VOICE_TEST_CHAT_FAIL=1 bash "$SCRIPT" --text "chat failure" > "$TMP/chat-failure.out" 2>&1
chat_rc=$?
set -e
test "$chat_rc" -eq 4
grep -q 'Sovereign chat failed' "$TMP/chat-failure.out"
! grep -q 'voice-route --json speak' "$TMP/cli.log"

: > "$TMP/cli.log"
: > "$TMP/chat.log"
set +e
VOICE_TEST_DENY_LISTEN=1 bash "$SCRIPT" --text "blocked request" > "$TMP/denied.out" 2>&1
denied_rc=$?
set -e
test "$denied_rc" -eq 3
grep -q 'Voice input was not authorized' "$TMP/denied.out"
test ! -s "$TMP/chat.log"

: > "$TMP/cli.log"
: > "$TMP/chat.log"
set +e
VOICE_TEST_TTS_OK=0 bash "$SCRIPT" --text "no audio" > "$TMP/no-tts.out" 2>&1
tts_rc=$?
set -e
test "$tts_rc" -eq 5
grep -q 'VOICE_TALK_TTS_NOT_COMPLETED' "$TMP/no-tts.out"

echo VOICE_TALK_SMOKE_OK
