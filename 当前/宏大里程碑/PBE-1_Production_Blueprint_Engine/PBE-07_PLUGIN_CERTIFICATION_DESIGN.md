# PBE-07 Plugin Certification Gate Design

Date: 2026-07-13
Status: Implementing

## Purpose

PBE-07 turns `.apkg` validation from a package-shape check into a production
certification gate. It closes the gap between "the package can be inspected"
and "the package can be installed, resolved, started, exercised, failed, and
cleaned without contaminating the engine or the formal plugin store".

PBE-07 owns production closure for M02, M08, M09, M13, and M19. It does not
define domain payload semantics, operate a plugin marketplace, unload DLLs, or
claim protection from a deliberately malicious native program.

## Canonical Certification Path

```text
.apkg candidate
  -> static package and digest inspection
  -> isolated temporary plugin store installation
  -> installed runtime resolution
  -> worker protocol health
  -> Runner-owned sample smoke
  -> fault and resource profiles
  -> quiescence and cleanup proof
  -> versioned ApkgValidationReport
  -> explicit admission decision
```

The validator must never install a candidate into the configured production
plugin store. Every dynamic profile receives a unique temporary root containing
its store, process root, cache, shared artifacts, snapshots, and reports.

## Public Contracts

The reusable library API is owned by `openocean::plugin`:

- `ApkgValidationProfile`: `static`, `install`, `health`, `smoke`, `fault`,
  `resource`, or `full`.
- `ApkgValidationOptions`: candidate path, profile, isolated root, timeouts,
  output limits, shared-artifact budget, and cleanup policy.
- `ApkgValidationCheck`: stable check id, phase, pass/fail, duration, status,
  and bounded evidence.
- `ApkgValidationReport`: report format/version, package and environment facts,
  ordered checks, resource summary, cleanup summary, and final decision.
- `ApkgValidator`: executes the selected profile without depending on CLI
  parsing or output formatting.

Profiles are cumulative:

| Profile | Mandatory work |
| --- | --- |
| `static` | inspect package, verify digests, paths, manifest, schema, interface hash, ABI, samples, stubs, and runtime presence |
| `install` | static plus installation into a new isolated store and registry readback |
| `health` | install plus runtime resolution and protocol health handshake |
| `smoke` | health plus sample graph/input execution through `Runner` and snapshot verification |
| `fault` | health plus crash, timeout, malformed protocol, request-id, output-limit, and artifact-integrity cases where supported by the certification fixture |
| `resource` | dynamic run plus peak-budget and final-quiescence assertions |
| `full` | all supported profiles; unsupported mandatory checks fail rather than silently skip |

## Static Gate

Static certification is strict and side-effect free. It must reject:

- missing or malformed `package.json`, manifest, digest inventory, schema,
  interface, editor metadata, sample graph/input, or runtime stub;
- package digest or individual file digest mismatch;
- absolute paths, traversal, NUL, symlink escape, duplicate normalized paths,
  and case-folding collisions on Windows;
- unsupported Stable ABI, payload encoding, worker protocol, ABI version,
  schema version, or interface hash;
- a process-worker package without a packaged runtime binary;
- inconsistent plugin/node/schema/version facts across package files.

Static checks produce stable ordered identifiers so CI can compare reports
without parsing human prose.

## Dynamic Isolation Gate

Dynamic certification uses the same installer, runtime resolver, process pool,
Stable ABI, SharedArtifactStore, Runner, RunSnapshot, and resource ledger as the
product path. A validator-specific execution path is forbidden.

The isolated root is canonicalized before use. It must not equal or contain the
production plugin store. Cleanup is idempotent and runs after success, failure,
timeout, or exception. Cleanup failure changes the final decision to failure.

Health verifies executable presence, digest, protocol negotiation, request-id
matching, bounded stdout/stderr, timeout handling, and worker disposal. Smoke
loads packaged samples, patches runtime facts through the resolver, compiles and
runs through `Runner`, then checks Snapshot/plugin/version/ABI/interface facts.

## Fault And Resource Gate

PBE-02 infrastructure supplies authoritative resource observation and fault
fixtures. PBE-07 aggregates those facts; it does not become another resource
owner.

Mandatory failures include worker crash, hang, malformed JSON, request-id
mismatch, output overflow, health/reset failure, artifact digest/size mismatch,
allocation-budget exhaustion, and incomplete artifact commit. Each case must
prove structured failure, no worker reuse after corruption, final resource
quiescence, and a succeeding healthy run.

The report records worker/lease/shared-byte/temp-file peaks and final values.
Certification fails if active runs, leases, shared allocations, or managed work
directories remain after the configured drain deadline.

## Report Contract

`ApkgValidationReport` is versioned JSON and contains:

- validator build/version and selected profile;
- candidate canonical path and package digest;
- plugin, ABI, schema, interface, worker protocol, and executable digest facts;
- ordered checks with bounded diagnostics and elapsed time;
- isolated-root identity without leaking payload contents;
- peak and final resource facts;
- cleanup result and final admission decision.

The report is certification evidence, not a package signature. Package signing
and malicious-plugin sandboxing remain a separate security milestone.

## Acceptance

- The CLI is a thin wrapper over `ApkgValidator`.
- Static, install, health, smoke, fault, resource, and full profiles have
  deterministic report semantics.
- Dynamic profiles never modify the formal plugin store.
- Corrupt, incompatible, timed-out, over-budget, and non-quiescent packages are
  rejected with structured diagnostics.
- A failed candidate cannot contaminate the next healthy certification run.
- All certification reports are generated from library facts, Runner snapshots,
  and PBE-02 resource facts, never from temporary logs.
- New PBE-07 code must ultimately reach 95% line and 90% branch coverage and
  pass the PBE-09 sanitizer lanes before status becomes `Verified`.

## Delivery Slices

1. reusable contracts and static profile;
2. isolated installation profile;
3. runtime health and Runner smoke profiles;
4. fault/resource profiles and quiescence;
5. CLI migration, full regression, coverage, and documentation closure.

