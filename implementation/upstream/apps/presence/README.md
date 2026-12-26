# Sovereign Presence — desktop embodiment runtime

This is a separate, portable desktop embodiment runtime. It does not own Sovereign identity, memory, governance, or host authority.

## Current prototype

- Godot 4.7.2, using the repository-pinned Nixpkgs revision.
- Procedural neutral humanoid prototype with idle breathing, gaze, blinking, listening, thinking, responding, curiosity, and offline states.
- Avatar appearance is supplied by a typed `SovereignAvatarProfile` resource. The default resource preserves the existing neutral palette and proportions; the Presence root exposes an `avatar_profile` override for project-level customization.
- Profiles can tune body/accent/face/joint materials, metallic/roughness values, and root scale. A profile may instead provide a replaceable `PackedScene` with a `Node3D` root and an optional `AnimationPlayer`; Presence state names map to animation-library clips with a configurable crossfade. Missing/invalid model animation data is handled without enabling sensor or host capabilities.
- The runtime appearance editor opens from the chat header or F7. For the procedural avatar it edits body/accent/face/joint hex colors and uniform scale; replacement models keep scene-owned materials and expose scale only. Apply is live; Save and Reset persist locally in `user://avatar_profile.cfg` without network sync.
- The same panel can load a user-selected, self-contained glTF 2.0 `.glb` model. Imports are limited to 50 MiB, a 2 MiB JSON chunk, no external buffer/image URIs, and no glTF extensions; accepted files are copied into `user://avatar_models/` under a SHA-256 content-addressed name. The selected path is restored at startup and can be cleared with **Use base model**.
- Prepare GLB assets with +Y up, -Z forward, and the model origin at the avatar's floor/feet plane; use a sensible human-scale scene. The importer does not auto-center, rotate, retarget skeletons, or rescale geometry beyond the avatar's uniform scale control.
- For imported models with an `AnimationPlayer`, the panel lists available clips and lets the Owner map Idle, Listening, Thinking, Responding, Curious and Offline states to exact clip names. Unknown clip names are rejected; blank mappings disable that state animation. The mapping is saved locally with the appearance profile.
- Transparent borderless X11/XWayland window; prefers display 2 when available and falls back to display 1.
- Avatar click or F6 opens the transient text conversation panel.
- F8 cycles displays; Ctrl +/− adjusts window size; right mouse drag requests window movement.
- On KDE Wayland, the packaged launcher selects XWayland when both `WAYLAND_DISPLAY` and `DISPLAY` are available. Godot 4.7.2's native Wayland backend reports mouse passthrough as a stub; XWayland exposes the XShape input region required for avatar-only pointer input.
- When the conversation panel is closed, pointer input is derived from the rendered viewport alpha mask and supplied as a concave polygon to XShape. On X11/XWayland, startup waits for `RenderingServer.frame_post_draw` before reading the viewport texture; reading it earlier can return an empty/unrendered alpha mask. Headless and native Wayland skip this XShape-specific wait. The contour follows the largest 4-connected opaque component, preserving open transparent gaps between the arms, torso, and legs instead of filling each scanline's min/max span. Detached decorative/noise components are excluded. If contour generation still fails after a rendered frame, the app refuses the torso-only approximation, leaves normal full-window input in place, and reports that click-through is unqualified. The region is refreshed after rendered frames and after layout/chat changes, not every frame.
- When the conversation or appearance panel is open, the full window receives pointer input so the active panel's controls remain usable; closing either panel restores avatar-only click-through.
- Native Wayland does not currently implement the required mouse-passthrough backend. If XWayland is unavailable, the app remains visible but click-through is unavailable; it reports this limitation rather than silently claiming it works.
- The conversation is held in process memory only. It is not written to disk or added to long-term Sovereign memory.
- L147 hardens local conversation output: the daemon requests provider thinking disabled, explicitly instructs the model to return final content only, captures Ollama done_reason, strips tagged/labelled reasoning sections, and rejects reasoning-only or token-limit-truncated replies. Regression coverage is included in the exact-tree CTest suite. The currently active pre-L147 daemon still has the old behavior until a separately approved L147 activation; do not treat the live API as fixed before that activation.
- The application calls the loopback Mission Control Presence API. The daemon-owned interaction service provides conversation only: no tools, host operations, or persistent memory writes. Mission Control bounds retained conversation context to the newest 900 UTF-8 bytes (without splitting a code point), and the complete daemon prompt remains capped at 1,800 bytes; regression evidence: `docs/os2.0/evidence/L143-temporary-core-presence/presence-chat-utf8-context-budget-2026-12-15.md`.
- The standalone Voice Talk wrapper now has a client path to the same daemon-owned, loopback Presence chat job API used by this UI; it enforces loopback-only HTTP, disables redirects, and requires the daemon response to confirm no tools or memory writes. The Nix voice package has built as a dependency of the earlier Presence package, but isolated voice-runtime qualification, microphone capture, Whisper inference, and Piper playback remain unqualified. Evidence: `docs/os2.0/evidence/L143-temporary-core-presence/voice-talk-presence-api-bridge-2026-12-15.md`.
- No microphone, camera, room-presence, or biometric capture is active on the Dell. Owner-started microphone capture and the Owner-face portal path are implemented but remain disabled/default-deny and have not been exercised. The Verify Owner & Start UI action launches the local owner-face-presence helper only after Core camera preflight; the helper obtains XDG portal consent, runs a randomized liveness challenge, verifies the enrolled encrypted face template, binds a bounded Owner session through the restricted face-only socket, and checks that session during the run. Only after successful verification does it start motion-only activity sampling and send boolean activity events to the local Core. Raw frames remain transient and are not persisted or sent to Core. The activity signal does not identify the current person after the initial Owner verification and must never be treated as visitor identification or intent.
- PresenceGreetingPolicy is wired through PresenceChatService, daemon Mission Control, the local same-origin sidecar routes, the camera helper, and the Presence visual controller. It remains default-off and requires the explicit Owner action, a valid Owner face session, Core camera capability, and OS portal permission. It emits only a neutral, tool-free transient greeting and suppresses it during an active conversation or quiet hours; current conservative engineering defaults are 22:00–08:00 quiet hours, five minutes of Presence-chat inactivity, at most two greetings per local day, and a two-hour cooldown. These defaults are not yet Owner-approved preferences, and the idle signal is Presence-chat inactivity rather than system-wide desktop idle. The separate non-identifying visual-activity mode is not a person detector and is not connected as a general visitor-tracking feature. The face-verification NixOS option remains disabled by default; no face credential is enrolled and the production similarity threshold is not qualified on the Dell, so the UI correctly reports visual presence unavailable.
- The Core capability registry separates host.voice routing from host.microphone capture; microphone and camera sensor capabilities (host.microphone, host.camera) are disabled and locked by default. A sensor adapter must satisfy both Core Owner governance and the interactive desktop's OS permission broker; capability enablement alone never grants raw device access. Ambient voice uses local wake/VAD/STT, a persistent listening indicator, immediate pause/stop controls, and no raw audio/transcript retention by default. The voice helper is Owner-started and does not autostart. Microphone capture requires Core host.microphone authorization, OS permission, and explicit Start. The trusted-device provider is separately wired through a group/UID-restricted UNIX socket and Linux client bridge; the private key stays on the companion device and Owner sessions pass only through inherited FIFOs. Both NixOS identity-verification options remain disabled by default. See the L144 independent Owner-verification evidence for implementation and qualification status; Android APK and physical-device qualification remain pending.
- Speech Dispatcher is not bundled; TTS is reserved for Sovereign's local voice service rather than a system-wide speech daemon.

