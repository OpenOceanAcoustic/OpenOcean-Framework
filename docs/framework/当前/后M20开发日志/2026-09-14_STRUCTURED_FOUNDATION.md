# Foundation structured codecs and parameter trees

Status: Implementing. Implementation commit `8cbad96`, based on G0 `eefbfae` and product baseline `9ee152c`. No execution tests, E2E, numerical tests or stress tests were run. Verified: false; Production Closed: false.

## Implemented ownership and behavior

- Foundation `io/json.hpp` owns `parse_json` / `parse_json_or_throw` and materialized-object `validate_json`. Defaults are 16 MiB input, 64 container levels and 1,048,576 nodes (object keys count). `JsonNumericPolicy` distinguishes signed-only from signed/unsigned integers. nlohmann SAX builds the semantic object while rejecting duplicate decoded keys, trailing input, integer overflow, float overflow/underflow and nonfinite values. Numeric checking consumes the library-provided float lexeme; the previous secondary handwritten Value token scanner is removed. Value uses signed-only semantics; Contracts delegates to Foundation.
- YAML conversion consumes yaml-cpp parser events directly. It retains quoted/explicit-string values, validates supported explicit core tags, rejects duplicate object keys, multiple documents, unresolved/cyclic aliases and nonfinite numeric values. Both retained anchors and expanded values consume finite budgets before copies enter the output. JSON-to-YAML quotes strings and uses maximum double round-trip precision. Unknown tags and unsupported explicit numeric syntax are errors; there is no custom-tag constructor execution. Numeric authoring supports decimal integers/finite floats, not all YAML-specific integer syntaxes.
- `Value`, `BasicQuantity`, `Unit`, `Coordinate` and `GeoPoint` expose object codecs. Result-returning parsers reject malformed values; legacy text wrappers throw instead of returning manufactured defaults. Unit codecs preserve custom exponents/scale/semantic tag; recognized unit names remain strings, custom units use a structured object. Unknown unit text cannot silently become dimensionless. Coordinates preserve actual UTM zone/hemisphere and escaped Cartesian names. Exact legacy coordinate labels have a dedicated compatibility branch. Custom `CoordinateBase` implementations without a registered built-in codec fail explicitly.
- `TensorDescriptor` is metadata only: shape, dtype, unit, coordinate frame and element count. It validates shape/product/byte overflow and unknown dtype without allocating tensor data. Legacy `Tensor::from_json` is an explicitly documented metadata importer: it allocates **zero-initialized** storage, capped at 16 MiB. It never restores sample values, and no inline tensor-data wire format was introduced. Larger allocation remains an explicit constructor/resource-owner responsibility.
- `ParameterSet` owns value leaves and nested ParameterSet values. Child insertion makes a detached copy; lookup never uses `thread_local` or reparses JSON-looking strings. Dotted string lookup is an explicit `FieldPath::parse_legacy_dot` adapter; structured FieldPath supports literal dotted keys and array indices. `read` returns a JSON value, `get_value` a typed leaf and `assign` validates a detached result before committing. Read/assign currently materialize the tree into semantic JSON objects; there is no text encode/decode hop, but these APIs are not zero-copy.
- Plain JSON strings remain strings. Only `parse_legacy_nested_json` opts into bounded old JSON-string nesting conversion. Nested pointer results belong to the owning tree and remain valid until that entry is erased/replaced. Unsupported Value leaf arrays remain errors; ParameterSet did not become an untyped arbitrary JSON bag.

The sonar-equation roles are unchanged: these generic codecs can support all domain roles without defining SL/TL/environment/receiver physics. No Framework dependency on a model or domain package was added. Existing exact domain descriptor bytes and package digests were not modified by this slice. Identity, checkpoint and typed product API migration belong to the other work packages.

## Static audit fixes and regression coverage

| Finding | Code change | Authored regression; execution deferred |
| --- | --- | --- |
| Duplicate JSON members and oversized integer fallback can alter semantic input | SAX key uniqueness and numeric policies, raw-float-lexeme representability checks | Escaped duplicate keys; uint64/int64 extrema; integer/float overflow, underflow; trailing input; byte/depth/node limits |
| YAML quoted scalars lost their type; aliases/cycles and duplicate members were unrestricted | Library event conversion; explicit tags; expansion/retention budgets | Quoted boolean/number, string/float tags, unsupported tags, cycle and repeated alias, multi-document refusal, uint64 emit/parse |
| Quantity/spatial substring parsers returned defaults or lost metadata | Object codecs; required fields; strict Unit and coordinate handling | Escaped Unicode frame name, nondefault UTM zone/hemisphere, exact precision and custom Unit round trips, malformed/unknown fields |
| Tensor metadata implied data restoration and allocated uninitialized memory | Separate metadata descriptor; zeroed bounded compatibility allocation | Zero dimensions, inconsistent sizes, negative/overflow shape, unknown dtype, allocation budget |
| Nested parameter lookup reparsed strings into shared thread-local scratch state | Owned nested tree; structured path transactions; explicit old-format importer | Literal JSON string, retained pointer across another lookup, detached child/copy, dotted key + array index, rollback and legacy import |

Changed existing ParameterSet regressions now require explicit errors for invalid insertion, accept real nested objects and preserve malformed-looking literal strings. These assertions were updated to the approved semantics, not weakened to conceal failed execution.

## Verification performed

Worktree: `/mnt/repo/ly/OOA_Framework/.worktrees/structured-foundation`; branch `feat/structured-foundation`.

- Configure `/tmp/oo-structured-foundation-build` with tests and SDK bundle disabled, Debug GCC 15.2, and the workspace yaml-cpp package. Configure log is the tool output; build command below is independently reproducible.
- `cmake --build /tmp/oo-structured-foundation-build --target openocean_foundation openocean_contracts --parallel 3` passed. Log: `/tmp/oo-structured-foundation-compile.log`.
- `g++ -std=c++20 -Wall -Wextra -Werror -Wmissing-field-initializers -fsyntax-only` compiled `test_structured_json.cpp`, `test_structured_core.cpp` and the updated `test_parameter_set_defensive.cpp`, with repository/Catch2 include roots. Log: `/tmp/oo-structured-foundation-tests-compile.log`. This compilation includes Quantity template instantiation; **test binaries were not run**.
- `python3 scripts/quality_gates/check_modules.py`: 12 modules, zero ownership/dependency violations. New public header/source/tests are in Foundation inventory; Contracts retains its existing Foundation dependency.
- Changed C++ formatted using clang-format 18.1.8; `git diff --check` passed.

Five new regression cases group the behaviors above; no runtime pass count is claimed. Root integration must rebuild other consumers and compile the repository-wide tests/SDK consumers as appropriate, then await the user's authorization to resume execution tests. Windows behavior, dynamic exception paths, memory pressure and performance remain unverified. Temporary `/tmp` build logs are local compilation evidence and are not a production certification archive.
