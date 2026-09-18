# Process / Python decomposition and static stability audit

Implementation branch: `work/decouple-process`, base `c816af0`.
Commits: `8a57726` (domain extraction), `0262970` (stability corrections and formatting).
Status: Implementing; runtime tests deliberately not executed. This is not Verified or Production Closed.

## Ownership and interfaces

Process pool registry owns buckets, lease counters, shutdown token and policy. WorkerBudget owns permit accounting and fair wait tickets. WorkerLease owns return/reset/health behavior. PersistentProcessWorker owns exactly one worker's protocol, pipe state, pending Artifact requests and platform lifetime behind a private pimpl. Bounded worker I/O owns reader entrypoints and queue enforcement. Policy validation and exact-field ordering are separate from scheduling.

Python declarations, environment/spec resolution, codecs, payload/Artifact conversion and Runtime execution adapter are separate translation units. `python_worker.cpp` is 447 lines; `process_pool.cpp` is 284 lines (baseline 2,140 and 1,695). The 919-line persistent worker implements one protocol session and no pool registry state. No `.cpp` includes or large implementation headers were introduced.

Additive Process API: `OneShotProcessSpec`, `OneShotProcessResult`, `run_one_shot_process` in `openocean/process/one_shot_process.hpp`. It transports bytes and owns the worker permit, child tree, pipes, deadline/cancellation and cleanup. Python supplies resolved interpreter/script/environment and interprets the returned bytes; Python contains no OS launch, handles or process tree code. Existing public Python interfaces and protocol serialization remain compatible. Lower-level launch diagnostics now identify Process as their source.

This remains generic execution infrastructure. No acoustic domain roles, numeric conversions, payload schema IDs, capability declarations, cache fingerprint, or Snapshot provenance semantics were changed.

## Confirmed static findings fixed

| Finding | Severity | Trigger and effect | Correction / source |
|---|---|---|---|
| Pool mutex held across process kill and reader join | High | Lease retirement, expired idle worker, cross-key reclaim, or cancelled launch blocks unrelated stats/admission/shutdown behind OS cleanup | Selection/accounting under registry lock; cleanup outside. `process_pool.cpp`, `worker_lease.cpp` |
| Abandoned launch reservation or budget ticket on exceptions | High | Allocation/startup/reclaimer exception leaves unavailable slots or an orphan fair-queue head | RAII launch reservation and waiter ticket; worker startup exceptions become diagnostics; construct lease identity before accounting. `process_pool.cpp`, `worker_budget.cpp` |
| Allocating argv/env in post-fork child | High | Fork in a multithreaded host may inherit an allocator/libc lock held by a different thread, then deadlock before exec | Prepare argument/environment storage before pipes/fork; child performs only isolation, descriptor operations, chdir and exec. `persistent_worker.cpp`, `one_shot_process.cpp` |
| Partial reader/writer thread startup escapes cleanup | High | Second thread creation failure destroys a joinable thread or leaves an untracked child; persistent alive flag was set too late | Mark process owned before reader startup; catch startup failure, kill/reap tree, close unclaimed pipes, join existing threads and retain failed cleanup permit. Same two files |
| Exceptions escape pipe reader threads | High | Buffer/queue allocation failure calls std::terminate in host | Reader entrypoints report invalid/truncated transport and close/notify, causing request failure instead of host termination. `bounded_worker_io.cpp`, `one_shot_process.cpp` |
| Windows writer join could outlive the execution budget | High | Synchronous WriteFile remains blocked when tree termination fails | CancelSynchronousIo before joining interrupted writers; cleanup failure remains charged. Same process session files |
| Delimiter serialization used as map ordering identity | High | Distinct ProcessPoolKey fields containing `|` compare equivalent and can select the wrong worker bucket | Order the exact field tuple; retain human-readable to_string format. `process_pool_policy.cpp` |
| Windows arguments escaped every backslash | Medium | Persistent workers receive altered paths/arguments | Reuse Microsoft CRT argument escaping in a private Process helper. `windows_arguments.hpp` |
| EOF trailing frame bypasses queue aggregate bounds | Medium | Unterminated final output is appended after the normal queue limit path | Apply the same queue count/byte bounds before EOF enqueue. `bounded_worker_io.cpp` |

## Verification performed

- Configure: isolated `build/decouple`, GCC 15.2 Debug, Werror, existing yaml-cpp prefix.
- `openocean_process_objects` and `openocean_plugin_execution_objects` compiled successfully.
- Existing and added `test_process_pool.cpp` compiled successfully as an object only. Build dependencies also linked Core aggregate and the mock worker; no program or test was executed.
- Module audit: 12 modules; 0 ownership/dependency violations.
- 28 touched C++ files passed clang-format 23.1.1 dry-run/Werror; git diff --check clean.
- Logs: `/tmp/decouple-process-compile-final.log`, `/tmp/decouple-process-compile-last.log`, `/tmp/decouple-process-configure.log`.

Five new regression scenarios (compiled, not run): pre-cancelled/expired one-shot launch takes no slot; abandoned budget waiter permits a following owner; same-pool idle generation reclaim respects global capacity; delimiter-collision keys remain distinct; spaces/quotes/backslashes round-trip through real persistent-worker argv. Mock helper gained argument echo only.

Remaining evidence gaps: all runtime regression execution, Windows compilation/execution, low-memory/thread-exhaustion fault injection, stress/soak and race-sanitizer evidence. These static fixes do not establish process stability under those scenarios. Command still has its existing Process lifecycle integration; it was not rewritten in this work package.