## Presence voice controls

The packaged Presence window includes a persistent microphone/voice status panel. **Start Voice** is an explicit Owner action; application launch never starts the voice agent. The primary control changes to Pause Microphone or Resume Voice according to the backend-reported state, and Stop terminates the foreground agent. Closing Presence while the agent is alive—including during startup and pause/resume transitions—sends Stop and keeps the window open until process exit is verified. Stop is available during startup as soon as the child identity can be checked. The status is derived from the owner-private PID/state file and process verification; the UI does not infer that the microphone is active merely because a process was launched.

The base Presence package remains UI-only and discovers `sovereign-voice-agent` and `sovereign-camera-portal` helpers from `PATH`; the optional stacks are not added to the Presence UI closure. The desktop integration installs the camera helper independently of Owner face-verification enablement, and `sovereign.desktop.voice.enable` now defaults true so the voice helper is available by default. Package availability does not enable either sensor: visual activity remains unavailable until an Owner face credential is enrolled and the similarity threshold is qualified; camera capture still requires Core `host.camera` authorization, the restricted helper IPC boundary, OS portal permission, and explicit Owner action. Microphone capture requires Core `host.microphone` authorization, OS permission, and explicit Owner action. Neither sensor starts automatically. Setting `sovereign.desktop.voice.enable = false;` still omits the voice runtime package. Physical microphone, wake-word and Whisper acceptance remains pending.

