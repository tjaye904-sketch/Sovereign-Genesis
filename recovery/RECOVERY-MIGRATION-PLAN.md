# Historical Recovery & Migration Plan

## 1. Objective
Recover and preserve useful engineering, implementation, documentation, configuration, and deployment evidence from both SD cards and historical GitHub/repository sources. Migrate selectively into the new architecture without losing provenance or conflating historical intent with current design.

## 2. Known recovery sources

### SD card A — SOVEREIGN_BACKUP
Previously inspected in this conversation. Reported contents include repository snapshots, historical worktree and temporary workspace archives, host configuration archives, manifests, and L147 encrypted host-state backups. Seven listed tar.zst archives and the service-state archive previously passed archive integrity checks. The backup was user-described as mirrored in GitHub; equivalence still requires verification.

Recorded archive hashes from prior inspection:
- Current repository: 94da83aa4cb8a2f211d3938abe0e6be5424aa6645dcc668579a4d4773ff7c692
- Pre-3f28b9d: 5985908526aba669b27aa7782891e744a48e20172ab00bc08e5cd118f46a3197
- Pre-6037b74: 13ee0326f29a41fdd48ef6d6423fcec2bcfb7085a28cf30bab0fcd1054ec4cbe
- Pre-L142: b7364bbe9b4d13e352c2915a26b16e6577669c5433a86f6ddd6ac12c3a3b1e2a
- Additional worktrees: 863b95b23cf0738289c4118d3bb031ced2d749428fc786459af6d5f93845f741
- Temporary workspaces: 04d27b2bda226ab06ca55fe394151e98a9bb31593533eff74f3ff0b80b1378dd
- NixOS host config: 1ae3fd7fbc66b912231e007bb24a0460225ea549ffe5040d2622012fa2fd7502

Hashes are historical records, not a substitute for re-verification during recovery.

### SD card B — SOVEREIGN_OS
Previously inspected as bootable Sovereign OS 2.0 installation media. Metadata identified NixOS 24.11, milestone WP-13, x86_64, Linux 6.6.94, and packaged components including daemon, CLI, first-boot, voice, Mission Control, chat, installer, and Ollama. The ISO/SquashFS was inspected without executing it. It is deployment media, not a source repository.

## 3. Preservation rules
- Keep both SD cards read-only during inventory.
- Never execute recovered binaries or scripts as part of inspection.
- Verify filesystem/image hashes and archive integrity before extraction.
- Extract into a dedicated staging area, not directly into the new source tree.
- Preserve original archives, timestamps, paths, Git objects, branch names, commit IDs, manifests, and hashes.
- Treat encrypted state as sensitive; do not decrypt or import without explicit need and authorization.
- Exclude credentials, private keys, tokens, personal data, and host-specific secrets from Git.
- Record every extraction and migration operation.

## 4. Inventory and classification
Classify each recovered item as reusable implementation candidate; historical implementation/reference; architecture or design evidence; test and qualification evidence; deployment/substrate adapter; host configuration or environment-specific artifact; sensitive state requiring separate protected handling; or obsolete, duplicate, corrupt, or untrusted. Do not delete originals after classification.

## 5. Migration method
1. Inventory and hash source artifacts.
2. Validate archives and Git repositories.
3. Recover Git refs, tags, branches, worktrees, and commit graph.
4. Compare snapshots and identify unique changes.
5. Map each candidate to current requirements and architecture.
6. Inspect security, licensing, dependencies, and platform coupling.
7. Port one bounded capability at a time behind stable interfaces.
8. Add or adapt tests before integration.
9. Preserve original source reference and migration rationale.
10. Verify, document, and commit each accepted slice.

## 6. Historical facts requiring fresh verification
Prior summaries mention L144 as the first Dell migration record and L147 as the second Dell migration attempt, with owner-verification and host integration work. Commit IDs and test counts in earlier notes must be rechecked against recovered Git objects before being treated as current facts.

## 7. Current recovery status

- **SD1 — `sovereign-backup-sd1`:** December 22 Git bundle; 483 advertised refs; checksums, bundle verification, and strict fsck passed. `main` is `52e9efeb5063db34a37181d4276834d6f53908d1`.
- **SD2 — `sovereign-backup-sd2`:** four repository snapshots, auxiliary worktree/workspace archives, service state, host config, and encrypted state. All repository snapshot hashes match; all nine tar.zst streams pass integrity checks. The latest snapshot is L142 at `6037b7479c1004d1c6e5af47ab4cffb73561a0d7`.
- **SD3 — `sovereign-os-iso-sd3`:** bootable NixOS 24.11 deployment media; inventoried, not executed.
- SD1 and SD2 are a proven continuous Git lineage: exact merge base `6037b7479c1004d1c6e5af47ab4cffb73561a0d7`; SD2-only commits 0; SD1 adds 188 commits beyond L142.
- The copied SD2 LUKS host-state image has a manifest/file size mismatch (12 GiB declared versus 4,979,589,120 bytes copied); do not treat it as restore-qualified until investigated.
- **Owner GitHub clone verified 2026-12-25:** `~/Projects/sovereign-archives/sovereign-os-github/sovereign-os`, remote `https://github.com/tjaye904-sketch/sovereign-os.git`, clean working tree, strict fsck clean, and local `main`/`origin/main`/HEAD exactly match SD1 `main` at `52e9efeb5063db34a37181d4276834d6f53908d1`. This is the same source history as SD1, not a competing branch.
- A separate search result `Sovereign-Technology/Sovereign-os` is a different browser-based P2P repository with unrelated history; do not conflate it with the Owner's clone.
- Full evidence is recorded in [Recovery Archive Lineage Audit](RECOVERY-ARCHIVE-LINEAGE-AUDIT-2026-12-24.md), [Recovery Source C Audit](RECOVERY-SOURCE-C-AUDIT-2026-12-24.md), and [Recovery Source D — L143–L147 Implementation and Deployment Audit](RECOVERY-SOURCE-D-IMPLEMENTATION-AND-DEPLOYMENT-AUDIT-2026-12-24.md).
- The host-state LUKS artifact's copied size and SHA-256 both disagree with its manifest; it is not restore-qualified and remains untouched.
- The recovered L143–L147 documentation has conflicting claims about persistent Dell host-source alignment. Resolve against live read-only host evidence before any rebuild, switch, or activation.
- No historical code was merged into Genesis, and no source archive or encrypted image was modified.
