# Recovery Source C and GitHub Comparison Audit

**Audit date:** 2026-12-24\
**Host:** Dell5560, Fedora Linux\
**Scope:** Read-only inventory and Git-history comparison. No source card contents were modified. No historical implementation was merged into the Genesis repository.

## Executive findings

Recovery Source C is a recent Git bundle backup created on 2026-12-22. It contains the substantive Sovereign AI-native operating-environment repository history through the L146/L147 preservation state. Its checksums, bundle verification, and Git object integrity checks passed.

**Superseded by the Owner-provided clone on 2026-12-25:** the earlier search identified `Sovereign-Technology/Sovereign-os`, which is a different browser-based peer-to-peer project and is not the remote used by the Owner's clone. The Owner has now cloned `https://github.com/tjaye904-sketch/sovereign-os.git` into `~/Projects/sovereign-archives/sovereign-os-github/sovereign-os`. Its local `main`, `origin/main`, and HEAD all resolve to `52e9efeb5063db34a37181d4276834d6f53908d1`, exactly matching SD1's verified December 22 bundle `main`. The working tree is clean and `git fsck --full --strict --no-reflogs` reports no errors. This establishes exact source-history identity between the clone and SD1. The earlier `Sovereign-Technology` finding remains a separate, unrelated repository and must not be conflated with this clone.

## Recovery Source C — `SOVEREIGN_GIT`

Mounted path: `/run/media/$USER/SOVEREIGN_GIT`\
Device: `/dev/mmcblk0p1`\
Filesystem: ext4; label `SOVEREIGN_GIT`\
Bundle: `Sovereign/sovereign-os-all-refs-2026-12-22.bundle`\
Bundle size: 64,459,297 bytes

SHA-256 values verified against the card's `SHA256SUMS`:

- Bundle: `51dcc97f1fbe4567cad92cfb2844f8c7069bbdc0e2f30c10ef7fd19335da6315`
- Ref inventory: `8e8386673ffe7272947be8a91cc11d94fa0fcaec0d07db8bb87201dba97db0d2`

Validation:
- `sha256sum -c SHA256SUMS`: passed.
- `git bundle verify`: passed; 483 advertised refs.
- Fetched into a separate temporary bare audit repository at `/tmp/sovereign-git-audit.KA2izw/audit.git`; source card was not altered.
- Recovered ordinary refs: 165 heads, 170 remote-tracking refs, 88 tags, 49 archive refs, 6 agent checkpoint refs, and 1 stash ref (479 ordinary refs total). The bundle inventory also contains four special worktree/HEAD pseudo-refs.
- Object database before and after GitHub comparison fetch: `git fsck --full --strict --no-reflogs` passed with no reported errors.
- Bundle main and origin/main both resolve to `52e9efeb5063db34a37181d4276834d6f53908d1`, dated 2026-12-22, subject `docs(governance): record L146 artifact preservation`.

Important recovered refs include:
- `main` / `origin/main`: `52e9efeb5063db34a37181d4276834d6f53908d1`
- `leap/L119-intelligence-native-operating-environment`: `37786caf11043eb7cca0c29f3fe9651270b58c3c`
- `leap/L135-ai-native-architecture-realignment`: `be0429d3137fd5484e8f75c83bc91c73c860e0ce`
- `leap/L144-independent-owner-verification`: `f5fc88de17c595410e111a1ac88091b84074677c`
- `leap/L146-local-core-architecture`: `389716c5a1f86644b47f0a928d0ecbf62f38a61d`
- `leap/L147-branch-reconciliation`: `cd9d3464f999dc79836e1413616f7e74cc3d752c`

The recovered `main` tree contains the expected source repository structure, including `core/`, `apps/`, `docs/`, `deploy/`, `nix/`, `testing/`, `SOVEREIGN-OS-CANONICAL-BUILD-SPEC.md`, and `handoff.md`. Its README explicitly describes Sovereign as an AI-native operating environment.

## Public GitHub comparison

Repository discovered by searching for `sovereign-os`: [Sovereign-Technology/Sovereign-os](https://github.com/Sovereign-Technology/Sovereign-os). The connector reports read-only access (pull allowed; push not allowed). The authenticated repository listing did not return this repository.

Live `git ls-remote` result:
- Only `refs/heads/main` was advertised.
- GitHub main: `2bc1ba658c9a2d16a26c801737bc6d30260209d5`, dated 2026-03-06, subject `Add files via upload`.
- No tags were advertised.

History comparison in the temporary bare audit repository:
- `git merge-base refs/github/heads/main refs/recovered/heads/main`: no result; the histories have **no common ancestor**.
- GitHub main has 74 reachable commits.
- Recovery Source C main has 748 reachable commits.
- These are separate-history totals, not ahead/behind counts.

Content comparison:
- GitHub main's root tree contains browser application files such as `identity.html`, `governance.html`, `transport.js`, `sovereign_fsm.js`, and a ZIP archive.
- Its README describes “SOVEREIGN OS v6.0” as a browser-based peer-to-peer operating environment.
- Recovery Source C contains the AI-native operating-environment source tree described above.
- This is a material project/content mismatch, not ordinary branch drift.

**Decision:** Do not fetch/merge GitHub main into the recovered AI-native repository, do not overwrite the bundle's history with GitHub main, and do not push the new Genesis repository to this remote. First confirm whether this public GitHub repository is actually the user's intended repository and why its content/history differs.

## Other recovery sources and limits

The three copied SD-card sources were subsequently located under `~/Projects/sovereign-archives` and audited in [Recovery Archive Lineage Audit](RECOVERY-ARCHIVE-LINEAGE-AUDIT-2026-12-24.md). The SD2 repository snapshots, auxiliary archives, and Git ancestry are now verified as documented there. SD3 is the bootable NixOS 24.11 deployment media.

Encrypted host-state archives were not decrypted or imported. One SD2 LUKS host-state image has a manifest/file size discrepancy and is not restore-qualified pending investigation.

## Genesis repository status

Local path: `~/Projects/sovereign-intelligence`\
Branch: `main`\
State: 16 Markdown documents plus `.gitignore`; no commit yet; no remote configured. Git author name/email are not configured. No recovered implementation has been copied or merged into this repository.

## Next controlled steps

1. Inspect the 188 commits after L142 and map L143-L147 implementation, tests, and evidence to Genesis requirements.
2. Inventory the additional-worktrees and temporary-workspaces archives selectively in isolated staging.
3. Investigate the LUKS host-state manifest/file-size discrepancy before any restore qualification.
4. Compare the bootable SD3 media against the source tree's ISO build outputs and release manifests.
5. Confirm the intended GitHub repository identity with the Owner before treating any remote as authoritative.
6. Configure the Owner's Git identity and commit the Genesis documentation baseline only after the Owner supplies/approves the author identity.

**Audit conclusion:** SD1 is the newest verified Git source, and SD2 is its proven ancestor with no unique reachable commits beyond the SD1 mainline. SD3 is deployment media. The discovered public GitHub repository remains a separate, unconfirmed history. See [Recovery Archive Lineage Audit](RECOVERY-ARCHIVE-LINEAGE-AUDIT-2026-12-24.md) for the consolidated evidence.