### Voice UI verification

The headless Godot regression includes:

    godot --headless --path apps/presence --script res://tests/voice_agent_controller_test.gd
    godot --headless --path apps/presence --script res://tests/presence_voice_controls_test.gd

These tests use a synthetic local process and never open PipeWire. They verify no autostart, explicit Start/Pause/Resume/Stop, truthful lifecycle state, and the window-close stop handshake. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/PRESENCE-VOICE-CONTROLS-2026-12-17.md`.

## Trusted-device companion

The initial Android companion source is in `apps/companion/android` and its protocol reference/tests are in `apps/companion/protocol`. It is an offline signing endpoint only; no Core Owner-session token is stored on the phone. See `apps/companion/README.md` for the host/phone enrollment and verification flow, device-loss recovery, permissions and build limitations. Android APK/AAB and physical-device qualification are pending.

## Run

After installing the Nix package, launch the desktop entry or run:

    sovereign-presence

The packaged launcher selects X11/XWayland when both `WAYLAND_DISPLAY` and `DISPLAY` are available, preserving the avatar-only XShape input region on KDE Wayland. For source development, use `godot --display-driver x11 --path apps/presence` when XWayland is available. A deliberate native-Wayland probe can use `godot --display-driver wayland --path apps/presence`; that backend currently has no mouse-passthrough implementation.

The API defaults to http://127.0.0.1:8769. The HTTP client uses same-origin loopback requests. If the Core API is not running, the avatar remains visible and reports the connection state.

## Developer verification

From the repository root, run the complete eight-script Presence headless regression suite with:

    for test in avatar_state_test.gd passthrough_polygon_test.gd \
      presence_visual_controls_test.gd presence_voice_controls_test.gd \
      presence_appearance_controls_test.gd presence_model_import_test.gd \
      visual_activity_controller_test.gd voice_agent_controller_test.gd; do
      godot --headless --path apps/presence --script "res://tests/$test"
    done

The avatar-state test verifies offline/speaking transitions, profile palette/scale application, replaceable model animation mapping, and invalid-root fallback. The appearance-controls test verifies F7/Escape lifecycle, no sensor autostart, strict six-digit hex validation, live palette/scale changes, local save/reload, default reset, available animation clip discovery, valid/invalid six-state mapping, playback selection, blank-map stop behavior, and mapping persistence. The model-import test builds a synthetic triangle GLB and verifies self-contained import, external URI/extension rejection, content-addressed local storage, tamper detection, startup restoration, and Use base model reset. The alpha-silhouette test covers a connected humanoid silhouette with concave arm/torso and leg gaps, verifies that opaque limbs remain inside the input contour, and excludes a detached decorative component. Fully transparent, out-of-bounds, and invalid-step inputs produce no contour. It is excluded from the installed runtime package. The reconciled L147 Nix Presence package is version `0.2.2-l147` (a distinct package identity from the active L144 host generation). Its build-time editor import generates and verifies the global script class cache; the packaged headless runtime smoke passes. The UI package passes the 600 MB closure gate with voice and camera helpers excluded as optional providers. All eight Godot 4.7.2 Presence scripts pass, including tests for missing optional providers. Exact GUI/GPU renderer acceptance and host desktop-package activation remain pending. Earlier Owner manual acceptance confirms the prior XWayland runtime's 792-vertex contour, opaque-body inclusion, transparent-leg-gap exclusion, terminal click-through and avatar-to-chat behavior. That evidence does not qualify the new appearance/model panel in a live desktop session; its XWayland/Wayland pointer behavior remains an Owner acceptance gate. The temporary magenta rectangle used during diagnosis was not an app feature and its earlier layer-order attempts were invalid. The normal chat panel uses a 0.94-alpha dark navy/teal background and is intentionally near-opaque. Interactive z-order and monitor-change behavior remain unqualified. The synthetic XTest route is not reliable under the current KWin Wayland session. Native Wayland pointer pass-through remains deferred. For a physical-pointer acceptance test, run python3 apps/presence/tests/x11_passthrough_acceptance.py --manual from a terminal in the same desktop session. It displays a small green marker through a transparent area, waits for a real click on that marker, then asks the operator to hover over the avatar body and press Enter so the script can verify opaque-region ownership. The manual test must use only a 16×16 green marker beneath the selected transparent pixel; it must never map a full-window black target over the desktop. The manual test has not yet been run on the Owner's physical pointer. Evidence: `docs/os2.0/evidence/L143-temporary-core-presence/manual-pointer-acceptance-2026-12-15.md`.

## Desktop behavior notes

The preferred layout is a dedicated second monitor. With one display, the window is placed on the primary display. KDE Plasma Wayland may manage window placement and z-order independently of application requests; verify actual behavior on the target session. If the compositor ignores app-driven positioning or always-on-top, use a narrowly scoped KWin window rule or compositor adapter rather than weakening desktop security globally.

The procedural avatar is a replaceable engineering placeholder, not a final embodiment design.


## Voice Talk transcript-output privacy correction — 2026-12-16

Removed the recognized-transcript console echo from the Voice Talk wrapper. The transcript remains process-local for the authorized route but is no longer printed to terminal output. The mocked regression now asserts that neither typed nor captured transcript text appears in wrapper output. Isolated rootless Podman verification passed: shell syntax checks plus `sovereign_voice_talk_smoke_test.sh`, exit 0 (`VOICE_TALK_SMOKE_OK`). No real microphone, Whisper, PipeWire, Piper, daemon, or production service was exercised. Evidence: `evidence/L143-temporary-core-presence/voice-talk-transcript-output-privacy-2026-12-16.md`.


## Voice Talk typed-input capability separation — 2026-12-16

Typed `--text` input no longer requires the microphone-capture capability because it does not open a capture device. The transcript-bound `host.voice` route remains mandatory. Captured-audio mode still checks `host.microphone` before recorder/Whisper invocation. Isolated rootless Podman shell syntax and smoke test passed, exit 0 (`VOICE_TALK_SMOKE_OK`). No real audio or hardware access. Evidence: `evidence/L143-temporary-core-presence/voice-talk-typed-input-capability-separation-2026-12-16.md`.


## Voice Talk PipeWire-only capture boundary — 2026-12-16

Removed the direct ALSA `arecord` path. Captured-audio mode now requires `pw-record`, fails closed if PipeWire recording is unavailable, and remains behind the Core microphone capability check. Regression test proves the PipeWire mock is invoked only after authorization and the ALSA sentinel is never invoked. Isolated rootless Podman syntax and smoke test passed, exit 0 (`VOICE_TALK_SMOKE_OK`). This enforces the PipeWire session path but does not prove real capture or a separate portal grant. Evidence: `evidence/L143-temporary-core-presence/voice-talk-pipewire-capture-boundary-2026-12-16.md`.


## Voice Talk PipeWire package dependency alignment — 2026-12-16

Removed `alsa-utils` from the Voice Talk package wrapper and desktop voice module. PipeWire remains a runtime dependency; its ALSA compatibility service setting is unchanged. Both Nix expressions parsed successfully, the Voice Talk derivation evaluated successfully at `/nix/store/lgchmfbddkd8zx511590lm9msx5jy9a9-sovereign-voice-talk-0.2.0-os2.drv`, and the isolated wrapper smoke test passed. This is not a package build or real audio qualification. Evidence: `evidence/L143-temporary-core-presence/voice-talk-pipewire-package-alignment-2026-12-16.md`.


## Voice text stdin transport privacy — 2026-12-16

Voice Talk now sends transcripts and replies to the Sovereign CLI and Presence chat helper over stdin rather than command-line arguments. Added CLI `voice-route --stdin`, helper `--stdin`, and wrapper `--text-stdin` while retaining legacy positional compatibility. Regression tests assert the text is absent from process-argument logs. Focused CLI build, CTest voice-router, transcript-retention, wrapper smoke, Python helper contract, and syntax checks all passed. No real audio or production services were used. Evidence: `evidence/L143-temporary-core-presence/voice-stdin-transport-privacy-2026-12-16.md`.


## Owner-started wake-word voice agent — 2026-12-16

Added an explicitly launched, foreground local wake-word agent with Core microphone capability checks before capture and periodic rechecks, PipeWire-only streaming capture, local `pyopen-wakeword` detection, bounded command audio, local Whisper, and stdin-only transcript routing. Default model `okay_nabu` is configurable. KDE launcher is owner-invoked; no login autostart or background service is enabled. Terminal shows listening status; Ctrl-C/SIGTERM stops capture. Python policy tests, CTest, Voice Talk, Presence API, retention tests, Nix parser/evaluation, and a stub packaging smoke build passed. No real mic/Whisper/Piper/live daemon was used. GUI pause/listening indicator and custom wake phrase remain future work. Evidence: `evidence/L143-temporary-core-presence/owner-started-wakeword-voice-agent-2026-12-16.md`.


## XDG camera portal and PipeWire probe — 2026-12-16

Added standalone `sovereign-camera-portal` with Core `host.camera` pre-gate, XDG camera portal consent, portal-provided PipeWire remote, and a one-frame transient GStreamer appsink capture path. The helper is not installed or auto-started. Standalone C++20 build and camera gate CTest passed; GStreamer `pipewiresrc fd` support and Nix derivation evaluation were confirmed. The full package realization was stopped after Nix planned 1,118 derivations (exit 143, intentional deferral). No portal prompt or camera frame was requested. This is not continuous person/owner detection; owner attribution remains unresolved. Evidence: `evidence/L143-temporary-core-presence/camera-portal-pipewire-probe-2026-12-16.md`.


## L144 encrypted Owner face-template storage groundwork — 2026-12-16

Core now contains an AES-256-GCM encrypted Owner face-template storage primitive and a systemd credential key reader. The matching NixOS option `sovereign.ownerFaceVerification.enable` is disabled by default; when explicitly enabled after the TPM2 credential is provisioned, the daemon receives the key through `LoadCredentialEncrypted` and the camera portal helper is installed for manual use. This does not enable `host.camera`, request portal consent, start camera capture, enroll a face, or grant Owner authority. The encrypted store is connected to the local matcher, Owner-session-gated enrollment/revocation API, active liveness challenge, and bounded camera/Core proof transport. Physical camera enrollment and secure physical erasure remain unqualified. File removal is logical deletion only; secure physical erasure/per-template key destruction is not yet qualified. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/FACE-TEMPLATE-STORAGE.md`.


