# G3 cognitive substrate slice 1 — verification record

- Date: 2026-12-25
- Historical import baseline: `52e9efeb5063db34a37181d4276834d6f53908d1`
- Build identity: CMake Release / Ninja / GCC 16.2.1 / C++23; clean build in `build/`
- Static analysis build: GCC `-fanalyzer` in `/tmp/sovereign-genesis-analyzer/`
- Commit: not created; neither repository-local nor global Git author name/email is configured

## Environment
- Host: Dell5560
- OS: Fedora 45
- Kernel: `7.3.10-300.fc45.x86_64`
- CMake: `4.3.0`
- Ninja: `1.13.2`
- GCC C++: `16.2.1`
- OpenSSL: `4.0.4`
- SQLite: `3.54.1`
- `openssl-devel` and `sqlite-devel`: installed

## Verification results

**PASS** — clean Release configure/build completed with:
```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --clean-first --parallel 10
ctest --test-dir build --output-on-failure --repeat until-fail:20 --parallel 3
```

- CMake configure: PASS.
- Clean C++23 build: PASS; static library and test executable linked.
- CTest: 3/3 test entries passed; all three repeated 20 times with zero failures.
- Unit scenario coverage: stable identity, state revision, invalid JSON, stale revision rejection, event-chain tampering, identity tampering, state tampering, unsupported schema and foreign application-ID rejection, atomic rollback when journal append fails, append-only trigger enforcement, symlink database rejection, bounded event pagination, UTF-8 database path handling, missing append-only guard detection, reserved internal state-event protection, and record-only authorization boundary.
- Separate-process continuity: a writer process created identity/state/history; a distinct reader process reopened the database and verified the same identity, state revision, event history, and integrity.
- GCC static analyzer: PASS; separate Debug build with `-DCMAKE_CXX_FLAGS=-fanalyzer`, followed by 3/3 CTest entries passing.
- Linked runtime dependencies: SQLite, OpenSSL Crypto, and standard C/C++ runtime libraries only. No model, GPU, inference runtime, cloud, or network dependency was linked.
- Historical import: not built or modified; this record qualifies only the new Genesis-native target.

## Exact secondary verification command

```sh
cmake -S . -B /tmp/sovereign-genesis-analyzer -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-fanalyzer
cmake --build /tmp/sovereign-genesis-analyzer --parallel 10
ctest --test-dir /tmp/sovereign-genesis-analyzer --output-on-failure --parallel 3
```

## Known limitations
- Source labels are caller-provided metadata, not authenticated principals.
- Local hash chaining does not prevent a privileged attacker rewriting the entire database.
- Schema version 1 fails closed; automatic migration is not implemented.
- Initial state is versioned JSON, not a typed semantic/episodic memory model.
- No external action execution or capability authorization is implemented.
- No at-rest database encryption or protected external rollback anchor is implemented.
- Cross-platform compilation beyond the Dell Fedora 45 host remains unverified.
