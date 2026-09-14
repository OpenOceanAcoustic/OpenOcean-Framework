"""Authored regression scenarios. Execution is deferred by user instruction."""
import dataclasses
import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

from openocean_sdk import ContractError, ContractModel, Node
from openocean_sdk.generate import generate


@dataclasses.dataclass(kw_only=True)
class Reading(ContractModel):
    __contract__: ClassVar[dict] = {
        "id": "example.reading", "version": "1.0.0", "name": "Reading",
        "namespace": "example", "fields": [
            {"id": "value", "type": "float64", "min": 0},
            {"id": "label", "type": "string", "required": False},
        ],
    }
    __package__: ClassVar[dict] = {"id": "example", "version": "1.0.0", "digest": "sha256:" + "0" * 64}
    value: float
    label: str | None = None


@dataclasses.dataclass(kw_only=True)
class Options(ContractModel):
    __contract__: ClassVar[dict] = {
        "id": "example.options", "version": "1.0.0", "name": "Options",
        "namespace": "example", "fields": [{"id": "scale", "type": "float64", "default": 1}],
    }
    __package__: ClassVar[dict] = Reading.__package__
    scale: float = 1


class ContractSdkTests(unittest.TestCase):
    def test_function_and_object_interfaces_preserve_options_and_wire_identity(self):
        def solve(source: Reading, *, options: Options) -> Reading:
            raise AssertionError("interface binding must not execute a model")

        class Model:
            def solve(self, source: Reading, *, options: Options) -> Reading:
                raise AssertionError("interface binding must not execute a model")

            def __call__(self, source: Reading, *, options: Options) -> Reading:
                raise AssertionError("interface binding must not execute a model")

        expected = Node("solve").input(Reading, "source").parameters(Options).output(Reading, "result")
        for function in (solve, Model().solve, Model()):
            with self.subTest(function=function):
                interface = Node.from_callable("solve", function, parameters=Options)
                self.assertEqual(interface.descriptor(), expected.descriptor())
                self.assertEqual(interface.dependency_lock(), expected.dependency_lock())
                self.assertEqual(interface.contracts(), expected.contracts())

    def test_private_options_selection_is_exact_and_unambiguous(self):
        def absent(source: Reading) -> Reading:
            return source

        def duplicate(first: Options, second: Options) -> Reading:
            raise AssertionError("must not execute")

        for function in (absent, duplicate):
            with self.subTest(function=function), self.assertRaises(ContractError):
                Node.from_callable("invalid", function, parameters=Options)
        with self.assertRaises(ContractError):
            Node.from_callable("invalid", absent, parameters=str)
        with self.assertRaises(ContractError):
            Node.from_callable("invalid", Reading)

    def test_unresolved_annotation_has_binding_diagnostic(self):
        def unresolved(source: "MissingPublicContract") -> Reading:
            raise AssertionError("must not execute")
        with self.assertRaisesRegex(ContractError, "node.signature"):
            Node.from_callable("invalid", unresolved)

    def test_public_type_automatically_binds_interface(self):
        def transform(source: Reading) -> Reading:
            return source
        spec = Node.from_callable("transform", transform).descriptor()
        self.assertEqual(spec["input_ports"][0]["schema_id"], "example.reading")
        self.assertEqual(spec["output_ports"][0]["schema_version"], "1.0.0")

    def test_inheritance_alone_does_not_grant_identity(self):
        class Unregistered(Reading):
            pass
        with self.assertRaises(ContractError):
            Node("transform").input(Unregistered, "input")

    def test_invalid_wire_does_not_construct_success(self):
        for value in ({"value": True}, {"value": -1}, {"value": float("nan")},
                      {"value": 1, "unknown": 2}, {}):
            with self.subTest(value=value), self.assertRaises(ContractError):
                Reading.from_dict(value)
        with self.assertRaises(ContractError):
            Reading.from_json('{"value":1,"value":2}')

    def test_omitted_optional_roundtrip(self):
        value = Reading.from_dict({"value": 1})
        self.assertEqual(Reading.from_json(value.to_json()), value)

    def test_declared_non_field_dependency_is_locked(self):
        @dataclasses.dataclass(kw_only=True)
        class ValidatedReading(Reading):
            __contract__: ClassVar[dict] = Reading.__contract__
            __package_closure__: ClassVar[list] = [{
                "package_id": "validators", "version": "1.0.0", "digest": "sha256:" + "1" * 64,
            }]
        lock = Node("source").output(ValidatedReading, "value").dependency_lock()
        self.assertEqual([item["package_id"] for item in lock], ["example", "validators"])

    def test_new_package_does_not_change_existing_generated_types(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = root / "base.json"
            base.write_text(json.dumps({"format": "openocean.contract-package.v1",
                                       "package": {"id": "example", "version": "1.0.0"},
                                       "dependencies": [], "contracts": [Reading.__contract__]}))
            extension = root / "signal.json"
            extension.write_text(json.dumps({"format": "openocean.contract-package.v1",
                "package": {"id": "experimental-signal", "version": "1.0.0"},
                "dependencies": [{"package_id": "example", "version": "1.0.0",
                                  "digest": "sha256:" + hashlib.sha256(base.read_bytes()).hexdigest()}],
                "contracts": [{"id": "example.signal", "version": "1.0.0", "name": "Signal",
                               "namespace": "experiment", "fields": [{"id": "reading", "type": "ref", "ref": "example.reading"}]}]}))
            generate([base], root / "before", "sample")
            generate([base, extension], root / "after", "sample")
            for relative in ("include/openocean/domain/example.hpp", "python/sample/example.py"):
                self.assertEqual((root / "before" / relative).read_bytes(), (root / "after" / relative).read_bytes())
            base.write_text(base.read_text() + "\n")
            with self.assertRaises(ContractError):
                generate([base, extension], root / "invalid", "sample")


if __name__ == "__main__":
    unittest.main()