## L144 local face matcher backend — 2026-12-16

Pinned OpenCV Zoo YuNet/SFace model artifacts are now packaged by Nix and a CPU-only OpenCV matcher can load them, detect a single face, extract a 128-component feature vector, and expose pose geometry for a future active liveness challenge. The matcher returns raw similarity only; no production threshold or liveness assurance is asserted. The encrypted template store and matcher are now connected to Owner-session-gated enrollment/verification and the manual camera portal proof path. The feature remains disabled by default, the camera capability remains separately locked, and no real camera or biometric data has been accessed. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/FACE-MATCHER.md`.


## L144 active face challenge and enrollment APIs — 2026-12-16

Core now has a local face verification provider that issues one-time randomized pose challenges, validates a version-2 17-frame packet with eight randomized actions and Core challenge-ID binding, and stores only an encrypted aggregate embedding during explicit enrollment. Cross-challenge byte-for-byte replay is rejected before frame analysis. Enrollment and revocation require an existing Owner session and audit-chain success. The production similarity threshold remains unqualified and face verification is fail-closed. The provider is wired through SovereignHost and the manual camera portal helper over a restricted face-only UNIX socket; no camera is opened and no real biometric data is used until Owner and OS consent are separately granted. This authentication flow is separate from any future opt-in visual-presence/greeting feature. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/FACE-LIVENESS-AND-ENROLLMENT.md`.


