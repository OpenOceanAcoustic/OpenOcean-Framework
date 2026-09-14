"""Typed interface declaration; public identities come from generated traits."""
from __future__ import annotations

import dataclasses
import inspect
from typing import Any, Callable, get_type_hints

from .model import ContractError, ContractModel


@dataclasses.dataclass(frozen=True)
class Port:
    id: str
    model: type[ContractModel]
    role: str = ""

    def descriptor(self) -> dict[str, str]:
        contract = self.model.__contract__
        return {"id": self.id, "schema_id": contract["id"],
                "schema_version": contract["version"], "role": self.role}


class Node:
    def __init__(self, node_id: str, display_name: str | None = None):
        if not node_id:
            raise ContractError("node.id", "node id is required")
        self.id = node_id
        self.display_name = display_name or node_id
        self.inputs: list[Port] = []
        self.outputs: list[Port] = []
        self.parameter_types: list[type[ContractModel]] = []

    @staticmethod
    def _registered(model: type[ContractModel]) -> None:
        if not isinstance(model, type) or not issubclass(model, ContractModel) or "__contract__" not in model.__dict__:
            raise ContractError("node.type", "use a registered contract type; inheritance alone does not register a contract")

    def _port(self, destination: list[Port], model: type[ContractModel], port_id: str, role: str) -> Node:
        self._registered(model)
        if not port_id or any(port.id == port_id for port in destination):
            raise ContractError("node.port", "port id must be nonempty and unique in its direction")
        destination.append(Port(port_id, model, role))
        return self

    def input(self, model: type[ContractModel], port_id: str, role: str = "") -> Node:
        return self._port(self.inputs, model, port_id, role)

    def output(self, model: type[ContractModel], port_id: str, role: str = "") -> Node:
        return self._port(self.outputs, model, port_id, role)

    def parameters(self, model: type[ContractModel]) -> Node:
        self._registered(model)
        if model in self.parameter_types:
            raise ContractError("node.parameters", "duplicate parameter schema")
        self.parameter_types.append(model)
        return self

    @classmethod
    def from_callable(cls, node_id: str, function: Callable[..., ContractModel], *,
                      parameters: type[ContractModel] | None = None) -> Node:
        """Declare an interface from a function, bound method or callable object.

        An explicitly selected options type becomes private parameters. All other
        arguments are contract inputs. This inspects metadata only: it neither
        invokes nor registers an executor for the callable.
        """
        if not callable(function) or inspect.isclass(function):
            raise ContractError("node.callable", "use a function, bound method or callable instance")
        if parameters is not None:
            cls._registered(parameters)
        try:
            signature = inspect.signature(function)
            annotated = (function if inspect.isfunction(function) or inspect.ismethod(function)
                         else function.__call__)
            hints = get_type_hints(annotated)
        except (TypeError, ValueError, NameError) as error:
            raise ContractError("node.signature", "callable needs resolvable public contract annotations") from error
        result = cls(node_id)
        parameter_count = 0
        for name, parameter in signature.parameters.items():
            if parameter.kind in (parameter.VAR_POSITIONAL, parameter.VAR_KEYWORD):
                raise ContractError(name, "variadic inputs have no stable port contract")
            if name not in hints:
                raise ContractError(name, "input type annotation is required")
            if parameters is not None and hints[name] is parameters:
                parameter_count += 1
                if parameter_count > 1:
                    raise ContractError(name, "private options type must occur exactly once")
                result.parameters(parameters)
            else:
                result.input(hints[name], name)
        if parameters is not None and parameter_count != 1:
            raise ContractError("node.parameters", "selected private options type is absent from the signature")
        if "return" not in hints:
            raise ContractError("return", "output type annotation is required")
        return result.output(hints["return"], "result")

    def descriptor(self) -> dict[str, Any]:
        return {"id": self.id, "display_name": self.display_name,
                "input_schema_ids": [port.model.__contract__["id"] for port in self.inputs],
                "output_schema_ids": [port.model.__contract__["id"] for port in self.outputs],
                "parameter_schema_ids": [model.__contract__["id"] for model in self.parameter_types],
                "input_ports": [port.descriptor() for port in self.inputs],
                "output_ports": [port.descriptor() for port in self.outputs]}

    def contracts(self) -> list[dict[str, Any]]:
        result: dict[str, dict[str, Any]] = {}
        visited: set[type[ContractModel]] = set()
        def visit(model: type[ContractModel]) -> None:
            if model in visited:
                return
            visited.add(model)
            contract = model.__contract__
            existing = result.get(contract["id"])
            if existing is not None and existing != contract:
                raise ContractError(contract["id"], "conflicting contract definitions")
            result[contract["id"]] = contract
            for nested in model.__references__.values():
                visit(nested)
        for port in self.inputs + self.outputs:
            visit(port.model)
        for model in self.parameter_types:
            visit(model)
        return [result[key] for key in sorted(result)]

    def dependency_lock(self) -> list[dict[str, str]]:
        result: dict[str, dict[str, str]] = {}
        visited: set[type[ContractModel]] = set()
        def visit(model: type[ContractModel]) -> None:
            if model in visited:
                return
            visited.add(model)
            package = model.__package__
            entry = {"package_id": package["id"], "version": package["version"], "digest": package["digest"]}
            # Declared package dependencies also matter when no field directly
            # references a type from that dependency (for example validators).
            for locked in [entry, *model.__package_closure__]:
                prior = result.get(locked["package_id"])
                if prior is not None and prior != locked:
                    raise ContractError(locked["package_id"], "conflicting package identity")
                result[locked["package_id"]] = dict(locked)
            for nested in model.__references__.values():
                visit(nested)
        for port in self.inputs + self.outputs:
            visit(port.model)
        for model in self.parameter_types:
            visit(model)
        return [result[key] for key in sorted(result)]
