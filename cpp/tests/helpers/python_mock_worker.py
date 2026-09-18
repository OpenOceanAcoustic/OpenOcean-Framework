#!/usr/bin/env python3
import json
import os
import sys
import time


def main() -> int:
    mode = sys.argv[1] if len(sys.argv) > 1 else "echo"
    if mode == "crash":
        print("mock python worker crashed", file=sys.stderr)
        return 7
    if mode == "sleep":
        millis = int(sys.argv[2]) if len(sys.argv) > 2 else 2000
        time.sleep(millis / 1000.0)
        return 0
    if mode == "malformed":
        sys.stdin.readline()
        print("{not-json", flush=True)
        return 0
    if mode == "oversized":
        sys.stdin.readline()
        print("x" * 4096, flush=True)
        return 0
    if mode == "okfalse":
        raw = sys.stdin.readline()
        request = json.loads(raw) if raw else {}
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": request.get("request_id", ""),
            "ok": False,
            "outputs": {},
            "diagnostics": [
                {
                    "severity": "error",
                    "code": "OO-PYTHON-MOCK-FAIL",
                    "message": "mock worker returned ok=false",
                    "field_path": "response.ok",
                    "suggestion": "Use this mode only for negative tests."
                }
            ]
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0
    if mode == "empty":
        sys.stdin.readline()
        return 0
    if mode == "wrong-request-id":
        sys.stdin.readline()
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": "wrong",
            "ok": True,
            "outputs": {},
            "diagnostics": []
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0
    if mode == "missing-output":
        raw = sys.stdin.readline()
        request = json.loads(raw) if raw else {}
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": request.get("request_id", ""),
            "ok": True,
            "outputs": {},
            "diagnostics": []
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0
    if mode == "contract-mismatch":
        raw = sys.stdin.readline()
        request = json.loads(raw) if raw else {}
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": request.get("request_id", ""),
            "ok": True,
            "outputs": {
                "output": {
                    "schema_id": "OtherSchema",
                    "type_id": "other.type",
                    "contract_version": 2,
                    "encoding": "json",
                    "payload": {"ok": True}
                }
            },
            "diagnostics": []
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0
    if mode == "bad-artifact":
        raw = sys.stdin.readline()
        request = json.loads(raw) if raw else {}
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": request.get("request_id", ""),
            "ok": True,
            "outputs": {
                "output": {
                    "schema_id": "TensorField",
                    "type_id": "example.tensor_field",
                    "contract_version": 1,
                    "encoding": "npy_file",
                    "path": "missing.npy",
                    "dtype": "float64",
                    "shape": [2, 3]
                }
            },
            "diagnostics": []
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0

    raw = sys.stdin.readline()
    if not raw:
        print("missing request", file=sys.stderr)
        return 3
    request = json.loads(raw)
    if mode == "stderr-success":
        print("non fatal python warning", file=sys.stderr)

    input_payload = {}
    inputs = request.get("inputs", {})
    if "input" in inputs:
        input_payload = inputs["input"].get("payload", {})

    if mode in ("multi-contract", "multi-contract-invalid"):
        payload = {"inputs": {key: value["payload"] for key, value in inputs.items()},
                   "parameters": request["parameters"], "resources": request["resources"],
                   "cwd": os.getcwd()}
        outputs = {key: dict(contract, encoding="json", payload=payload)
                   for key, contract in request["output_contracts"].items()}
        if mode == "multi-contract-invalid":
            outputs["second"]["schema_id"] = "wrong.schema"
        print(json.dumps({"protocol": "openocean.python_worker.v1", "kind": "result",
                          "request_id": request["request_id"], "ok": True,
                          "outputs": outputs, "diagnostics": []}), flush=True)
        return 0

    if mode == "artifact":
        artifact_path = "artifact_output.npy"
        with open(artifact_path, "wb") as artifact:
            artifact.write(b"OPENOCEAN-MOCK-NPY")
        response = {
            "protocol": "openocean.python_worker.v1",
            "kind": "result",
            "request_id": request.get("request_id", ""),
            "ok": True,
            "outputs": {
                "output": {
                    "schema_id": "TensorField",
                    "type_id": "example.tensor_field",
                    "contract_version": 1,
                    "encoding": "npy_file",
                    "path": artifact_path,
                    "dtype": "float64",
                    "shape": [2, 3],
                    "sha256": "b" * 64
                }
            },
            "diagnostics": []
        }
        print(json.dumps(response, separators=(",", ":")), flush=True)
        return 0

    payload = {
        "ok": True,
        "echo": input_payload,
        "env": os.environ.get("OO_MOCK_ENV", ""),
        "pythonpath": os.environ.get("PYTHONPATH", "")
    }
    response = {
        "protocol": "openocean.python_worker.v1",
        "kind": "result",
        "request_id": request.get("request_id", ""),
        "ok": True,
        "outputs": {
            "output": {
                "schema_id": "PythonJson",
                "type_id": "python.json",
                "contract_version": 1,
                "encoding": "json",
                "payload": payload
            }
        },
        "diagnostics": []
    }
    print(json.dumps(response, separators=(",", ":")), flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
