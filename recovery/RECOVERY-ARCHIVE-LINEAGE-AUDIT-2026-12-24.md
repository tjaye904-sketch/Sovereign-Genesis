# Recovery Archive and Git Lineage Audit

**Audit date:** 2026-12-24\
**Host:** Dell5560, Fedora Linux\
**Archive root:** `~/Projects/sovereign-archives`\
**Scope:** Read-only inventory, checksum validation, compressed archive integrity, and Git ancestry comparison. No source archive was modified. One repository snapshot was extracted into isolated temporary staging at `/tmp/sovereign-archive-compare-20261224` solely for Git inspection.

## Executive findings

All three SD-card copies are present locally. The most important result is that the December 22 Git bundle (SD1) is a direct continuation of the December 13 repository snapshot (SD2), not an unrelated history:

- SD2's repository snapshot is exactly at commit `6037b7479c1004d1c6e5af47ab4cffb73561a0d7` (L142).
- That exact commit is the merge base of SD2's L142 branch and SD1's December 22 `main`.
- SD2 has 0 commits not reachable from SD1 `main`.
- SD1 has 188 commits beyond SD2 L142 `main`.
- The SD1 bundle's own object database passes strict fsck with no reported errors.

This establishes a continuous, verifiable source lineage from the December 13 L142 snapshot through the December 22 L146/L147-preservation state. SD1 is the newest Git history; SD2 supplies earlier complete repository snapshots, auxiliary worktrees, workspaces, and host-state archives.

## Three copied SD-card sources

### SD1 — `sovereign-backup-sd1` (Git bundle)

Path: `sovereign-backup-sd1/Sovereign/`

- Bundle: `sovereign-os-all-refs-2026-12-22.bundle` (64,459,297 bytes).
- Ref inventory: `bundle-refs.txt`.
- `SHA256SUMS` verification: both files PASS.
- `git bundle verify`: passed; 483 advertised refs.
- Fetched into a separate temporary bare audit repository; source bundle left unchanged.
- Recovered ordinary refs: 165 heads, 170 remote refs, 88 tags, 49 archive refs, 6 agent checkpoints, 1 stash ref; four special worktree/HEAD pseudo-refs also appear in the bundle inventory.
- `git fsck --full --strict --no-reflogs`: passed with no output/errors.
- `main` and `origin/main`: `52e9efeb5063db34a37181d4276834d6f53908d1`, 2026-12-22, `docs(governance): record L146 artifact preservation`.

Key refs include:
- L119: `37786caf11043eb7cca0c29f3fe9651270b58c3c`
- L135: `be0429d3137fd5484e8f75c83bc91c73c860e0ce`
- L144 independent owner verification: `f5fc88de17c595410e111a1ac88091b84074677c`
- L146 local Core architecture: `389716c5a1f86644b47f0a928d0ecbf62f38a61d`
- L147 branch reconciliation: `cd9d3464f999dc79836e1413616f7e74cc3d752c`

### SD2 — `sovereign-backup-sd2` (repository and host recovery archives)

Path: `sovereign-backup-sd2/Sovereign/`

Contains:
- Four complete repository snapshots: pre-L142, pre-3f28b9d, pre-6037b74, and current L142.
- Additional worktrees archive.
- Temporary workspaces archive.
- Sovereign service-state archive.
- NixOS host configuration archives.
- LUKS development and host-state images with manifests/checksum records.
- Git history snapshots, worktree status, and L142 backup manifest.

#### Repository snapshot checksums

All four actual file hashes match the recorded SHA-256 values:

| Snapshot | SHA-256 |
|---|---|
| pre-L142 | `b7364bbe9b4d13e352c2915a26b16e6577669c5433a86f6ddd6ac12c3a3b1e2a` |
| pre-3f28b9d | `5985908526aba669b27aa7782891e744a48e20172ab00bc08e5cd118f46a3197` |
| pre-6037b74 | `13ee0326f29a41fdd48ef6d6423fcec2bcfb7085a28cf30bab0fcd1054ec4cbe` |
| L142 current | `94da83aa4cb8a2f211d3938abe0e6be5424aa6645dcc668579a4d4773ff7c692` |

The additional-worktrees and temporary-workspaces archive hashes also match their recorded values:
- `863b95b23cf0738289c4118d3bb031ced2d749428fc786459af6d5f93845f741`
- `04d27b2bda226ab06ca55fe394151e98a9bb31593533eff74f3ff0b80b1378dd`

All nine `.tar.zst` streams in SD2 passed `zstd -t`. Their tar directory structures were enumerated without extracting their contents. The service-state archive contains 26,666 entries; the temporary-workspaces archive 67,180; the additional-worktrees archive 24,630. These archives may contain sensitive credentials or state; do not import them wholesale.

