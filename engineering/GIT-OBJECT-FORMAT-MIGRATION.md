# Git Object-Format Migration Record — SHA-1 to SHA-256

**Date:** 2026-12-25 (Dell5560, Fedora 45)  
**Canonical remote:** `git@github.com:tjaye904-sketch/Sovereign-Genesis.git`  
**Original local format:** SHA-1  
**Target format:** SHA-256  
**Migration method:** Git `fast-export` / `fast-import` into a separate SHA-256 repository

## Why this migration was required

The local Genesis repository was initialized with Git's SHA-1 object format. The owner selected SHA-256 when creating the GitHub `Sovereign-Genesis` repository. The GitHub remote was reachable and SSH authentication succeeded, but a push dry-run correctly failed because the receiving repository does not accept the local repository's SHA-1 object format. This is a repository-format incompatibility, not an authentication or authorization failure.

The owner approved retaining the SHA-256 GitHub repository and migrating the local history. The original SHA-1 repository is preserved unchanged until the translated repository is fully verified and synchronized.

## Original-to-translated commit mapping

| Original SHA-1 commit | Translated SHA-256 commit | Subject |
|---|---|---|
| `57871c6245412036e1b24afae12ddbf26bc63a01` | `d92e2cb240a2691dbcdbd7b90891c948ee817b227bda3acdddca6c64e6195b29` | chore(genesis): establish Sovereign Genesis baseline |
| `884456448836e3bfb9fb7df97bc0593895e3e3cd` | `5751d1ecb14e4ca86cdc5e0c3e0ffbadd9b013442941c2738c0834aeaf541b06` | docs(governance): record LEAP-000 baseline and handoff |
| `708ee0cc6e3647c3a4a596c42c8d58ed5846176c` | `a5ab56d988fb12e6e456b86857dba8e1943927bf3325a1ce9fc064f5b35f8d68` | docs(governance): record LEAP-000 main integration |
| `27f0c6c5a3060c4429a938fbb2d1fe8ad6410337` | `6922f22ddb3b87ea580ac0ea41f1477ec569de24183cf5017026859c812525ad` | docs(governance): finalize local LEAP-000 handoff |
| `51ad619b9abce11217662534003be313c9c32007` | `61bf6d66e06474ea8538b2b21fcf0a0a79802dd2b1ec13bf6629ff81587b13cc` | docs(governance): finalize LEAP-000 remote handoff |
| `ed4001e465c3cdbdf85be30e97d6dd7f3b08efef` | `9d1f2fa5fd1c2dcdd83257ff72692f5cd4c53a38b58278b95e52e4376ba6430d` | docs(governance): record SHA-256 history migration |

## Translation verification

A disposable SHA-256 repository was created under `/tmp` and populated from all refs using `git fast-export --all --show-original-ids` piped to `git fast-import`.

The independent verification script confirmed:

- All six original SHA-1 commits, including the migration-record documentation commit, have corresponding SHA-256 commits.
- Author and committer identities, timestamps, commit messages, and parent relationships are preserved exactly.
- Every committed tree snapshot has identical paths, file modes, object types, and blob contents.
- Both local refs (`main` and `leap/000-governance-and-baseline`) are present and point to the same translated tip.
- The translated repository passes `git fsck --full`.
- The original SHA-1 repository is preserved clean at `ed4001e465c3cdbdf85be30e97d6dd7f3b08efef`; its working files and original commit objects remain intact.

Commit IDs necessarily change because the Git object hash algorithm is part of each object's identity. This mapping is the authoritative cross-format traceability record. The translated SHA-256 history is the intended canonical history going forward; the original SHA-1 history remains preserved as a recovery/reference copy until cutover is complete.

## Synchronization status

The GitHub remote was verified as reachable and empty before the first push. BCD's Dell execution context successfully authenticated to GitHub over SSH. The final six-commit SHA-256 translation passed structural verification, a clean Release build, and CTest 3/3. Both `main` and `leap/000-governance-and-baseline` were pushed and verified at the same commit. After the closure record was committed and synchronized, the merged Leap branch was deleted locally and remotely. Canonical `main` remains synchronized. The original SHA-1 checkout is preserved separately as `../sovereign-intelligence-sha1-archive-2026-12-25`.