## L144 SovereignHost integration — 2026-12-16

The local face provider is now wired into `SovereignHost` behind the disabled-by-default `sovereign.ownerFaceVerification.enable` NixOS option. The daemon loads the encrypted template key and pinned models but never opens the camera. The face threshold remains unqualified and verification is fail-closed. Camera capture and visual-presence/greeting are separate portal-controlled capabilities and are not yet enabled. Host/model integration passed its focused test without camera access or biometric data. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/HOST-INTEGRATION.md`.


## L144 camera/Core Owner-face bridge — 2026-12-16

The earlier L144 status notes above are superseded for the camera/Core transport: the standalone `sovereign-camera-portal` helper is now wired to the Core Owner-face enrollment, verification, and revocation APIs through a restricted daemon UNIX socket. The daemon itself still never opens the camera. Face enrollment performs an Owner-session and `host.camera` preflight, then asks the XDG desktop portal for permission, and only after approval starts the one-shot Core challenge. Verification obtains portal permission before starting its challenge. A PipeWire remote and bounded transient GStreamer capture pipeline are opened only after both gates succeed.

The helper remains a foreground/manual command; it is not auto-started and does not grant camera access by itself. The NixOS `sovereign.ownerFaceVerification.enable` option remains disabled by default. When enabled, the normal desktop account (UID >= 1000) joins only `sovereign-presence-control`; it is not a member of `sovereign-camera`. The root-owned NixOS security wrapper executes the ELF camera-helper launcher with the `sovereign-camera` effective group (setgid mode 2551: execute-only for other users). Ordinary Presence IPC rejects every `owner-face-*` request. A second Core socket at `/run/sovereign/owner-face.sock` is group-restricted to `sovereign-camera`, UID-restricted to the configured desktop UID, and accepts only `owner-face-*` operations. The helper routes enrollment, verification, proof submission, and revocation through that socket; ordinary Presence controls remain on the separate Presence-control socket. This is a software process/IPC boundary, not hardware camera attestation or protection against a compromised same-user process that can invoke the approved helper.

Face verification returns a bearer Owner session only through an inherited write-only FIFO supplied via `SOVEREIGN_OWNER_SESSION_FD`; terminal and regular-file descriptors are rejected, and the token is never printed or written to a file. Raw frames/proof data are transient and explicitly cleansed. The active camera indicator and stop handling remain visible in the helper.

## Non-identifying visual-activity detector foundation — 2026-12-17

`core/presence/VisualActivityDetector` is a pure in-memory motion-signal processor. It downsamples each BGR frame to a 32×24 luminance grid, requires two consecutive frames with at least 36 changed cells, and holds the activity signal for five seconds. It retains only the 768-byte previous sample; it does not retain raw frames, identify people, run face matching, or infer Owner identity. Synthetic-frame tests cover noise rejection, debounce, activity hold/expiry, malformed frames and monotonic timestamps. Evidence: `docs/os2.0/evidence/PRESENCE-VISUAL-ACTIVITY-DETECTOR-2026-12-17.md`.

This is a motion/activity signal, not a person detector: lighting changes, pets, screens and other movement can trigger it. It is not connected to a camera or Presence UI. Camera capability and OS permission remain separately required, disabled and locked by default. The daemon accepts only a boolean activity event and schedules a neutral, tool-free transient greeting only after the separate Core policy passes.

`core/presence/PresenceGreetingPolicy` is wired to `PresenceChatService`, the daemon Mission Control handler and local same-origin sidecar routes. It requires explicit runtime opt-in, visual activity, Core camera capability, portal-permission confirmation, no active conversation, no quiet hours, five minutes of Presence-chat inactivity, no more than two greetings per local day, and a two-hour cooldown. These are conservative engineering defaults, not Owner-approved preferences. Runtime opt-in and counters reset on daemon restart; the idle signal is not yet system-wide. The UI and camera adapter are not connected, so no automatic greeting can occur yet. Evidence: `docs/os2.0/evidence/PRESENCE-GREETING-SERVICE-INTEGRATION-2026-12-17.md`.

Qualification: full build 160/160, CTest 139/139, camera gate 1/1, host-provider plus socket integration 2/2, Nix module assertions/evaluation, and `git diff --check` pass. The complete suite's two Mission Control status/catalog tests ran against a temporary unprivileged test socket; the real service socket was not relaxed. No camera prompt, stream, real face, biometric enrollment, face verification, Owner session issuance, host activation, or service restart occurred. The full Nix camera derivation realization is still unqualified. Owner threshold calibration and adversarial presentation-attack qualification remain open. Separate visual-presence/greeting is still a future opt-in capability and must not reuse face identity or visitor tracking. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/CAMERA-CORE-IPC.md` and `HOST-INTEGRATION.md`.


