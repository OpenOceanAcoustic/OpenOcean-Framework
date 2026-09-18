# Product decomposition and stability audit

Status: Implementing. Runtime tests and E2E intentionally unrun for this change.
This is a generic Framework product change; no sonar physical schema, units,
coordinates, sampling, algorithm capability, cache identity or provenance format changes.

## Ownership

- AppHost main owns startup/exit only. Stateless domain command handlers receive
  Engine, workspace and request; graph/project/run codecs only translate contracts.
  `host_internal.hpp` is tool-private, not installed SDK. Both scenario and
  interactive modes share the dispatcher and Engine execution path.
- EngineService composes Sessions, GraphEditing, HostDocuments, Plugins, Runs and
  Observation. Each receives only required adapters/stores/domain collaborators.
  HostDocuments owns host authoring synchronization; Project remains the C++ fact
  source. SessionTransactions owns locks shared by editing and run coordination.
- InteractiveAppHostAdapter owns one serial request boundary. Each HostChannel
  owns its process generation, byte buffers, response slot, fault notification,
  pipe threads and cleanup. New generations cannot consume retired state.
- Studio graph editing owns the current document, revision and per-session queue;
  plugin library owns installed selection/queries; project workspace owns project
  state/history/transactions; composite packages own inspection, derivation and
  publishing; debugger owns debug session observation and controls; run observation
  owns run-keyed events, results and transport requests. ScratchStudio composes
  these domains, graph loading and run preparation with the existing UI components.
- API client.ts remains a compatibility re-export facade. Domain requests/types
  live in authoring, contract, plugins, projects, runs, debug and observation.

## Static findings and repairs

| ID | Severity | Evidence / trigger | Implementation / pending regression |
| --- | --- | --- | --- |
| P1 | High | Interactive stdout iterated complete lines into an unbounded Queue; no newline or flooding bypassed the intended cap. | HostChannel reads 4 KiB chunks, checks byte capacity before accumulation, permits one expected response, and publishes faults independently of the response slot. Tests: test_host_channel_bounds.py. |
| P2 | High | Old stderr reader updated adapter-wide text after restart; stderr limits counted characters and waited for newline. | Generation-local bounded byte tail and isolated readers. Generation and multibyte regressions added. |
| P3 | High | Pipe write could block before response timeout; EOF did not consistently terminate the host; leader-only kill left inherited pipes open. | Bounded request writer participates in command deadline; one cleanup path terminates Linux process group even after leader exit, joins readers/writer, closes descriptors and reports cleanup failure. Windows uses tree termination plus native plugin Job ownership; platform execution still required. |
| P4 | High | One-shot contract probe/build helper captured all stdout/stderr before slicing. | Capture bounded while reading, overflow terminates the managed process, timeout and inherited-pipe cleanup are shared. One-shot overflow regression added. |
| P5 | High | Native interactive getline allocated an entire request before applying 32 MiB limit. | Read at most the limit, emit ResourceExhausted and close the generation immediately on overflow; do not drain an unbounded unterminated stream. |
| P6 | Medium | Session lock dictionary retained every requested ID, including invalid/deleted sessions. | Refcount callers before waiting; remove entry only after the last owner/waiter exits, including exception and nested lock paths. |
| P7 | High | Missing/failed host run_status was ignored, allowing a lost run to remain running indefinitely. | Lost host/run produces failed status with reconciliation_required, releases the matching session binding, and never replays execution. Regression records only run_status. |
| P8 | High | Old run artifact promises, paused debugger queries and asset navigation could update the newly selected view. | Request generations guard automatic/manual artifacts and navigation; debugger effect cancellation rejects old frames/watch values. Graph setter closures reject retired session responses; queues belong to a session and reject not-yet-started retired edits. Scope, real hook and queue regressions added. |
| P9 | High | Revision-conflict handler automatically resubmitted an old graph patch using the new revision. | Refresh the displayed revision and surface conflict without replay. Hook regression asserts exactly one mutation submission. |

## Verification performed

- All 15 AppHost translation units: GCC `-fsyntax-only`, using the existing Debug
  compile configuration with current worktree public headers: passed.
- Touched C++ formatted using clang-format 23.1.1. No C++ tests executed.
- Studio `tsc --noEmit -p studio/tsconfig.json`, including new test sources: passed.
- Service `python3 -m compileall -q service/openocean_service service/tests`: passed.
- `git diff --check`: passed. Runtime tests, browser E2E, benchmarks and soaks:
  **not executed**, as explicitly requested. These checks are not stability proof.

## Remaining verification and risks

- Windows cleanup after a parent has already exited, Job inheritance and blocked
  pipe shutdown need platform fault tests. Cleanup deadline failures are logged;
  they do not constitute resource-quiescence evidence. This is not an adversarial
  permission sandbox.
- Final linked AppHost build, real Service protocol fidelity and browser scenarios
  must run after integration when the user resumes validation. Existing historical
  suite results cannot certify these refactors.
- Generic input HTTP body caps, result-file memory limits and all domain-level
  concurrent mutation combinations require broader boundary review; this change
  does not claim a universal memory bound for every Service endpoint.
- Persistent Trace performance, full coverage and platform/long-soak gates remain
  unchanged and incomplete. Do not mark Verified or Production Closed.


## Integration follow-up

The final linked Linux AppHost build and Studio tsc/Vite build passed; runtime
protocol and browser tests remain unrun. The integration audit records exact
candidate/command evidence.

- Removed the unused private `_run_background` scenario coordinator; the public
  Service entrypoints share the existing host command/run path.
- Native unknown-run status is InvalidArgument, field_path run_id, and the exact
  `run does not exist: <id>` message. Reconciliation now covers this actual producer
  response as well as FileNotFound and transport faults; parameterized regression
  authored, not executed.
- Pause/cancel query actual host state after request acceptance. Cancellation no
  longer writes a terminal state before backend acknowledgement and resource drain.
- Run control/status synchronization uses the shared session transaction owner and
  reloads previously captured records under that lock. Old paused observations
  cannot steal a newer run's session binding. Regressions authored, not executed.

- All three run submission paths now scope failure publication to setup and host
  acceptance. Setup/transport errors cannot silently leave a running record;
  uncertain external effects retain reconciliation_required. Later observation
  errors do not mark an already accepted backend run failed. Resume checks the
  current session binding before creation. New mocked regressions are unrun.
- State-store write failure can also prevent failure publication; the original
  exception retains the persistence failure note. This is observable failure,
  not a claim of durable recovery from unavailable storage.
