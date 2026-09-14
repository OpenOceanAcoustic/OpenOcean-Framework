# Framework Python contract SDK

Install this directory with `python -m pip install .`. Python 3.10+ is required.
No Field-Core or marine dependency is imported by this package.

Generate explicitly locked contracts into a build directory:

```sh
python -m openocean_sdk.generate --descriptor base.json --descriptor field.json \
  --output build/generated --python-package my_domain
```

The descriptors are the authority. Generated C++ traits and Python models carry
stable schema ids and versions; native class names are never a wire identity.
Use `Node("model").input(WaterColumn, "environment").output(Result, "result")`
or `Node.from_callable` with explicit annotations. Private parameters use
`parameters(RegisteredOptions)` and do not become data pins.

For function-oriented development, declare contracts in the signature and select
the model-private options type explicitly:

```python
def solve(environment: WaterColumn, *, options: ModelOptions) -> FieldResult:
    ...

interface = Node.from_callable("my.model", solve, parameters=ModelOptions)
```

`ModelOptions` must itself be a registered type. The signature must contain it
exactly once; it generates a parameter schema, never a data input. Other arguments
become named inputs, and the return annotation becomes the `result` output.
Bound methods (`model.solve`) and annotated callable instances (`model`) use the
same binder. No base plugin class or model instantiation by the SDK is required.
Binding only generates interface metadata; it does not execute the callable,
retain its mutable state, serialize the object, or bypass the managed worker.
The worker still owns loading and invoking the implementation.

Keep the node ID and signature argument names stable once published: argument
names are port wire IDs, so renaming them is an explicit interface change.
Use the manual typed builder for explicit semantic roles, multiple output ports,
or compatibility aliases. The SDK does not guess roles from variable names.

Generation rejects missing or undeclared dependencies and digest mismatches.
Descriptors are pinned by SHA256 of exact UTF-8 file bytes. Generation uses only
each package's declared closure: adding an unrelated package does not rewrite an
existing generated type or schema closure. Reference cycles are rejected.

Generated models provide `from_dict`, `from_json`, `validate`, `to_dict`, and
`to_json`. Structural validation is strict; domain validators remain separate
named implementations run in managed worker processes. Serialization does not
perform a numerical solver, infer missing physics, or open untrusted Artifact
URIs. `Artifact.verify_file` accepts only a host-resolved path.

Regression sources under `tests/` are authored but currently **not executed**.