Some detached checksum files contain absolute paths from the original SD mount, so running `sha256sum -c` unchanged from the new archive location fails to resolve those paths. The repository and two additional-project archive digests above were therefore computed directly against the copied files and compared to the expected digest values. The LUKS development-image manifest also has an expected checksum, but that multi-gigabyte encrypted image has not been rehashed in this pass.

#### Git lineage comparison

The latest repository snapshot was extracted to temporary staging, not into Genesis:

`/tmp/sovereign-archive-compare-20261224/sd2-current/sovereign-os`

It reports:
- Branch: `leap/L142-disposable-nixos-vm-and-release-qualification`
- HEAD: `6037b7479c1004d1c6e5af47ab4cffb73561a0d7`
- Date: 2026-12-13 10:25:04 -0500
- Subject: `docs(L142): finalize SD backup manifest state`

The snapshot contains Git metadata, 154 local heads, 7 remote refs, and 87 tags. Its strict fsck command exited successfully but reported many dangling commits, trees, and blobs. These are retained unreachable objects, not reported object corruption; preserve them and do not run garbage collection or pruning.

The SD2 L142 commit is the exact merge base with SD1's December 22 main:
- Common base: `6037b7479c1004d1c6e5af47ab4cffb73561a0d7`
- SD2-only commits relative to SD1 main: 0
- SD1-only commits relative to SD2 L142: 188

Thus the SD1 bundle advances the same project lineage by 188 commits beyond the December 13 L142 snapshot. This resolves the earlier concern that the SD1 and SD2 histories might be unrelated.

#### LUKS manifest discrepancy requiring caution

The file `host-state/sovereign-host-state.L147.20261221T050851Z.luks` is 4,979,589,120 bytes in the copied archive. Its manifest says `IMAGE_BYTES=12884901888` (12 GiB). This size mismatch must be investigated before treating that particular host-state image as a complete, restorable backup. It has not been opened, decrypted, or modified.

The separate `development.luks.L147.20261221T040018Z` file is 18,588,368,896 bytes and has its own manifest/checksum record. The original active `development.luks` image is 34,359,738,368 bytes. No LUKS image was opened or decrypted.

### SD3 — `sovereign-os-iso-sd3` (bootable deployment media)

Path: `sovereign-os-iso-sd3/SOVEREIGN_OS/`

- Version file: `24.11.20250630.50ab793`.
- Contains boot kernel, initrd, EFI image, bootloader files, and `nix-store.squashfs` (3,510,231,040 bytes).
- This is deployment media, not an additional Git repository.
- Files were inventoried only; nothing was executed or booted.

## Public GitHub comparison

A previous public search found `Sovereign-Technology/Sovereign-os` at commit `2bc1ba658c9a2d16a26c801737bc6d30260209d5`; that is a separate browser-based peer-to-peer project with no common Git ancestor and is not the Owner's clone. On 2026-12-25 the Owner supplied a local clone at `~/Projects/sovereign-archives/sovereign-os-github/sovereign-os`, remote `https://github.com/tjaye904-sketch/sovereign-os.git`. Its local `main`, `origin/main`, and HEAD all exactly match SD1 `main` at `52e9efeb5063db34a37181d4276834d6f53908d1`; its working tree is clean and strict `git fsck` reports no errors. Therefore the Owner's GitHub clone and SD1 bundle are the same verified source history.

Do not merge or push to that remote until the Owner confirms its identity and intended role. It is not part of the verified SD1-SD2 source lineage.

## Genesis repository status

Local path: `~/Projects/sovereign-intelligence`. The Genesis design repository remains separate, with its founding documentation uncommitted and no remote configured. No recovered code has been copied or merged into it.

## Controlled next steps

1. Preserve SD1 and SD2 archives unchanged; keep the temporary audit repositories and extracted staging as evidence.
2. Inspect the 188 commits after L142 and compare the relevant branch/ref sets, with special attention to L143-L147, owner verification, Presence, Dell deployment, and repository reconciliation.
3. Inventory the additional-worktrees archive and temporary-workspaces archive selectively in isolated staging. Treat service-state and LUKS contents as sensitive; do not restore them wholesale.
4. Resolve the 12 GiB manifest versus 4.98 GB copied host-state image discrepancy before any restore qualification.
5. Compare the bootable SD3 media against the source tree's ISO build outputs and release manifests.
6. Map recovered requirements, implementations, tests, and evidence into Genesis. Port bounded capabilities only after architecture, security, licensing, and test review.

**Conclusion:** SD1 and SD2 are proven to be one continuous Git history. SD1 is the newest verified source baseline; SD2 provides earlier repository snapshots and additional recovery material. SD3 is the bootable deployment artifact. The Owner's GitHub clone (`tjaye904-sketch/sovereign-os`) is now verified to match SD1 exactly. The separate `Sovereign-Technology/Sovereign-os` search result is unrelated and excluded.
