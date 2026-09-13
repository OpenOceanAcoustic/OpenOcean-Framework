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
