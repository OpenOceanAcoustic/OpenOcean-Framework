# 0.0.2 Infrastructure and nested workflow closure

Status: Implementing. Production Closed: false.

This is the accepted 2026-09-13 work package entry. Preserve the generic Blueprint
framework and independent plugin repositories. Linux and Windows are required.
Target product: 0.0.2-alpha.1; alpha API breaks are allowed and versioned.

Data graph Gd: typed instantaneous dependencies, acyclic except explicit temporal
state. Control graph Gc: typed outcomes, structured bounded loops, definite input
availability, explicit Phi/Sequence/Return. Call graph Gp: a locked dependency DAG;
multiple levels and diamond reuse are legal, recursion is rejected. Compile the
closure before running, retain callable boundaries and explicit frame identity.

Nested editing derives immutable installed packages into revisioned project
assets. Publishing creates a new exact dependency identity; changing a parent is
explicit. Runtime commits child outputs/state only on success; external effects
are not assumed reversible. Diagnostics retain nested source locations.

Engine budgets: four active runs, eight globally owned workers and 512 MiB shared
artifacts, with per-run accounting. Clean-up contains process trees and does not
claim protection against active sandbox escape. Linux shared memory and Windows
Job Objects are required. New fingerprint identities invalidate old checkpoints;
old snapshots remain readable. Authoritative REST models must preserve C++ facts.

## Work packages

| ID | Owner role | Deliverable |
| --- | --- | --- |
| G0 | integration | contracts, ownership, isolated worktrees and status rules |
| W1 | foundation | explicit module targets, identity and SDK exports |
| W2 | process | process tree lifetime and fault cleanup |
| W3 | artifact | portable shared mappings and artifact lifecycle |
| W4 | compiler | typed graph/control/call validation |
| W5 | runtime | frames, resume, global budgets and concurrency |
| W6 | SDK/assets | immutable nested packaging and derived editing |
| W7 | product | REST fidelity, nested editor and diagnostic navigation |
| W8 | verification | property/reference/fault tests, CI and production evidence |

Dependencies are contracts, not sequential phase numbers. Work package evidence
lives in adjacent work-packages/<ID>.md. Only the integrator updates root CONTEXT.

## Mandatory acceptance

Root build/tests and real Service/Studio/SDK consumer gates on Linux and Windows;
Linux ASAN/UBSAN and Windows clang-cl ASAN; Windows MSVC SDK consumption; changed
code lines >=95%, branches >=90%, critical chain lines >=90%; deterministic replay
100 times; trace disabled <=1% and enabled <=5% median overhead; one-hour and
eight-hour soak on both platforms; exact external plugin/release source locks.
Fault, malformed graph, nesting/recursion, stale identity, cross-run isolation and
resource exhaustion tests must be real negative tests. Unsupported must never be
reported as implemented success. Mock gates do not close real-plugin acceptance.
