# Build, Verification & Release Standard

## 1. Quality principle
Compilation is necessary but insufficient. A capability is complete only when behavior, security boundaries, integration, and failure modes have been verified against explicit acceptance criteria.

## 2. Controlled implementation lifecycle
1. Confirm clean source baseline and exact commit.
2. Confirm phase charter and requirement IDs.
3. Pin toolchain and dependencies.
4. Implement one bounded slice.
5. Run formatting, static analysis, and targeted unit tests.
6. Run relevant integration and architecture-conformance tests.
7. Run security, privacy, and negative authorization tests.
8. Run regression tests for affected capabilities.
9. Perform and record a project self-review of code, test evidence, security boundaries, and known limitations.
10. Update documentation, manifests, SBOM, and traceability.
11. Build reproducible artifacts and record hashes/provenance.
12. Commit only the verified slice; preserve logs and test results.
13. Advance only after exit conditions are met.

## 3. Build integrity
- Pin dependencies and record versions.
- Avoid floating production dependencies.
- Record compiler, build system, flags, environment, source commit, and artifact hashes.
- Generate and review a software bill of materials.
- Scan dependencies and build inputs.
- Separate trusted release artifacts from experimental outputs.
- Where practical, perform independent clean rebuilds and compare outputs.
- Never report a skipped test as passed.
- Preserve failure logs and explain environmental exclusions.

## 4. Test layers
Unit and property tests; contract and architecture tests; integration and end-to-end tests; security and adversarial tests; permission-denial and fail-closed tests; resilience, recovery, and upgrade/downgrade tests; performance, resource fairness, and endurance tests; cross-substrate adapter tests; boot and hardware qualification tests.

## 5. Self-improvement safety
Self-generated code or configuration changes must be staged in isolated workspaces with restricted data and network access. Promotion requires review, tests, provenance, rollback, and applicable owner approval. No self-modifying path may edit protected governance or constitutional artifacts in place.

## 6. Release qualification
A release record includes source commit, phase and requirement IDs, build identity, toolchain, SBOM, artifact hashes, test results, self-review notes, unresolved defects, known limitations, rollback plan, and explicit qualification scope. Independent review is not required.

## 7. Honest status vocabulary
Designed: specification exists. Implemented: code exists. Compiled: build completed. Tested: named tests executed. Verified: acceptance evidence reviewed. Qualified: release gate passed for stated environment and scope. Deployed: installed in target environment. Operational: observed functioning under defined real-world conditions.

These terms are not interchangeable.
