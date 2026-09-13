# Domain SDK implementation evidence

Status: Implementing. Tests, browser E2E and stress execution are deferred by the
user. Compilation and static inspection do not establish Verified or Production
Closed. No numerical model certification is claimed.

## Implemented boundaries

- Foundation owns exact-byte SHA-256 (`hashing::sha256`), without new dependencies.
- Contracts owns immutable `DomainContractRegistry`, explicit descriptor dependency
  closures, bounded parsing and recursive structural value validation. It has no
  Field-Core, marine, Engine, worker or installation dependency.
- Plugin Package owns descriptor catalog installation/loading. Installation validates
  the complete requested closure before publishing one catalog through the existing
  writer guard and AtomicFileWriter. Package and contract identities are immutable.
- `ContractTraits<T>::schema()` supplies explicit schema metadata and exact descriptor
  bytes. Typed node input/output/parameter declarations register the public schema
  once, preserve per-port identity/role, and support existing nested/optional codecs.
- Schema/manifest/package exports preserve whole-object ports and closure bytes.
  Package-spec v3 declares a mandatory domain capability; unknown capabilities and
  legacy package formats containing new semantics fail explicitly.
- Compiler copies registered schema/closure bytes onto prepared data pins. Plan
  identity and both DAG and Hybrid cache keys include this immutable identity.
- Runtime validates domain inputs before execution, results before success/commit,
  and restored cache values. Failed cache restoration restores the affected node's
  previous data; invalid domain results cannot remain as successful outputs.
- Python package kind is explicit (`python_worker`), with a runtime/*.py entrypoint.
  Builder packages the script and optional exact runtime closure; it does not generate
  a misleading executable command stub or execute a Python script directly. v3
  runtime files accept exact-byte SHA-256 in addition to existing xxh256 identities.
  Actual Python resolution and Engine integration belong to the product work package.

## Limits and deliberate refusals

- Descriptor closure: at most 256 packages, 16 MiB of raw JSON, dependency depth16.
  JSON parsing rejects duplicate members and nesting beyond64; value validation has
  a finite traversal budget. Memoized diamond dependencies retain the full depth
  bound rather than shortening repeated paths.
- Each individual type closure requires unambiguous contract IDs; incompatible
  versions may coexist in the installed catalog but cannot be silently selected
  within one ambiguous closure. Incompatible majors use distinct canonical contract
  IDs and generated namespaces/types; installed package majors can coexist. This
  policy does not imply physical schema subtyping or implicit conversion.
- Public views are explicitly produced additional typed outputs. C++ inheritance
  and structural similarity do not imply data conversion or compatibility.
- Generic validation covers types, required fields, numeric bounds, enums, array
  sizes, references and Artifact identity. Named physical validators remain worker
  responsibilities; no physical or numerical correctness is inferred by the host.
- Catalog publication is its own atomic immutable transaction. A later executable
  plugin installation failure can leave reusable contract descriptors installed;
  it does not roll back that already published catalog. Existing identities remain
  unchanged. This is not a claim of crash-atomic publication across both catalogs.
- No version resolver re-reads mutable authoring data after a plan is prepared.

## Evidence and authored regressions

Root configure with tests disabled, then compile these targets:
`openocean_plugin_package`, `openocean_runtime`, `openocean_compiler`,
`openocean_plugin_builder`. YAML dependency prefix:
`OOA_Framework/.deps/yaml-cpp/root/usr`.
Build directory: `/tmp/oo-marine-sdk-build`; logs:
`/tmp/oo-marine-sdk-{configure,build,modules,test-syntax}.log`.

The module check reports 12 modules and zero ownership/dependency violations.
Changed C++ files use clang-format18.1.8. `test_domain_contract.cpp` is syntax
compiled only. Its regressions cover standard SHA-256 vectors, automatic typed
ports, nested/optional codecs, bounds, undeclared fields, immutable installation,
missing/recursive dependencies, version collisions, unknown capabilities, bounded
parsing, memoized dependency depth, pre-execution rejection and failed output commit.
All regression cases remain **unrun**. Final root integration must compile consumers
again at the combined product commit; these component logs are not production proof.

## Authoring version-range resolution followup

`resolve_contract_packages(store_root, requirements)` accepts
`ContractPackageRequirement { package_id, version_constraint }` and returns
`ResolvedContractPackages { descriptors, lock }`. It reads one open catalog snapshot,
selects the highest matching root version, follows only exact transitive dependency
locks, and validates the returned complete closure. Duplicate requirements for one
package are conjunctive. Conflicting selected roots and exact dependencies fail;
this bounded increment does not silently downgrade or perform SAT/backtracking.

Supported syntax is full SemVer `major.minor.patch` with optional prerelease/build
identifiers, exact or `=`, caret, tilde, and whitespace comparator conjunctions
(`>=1.2.0 <2.0.0`). Partial versions, wildcards, OR and unknown operators fail.
Caret zero-major bounds use the first nonzero component. SemVer prerelease numeric
identifiers compare numerically, not lexically. Prereleases require an explicit
prerelease comparator admitting the same major/minor/patch tuple. Thus `^0.1.0`
does not accidentally select an alpha package; authors must request the alpha
explicitly. Build metadata does not affect precedence; ambiguous equal-precedence
builds require an exact identity. Legacy non-SemVer package identities remain
loadable through the existing exact-lock API, not range selection.

Resolution is an authoring/build/preparation operation. Persist its exact lock and
use `load_contract_packages` thereafter; installing a newer package never changes
an existing lock, prepared plan or checkpoint. Automatic data matching remains
based on exact resolved contract identity, not package-range overlap.

The followup also makes declared defaults consistent with generated C++ and Python:
missing fields with defaults validate the declared default, while explicit null on
a required field fails. Artifact wire identity/version and supported transport names
live in Contracts and are shared with the Storage implementation. Domain validation
checks their shape without filesystem I/O. Added public aggregate members have
explicit default member initializers to preserve old aggregate consumers under
`-Wmissing-field-initializers`.

Range/default/artifact regressions are authored and syntax-compiled only; none were
executed. Cases include semantic ordering, caret/tilde/comparators, prerelease
exclusion/admission, incompatible majors, exact lock persistence, missing matches,
unsupported syntax, build ambiguity, exact transitive dependencies, conflicting
roots, omission versus null, and artifact marker/version/transport refusal.

Followup compilation also checks legacy aggregate initializers for EditorNodeSpec,
NodeManifest, PayloadSchema, EditorPayloadSpec and PlanPinContract with
`-Wall -Wextra -Werror -Wmissing-field-initializers` using a compile-only external
consumer (`/tmp/oo-marine-sdk-legacy-aggregate.cpp`). Its evidence log is
`/tmp/oo-marine-sdk-aggregate-syntax.log`. The 20 current authored regression cases
also syntax-compile under these warning flags; test binaries have not been run.
