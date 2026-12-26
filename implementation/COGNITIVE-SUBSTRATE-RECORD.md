# Cognitive substrate implementation record — slice 1

## Implemented surface
The native implementation is under `core/cognitive_substrate/`, separate from the preserved historical tree `implementation/upstream/`.

- `SystemIdentity`: stable UUID generated once and stored independently of models and host identity.
- `CognitiveState`: schema version, monotonically increasing revision, JSON document, and update timestamp.
- `EventRecord`: event class, event ID, source, trust label, provenance JSON, payload JSON, timestamp, predecessor hash, and event hash.
- `CognitiveStore`: SQLite persistence API with atomic state-plus-event updates, bounded event-page reads, and startup integrity validation.
- Identity and current-state records carry independent integrity digests; the current state must agree with its latest state-transition event and revision count.

## Trust and authority boundary
Event classes distinguish Thought, Proposal, AuthorizationRecord, ActionOutcome, and StateTransition. These are journal classifications only. An AuthorizationRecord is not an authorization receipt, does not grant a capability, and cannot cause execution. The internal `cognitive.state.updated` event type is reserved so callers cannot forge state-revision history. This library has no executor, permission mutator, governance-policy mutator, or action API.

Event source and trust labels are caller-provided metadata, not authenticated principals. Later identity/governance work must establish authenticated provenance and unforgeable authority contexts before consequential operations exist.

## Durability and integrity
- SQLite writes use `BEGIN IMMEDIATE`; integrity verification uses a consistent read snapshot.
- SQLite uses WAL and `synchronous=FULL`.
- State revision and its journal event commit in one transaction.
- SHA-256 uses length-prefixed event fields to avoid ambiguous concatenation.
- A journal-head record detects truncation and inconsistent tail state.
- Append-only SQL triggers reject ordinary UPDATE/DELETE; startup also fails closed if either required guard is missing.
- Startup runs SQLite `quick_check`, validates identity/state digests and state/history consistency, checks JSON, and recomputes the event chain in a bounded-memory streaming pass under a consistent SQLite read snapshot.
- Unsupported schema versions, incomplete unversioned databases, and detected corruption fail closed; no automatic repair/reset.

The local chain is tamper-evident against accidental or partial modification, not tamper-proof against a privileged attacker able to rewrite the entire database, triggers, journal head, and hashes. External rollback anchoring and key separation remain future work. This slice does not encrypt the database at rest; owner-only file permissions reduce exposure but are not a substitute for storage encryption.

## Portability
The public API uses standard C++ and SQLite 3.37 or newer (STRICT tables and JSON validation). OpenSSL 3.0 or newer provides UUID entropy and SHA-256. SQLite is required to provide WAL mode and FULL synchronous durability; startup refuses a weaker journal mode. The database file is restricted to owner read/write on POSIX, and SQLite's no-follow open flag rejects a symlink database target. A narrowly guarded POSIX permission-hardening call is present; cognitive contracts do not depend on Fedora, systemd, or a particular Linux distribution. Windows compilation remains unverified.

## Historical source disposition
No file under `implementation/upstream/` was modified or promoted. Historical identity, memory, audit, and governance components remain quarantined pending requirements mapping, dependency review, and independent boundary verification.