## L144 trusted-device Core provider — 2026-12-16

The independent trusted-device Owner authentication provider and IdentityService lifecycle are now implemented and tested. Pairing is initiated only from an active Owner session. The paired device signs a one-shot Ed25519 challenge bound to the purpose, credential ID, Owner principal, random nonce, public-key fingerprint and expiry. Sovereign persists only the device public key, credential ID, Owner principal binding and creation time; the private key stays on the paired device. A bad signature consumes the challenge, replay is rejected, and expiry uses both wall and monotonic clocks. Revocation invalidates sessions issued by that credential only. The method creates the same Owner principal as face verification, with separate audit provenance and no proximity-only trust.

The Core provider is now wired into SovereignHost and IdentityService behind the separate opt-in `sovereign.ownerTrustedDeviceVerification.enable` NixOS option (disabled by default). The daemon reports readiness, and the Host test proves registry persistence across restart plus method-specific session revocation. The restricted daemon socket and Linux CLI/FIFO bridge are implemented. Exact-source daemon/CLI/Host targets compile and link, and focused unprivileged CTest passes 4/4 across face Host, trusted-device Host/IPC lifecycle, CLI/FIFO privacy and the shared socket boundary. Exact-current-source Nix daemon/CLI package qualification remains pending. The Android companion source now provides offline Ed25519 signing with Android Keystore, strong-biometric confirmation, one-key rotation/rollback, and Core-revocation-gated local deletion. Android APK build and physical-device qualification remain required before this path is production reachable. Full build 160/160 and CTest 141/141 pass; Nix default/enabled option evaluation passes. Evidence: docs/os2.0/evidence/L144-independent-owner-verification/TRUSTED-DEVICE-PROVIDER.md and TRUSTED-DEVICE-HOST-INTEGRATION.md.


