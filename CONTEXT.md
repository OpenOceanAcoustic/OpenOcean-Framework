# OpenOcean Framework current context

## Product and rules

Generic Blueprint-style simulation framework; underwater acoustics is supplied by
independent plugins. Durable rules: [AGENTS.md](AGENTS.md).
Accepted work: [0.0.2 closure](docs/framework/当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/INFRASTRUCTURE_002.md).
Graph/data, control and plugin call dependencies have separate validation.
Nested composition is allowed; recursion is rejected. Resolve and lock before run.

## Current implementation

Baseline commit: f5709ce526e4bbf60a57e85e5e9551e804e237de.
Target: 0.0.2-alpha.1. Current work: G0 / Implementing.
Baseline Linux: CTest 88/96, Service 39/43, Studio 55/55.
Baseline has one aggregate C++ library. Modular targets are pending.
Worker transport supports ordinary v3 and simulation v4 code paths; product SDK
currently emits v3. This is a capability description, not production certification.
REST/AppHost/Stable ABI current contracts are v1; package spec supports v2.

## Work and evidence

W1-W8: Planned. See the accepted work entry for roles and dependencies.
Known defects: descendant-process cleanup, plan connection schema identity, Linux
shared mappings, run-global quotas, REST execution-kind loss, incomplete module
boundary checking, native/platform failures. Nested language/editor certification
and property/reference gates are not closed.

Build: cmake --preset gcc-debug; cmake --build --preset gcc-debug; ctest --preset
gcc-debug. Install platform yaml-cpp/libarchive explicitly; no implicit downloads.
Service: python -m pytest service/tests. Studio: npm --prefix studio test/build.
Use per-worktree environments and runtime stores.

## Production status

Production Closed: false. Windows/MSVC, sanitizers, coverage, real nested-browser
and external plugin gates, deterministic replay, 1h/8h soak and trace performance
must be recorded on the final candidate. No historical success closes these gates.
