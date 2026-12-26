# Recovery Source D — L143–L147 Implementation and Deployment Evidence Audit
Date: 2026-12-24
Status: first-pass read-only audit; no historical code migrated

## Scope and source identity

- Primary source: SD1 Git bundle, imported read-only into the temporary bare audit repository.
- Audited range: L142 base `6037b7479c1004d1c6e5af47ab4cffb73561a0d7` through SD1 `main` `52e9efeb5063db34a37181d4276834d6f53908d1`.
- The range contains 188 commits and the aggregate tree diff reports 471 files changed, 50,021 insertions and 1,560 deletions.
- SD2's latest repository snapshot is exactly the L142 base; it contributes no commits absent from SD1. This is one continuous history.
- The SD1 bundle's strict Git object validation passed in the earlier source audit. This report does not alter that bundle or any original archive.

## Implementation map — representative evidence

The 188-commit range is not 188 independent product features. It includes implementation, corrective changes, tests, documentation, merge/reconciliation work and operational evidence. The following is a thematic map, not a claim that every commit has received line-by-line review.

### L143 — Presence foundation, voice and sensor boundaries
- Temporary Core/Desktop Presence and unprivileged qualification: `87f0fa7`, `d52027a`, `2dd5581`.
- Avatar alpha contour and live Presence acceptance corrections: `07c403c`, `3bdbe4d`, with subsequent evidence commits.
- Voice Talk routed through Presence: `e95cb0b`; voice authorization before microphone capture: `91426b9`.
- Default-deny sensor capabilities: `22e7da5`; owner-started local wakeword agent: `68f0aaa`; camera portal probe: `b9188b2`.
- Privacy corrections include transcript output suppression, stdin routing and PipeWire-only capture. Sensor operations remain separately gated; implementation does not imply activation.

### L144 — Independent Owner verification, trusted device and Owner-bound Presence
- Owner verification session contract and qualification: `086d716`, `3888f8b`, `d508411`.
- Audit events, encrypted face templates, local matcher, enrollment/liveness and host integration: `f7f5ab0`, `fd250a9`, `1949800`, `616a57a`, `68fffee`.
- Trusted-device Core/provider/transport and Android companion: `e98e801`, `9a87018`, `c27a888`, `c115a93`.
- Face proofs are challenge-bound and replay/expiry hardened; threshold calibration is report-only and uses independent holdout validation. Evidence describes synthetic/inert test inputs. Real biometric acquisition, production threshold activation and hardware/device acceptance remain separate gates.
- Visual activity is non-identifying; Owner-bound greeting requires a valid Owner verification session. Motion alone is not identity proof.

### L145 — Capability inventory and observability
- Bounded metric envelope/store, unified capability inventory and host/model/tool/execution/audit metrics: `6c955ae`, `2bdf965`, `bc1eac9`, `ca033ed`, `4006c49`, `010207e`, `59997d9`, `f1f5317`.
- Owner-facing diagnostics are allowlisted: `a49c994`.
- Documentation states the initial metric store is in-memory and bounded; it excludes raw prompts, sensor frames and embeddings and does not itself start collectors or persist records. Do not overstate operational coverage beyond the collectors and evidence actually wired.

### L146 — Local Core direction and data/peer integrity
- Local-only Core direction: `19b0d10`.
- Durable local sync journal, peer-bundle validation and transactional/recoverable imports: `9507830`, `324ed9f`, `df5c135`.
- Owner-pinned peer authentication protocol: `beda430`.
- Read-only capability inventory projection: `1dc991f`.
- This direction is consistent with local-first, owner-governed operation; platform independence still requires explicit architecture work and adapter boundaries.

### L147 — Branch reconciliation, Dell acceptance and runtime alignment
- L144/L146 history merge: `80c4349`; L147 reconciliation merge: `32e1cad`; merged-tree qualification evidence: `580d91c`.
- Qualification packet records Release/Ninja 675/675, CTest 150/150, Sovereign Mesh 43/43, standalone Python 23/23, Mission Control sidecar Python 1/1, Nix outputs 7/7 and Godot Presence 8/8. These are historical recorded results for their identified trees and environments, not fresh tests on the current Fedora host.
- Dell runtime work includes alpha click-through corrections, local chat response filtering, rootless Podman storage isolation, host rollback tooling, and daemon/user-local release packaging.
- Handoff records explicitly leave important gates open: fresh physical pointer routing, network-denied final daemon operation, final isolated bounded-builder qualification, and final persistent system-generation activation. Owner-gated camera/microphone/face enrollment remain disabled absent explicit activation.

