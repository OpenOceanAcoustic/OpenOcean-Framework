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

    payload = {
        "ok": True,
        "echo": input_payload,
        "env": os.environ.get("OO_MOCK_ENV", "")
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