## L144 foreground voice-agent signal-safe shutdown — 2026-12-17

The foreground wake-word agent now turns SIGINT and SIGTERM into an orderly shutdown. It terminates and waits for the PipeWire recorder, escalates to kill after a three-second timeout, closes the recorder pipe and wake-word resources, and restores the previous signal handlers. Repeated stop signals do not interrupt teardown. The Core microphone capability preflight and periodic rechecks remain unchanged; the agent is still Owner-launched and foreground-only. Isolated rootless Podman Python syntax and regression passed 15/15, including SIGTERM injected during the mocked audio-read path and forced-kill escalation. No microphone or live audio was used. The persistent Presence listening indicator and Start/Pause/Resume/Stop controls are implemented and mock-tested; physical microphone, wake-word and Whisper acceptance remain pending. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/VOICE-AGENT-SIGTERM-CLEANUP.md`.

## L144 foreground voice-agent control protocol — 2026-12-17

The manually started foreground wake-word agent now exposes a narrow Presence integration contract:

- It writes only `PID:STATE` to `$XDG_RUNTIME_DIR/sovereign-voice-agent.status`. The runtime directory must be a real directory owned by the current user and inaccessible to group/other users; the status file is mode 0600, opened without following symlinks, and contains only an allowlisted lifecycle value.
- States are `STARTING`, `LISTENING`, `CAPTURING`, `TRANSCRIBING`, `ROUTING`, `PAUSED`, `STOPPED`, and `ERROR`. Audio and transcript data are never written to the status file.
- `sovereign-voice-agent --control pause|resume|stop|check PID` accepts only fixed actions and verifies that the target PID is owned by the same user and is running the exact packaged agent script, then signals through a Linux pidfd to avoid PID-reuse substitution.
- Pause stops and reaps PipeWire before the agent reports `PAUSED`. Resume performs a fresh Core `host.microphone` capability check before creating a new recorder. Stop uses the orderly SIGTERM cleanup path.

This is the process-side backend only. The persistent Presence GUI indicator and explicit Start/Pause/Resume/Stop buttons are implemented and mock-tested; actual microphone capture still requires separate Core and OS permission and remains unqualified. The application must not start the agent automatically on launch, and microphone access still requires both Core authorization and the OS desktop permission. Evidence: `docs/os2.0/evidence/L144-independent-owner-verification/VOICE-AGENT-PAUSE-RESUME-CONTROL-PROTOCOL.md`.