## Critical documentation conflict — Dell deployment state

The recovered documents are internally inconsistent about whether the persistent Dell host configuration was changed to L147:

1. `handoff.md` has a 2026-12-22 L144-runtime section saying `/etc/nixos/configuration.nix` still imports the preserved L144 worktree and that no host edit, switch or reboot occurred.
2. The same file's later “Dell L147 runtime alignment” entry says `/etc/nixos/configuration.nix` imports the merged L147 host module and was backed up/changed, while also saying no NixOS generation switch or reboot occurred and temporary `/run` overrides remain.
3. `docs/os2.0/HANDOFF.md` says persistent source alignment was not done and explicitly says no host configuration change occurred.
4. `docs/os2.0/STATUS.md` has a later supplement that describes persistent source import as L147, but also describes the current generation as unchanged pending Owner approval.

These statements may describe successive states, but the checked-in records do not provide a clean, unambiguous sequence that resolves the transition. The current Dell was inspected read-only on 2026-12-24 and is now Fedora Linux 45 (KDE); `/etc/nixos/configuration.nix` is absent, `/run/current-system` resolves only to the generic path, and the historical Sovereign systemd units queried are inactive. Therefore the current machine cannot validate the old NixOS L147 configuration claims. The historical NixOS configuration archives and dated host-state evidence must be reconciled separately. Do not run a NixOS switch, rebuild, or deployment based on these contradictory notes.

## Encrypted host-state backup discrepancy — NOT RESTORE QUALIFIED

File: `host-state/sovereign-host-state.L147.20261221T050851Z.luks`

- Manifest declares `IMAGE_BYTES=12884901888` (12 GiB).
- Actual copied file size: `4979589120` bytes.
- Manifest SHA-256: `ef00698fc56e19a2c42c5e311bcea3722d89496af52850bd13f064e7320a05aa`.
- Actual copied-file SHA-256: `f86dbdb098490f90d3468046552a401d0027188bee64803c70950f66b9126b4d`.
- Both size and hash disagree. The manifest's recorded clean-target restore and read-only LUKS reopen claims cannot be attributed to this copied file without resolving whether the source was truncated, the manifest belongs to another image, or the copy is otherwise incomplete.
- The file was not opened, decrypted, repaired, resized, or restored. Preserve it and its manifest unchanged. Do not use it as a recovery image until provenance and integrity are independently resolved.
- The separate L147 development LUKS image is a distinct artifact with its own manifest/checksum; do not conflate it with this host-state image.

## Auxiliary archives and deployment media

- The additional-worktrees archive contains a large preserved `home/nix-sovereign-os` tree and a `sovereign-os` worktree with a `.git` directory; it also contains a substantial `.venv`. This archive should be inventoried selectively in isolated staging, not bulk-merged.
- The temporary-workspaces archive contains OCI base images (Fedora, Ubuntu, Debian), build/test workspaces, extracted source trees and security research/build artifacts. Treat as historical build evidence and potentially untrusted execution material. Do not execute recovered scripts or binaries.
- SD3 is NixOS 24.11 bootable deployment media, not source. The copied tree exposes kernel/initrd/EFI/bootloader and `nix-store.squashfs`; only limited metadata files were found, with no standalone release manifest or checksum list in the inspected path. Source tree `iso/` and `dist/` contain build/configuration placeholders, not a directly comparable ISO artifact. Exact reproducible comparison remains open.

## Migration disposition

1. Preserve the SD1 bundle and all SD2 archives as immutable recovery sources.
2. Treat L143–L147 as a high-value implementation/evidence corpus, not a drop-in baseline for Genesis.
3. Map source modules to Genesis requirements and architecture, then port bounded capabilities behind OS-independent interfaces. Keep NixOS/Fedora integration in substrate adapters.
4. Reassess Owner verification, sensor privacy, local-only Core, peer authentication, observability and Presence against the current constitutions before accepting implementation.
5. Keep the host-state LUKS image quarantined until its size/hash mismatch is resolved.
6. Resolve deployment-state documentation with live read-only host evidence before any system activation.
7. No code has been copied or merged into Genesis as part of this audit.
