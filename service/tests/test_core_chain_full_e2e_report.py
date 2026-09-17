from __future__ import annotations

import html
import json
import subprocess
from dataclasses import dataclass
from pathlib import Path
from time import sleep, time
from typing import Any

from fastapi.testclient import TestClient


@dataclass
class ModuleCheck:
    module: str
    method: str
    result: str
    correction: str
    passed: bool


class CoreChainReport:
    def __init__(self) -> None:
        self.rows: list[ModuleCheck] = []
        self.prints: list[tuple[str, str]] = []

    def check(self, module: str, method: str, condition: bool, result: str, correction: str) -> None:
        self.rows.append(ModuleCheck(module, method, result, correction, condition))

    def log(self, title: str, payload: Any) -> None:
        if isinstance(payload, str):
            text = payload
        else:
            text = json.dumps(payload, ensure_ascii=False, indent=2, sort_keys=True)
        self.prints.append((title, text[:12000]))

    def write(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        status = "PASS" if all(row.passed for row in self.rows) else "FAIL"
        rows_html = "\n".join(
            "<tr>"
            f"<td>{html.escape(row.module)}</td>"
            f"<td>{html.escape(row.method)}</td>"
            f"<td class='{ 'pass' if row.passed else 'fail' }'>{'PASS' if row.passed else 'FAIL'}</td>"
            f"<td>{html.escape(row.result)}</td>"
            f"<td>{html.escape(row.correction)}</td>"
            "</tr>"
            for row in self.rows
        )
        prints_html = "\n".join(
            f"<section><h2>{html.escape(title)}</h2><pre>{html.escape(text)}</pre></section>"
            for title, text in self.prints
        )
        path.write_text(
            f"""<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8" />
  <title>OpenOcean CoreChain Full E2E Report</title>
  <style>
    body {{ font-family: Segoe UI, Arial, sans-serif; margin: 32px; color: #16202a; }}
    h1 {{ margin-bottom: 4px; }}
    .status {{ font-weight: 700; color: {'#137333' if status == 'PASS' else '#b3261e'}; }}
    table {{ border-collapse: collapse; width: 100%; margin: 20px 0 32px; }}
    th, td {{ border: 1px solid #d4dbe3; padding: 8px 10px; vertical-align: top; }}
    th {{ background: #eef3f8; text-align: left; }}
    .pass {{ color: #137333; font-weight: 700; }}
    .fail {{ color: #b3261e; font-weight: 700; }}
    pre {{ background: #0f1720; color: #dce8f5; padding: 12px; overflow: auto; max-height: 420px; }}
    section {{ margin-bottom: 24px; }}
  </style>
</head>
<body>
  <h1>OpenOcean CoreChain Full E2E Report</h1>
  <p>Status: <span class="status">{status}</span></p>
  <p>Scope: CoreChain .apkg -> installer/plugin store -> backend socket CRUD -> FastAPI context state -> Runner -> process worker -> cache -> RunSnapshot -> HTML report.</p>
  <table>
    <thead><tr><th>模块</th><th>测试方法</th><th>结果</th><th>证据</th><th>改正方案</th></tr></thead>
    <tbody>{rows_html}</tbody>
  </table>
  <h1>运行打印</h1>
  {prints_html}
</body>
</html>
""",
            encoding="utf-8",
        )


def wait_for_run(client: TestClient, run_id: str, timeout: float = 20.0) -> dict[str, Any]:
    deadline = time() + timeout
    latest: dict[str, Any] = {}
    while time() < deadline:
        response = client.get(f"/runs/{run_id}")
        latest = response.json()
        if response.status_code == 200 and latest.get("lifecycle") in {
            "completed",
            "failed",
            "cancelled",
            "paused",
        }:
            return latest
        sleep(0.1)
    raise AssertionError(f"run did not finish: {latest}")


def run_command(args: list[str], cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=60.0)


def json_response(response) -> dict[str, Any]:
    try:
        return response.json()
    except Exception:  # noqa: BLE001 - report test records raw service failures.
        return {"raw": response.text}


def test_core_chain_apkg_full_e2e_report(
    client: TestClient,
    service_config,
    repo_root: Path,
    core_chain_tools: dict[str, Path],
    core_chain_apkg: Path,
) -> None:
    report = CoreChainReport()
    report_path = repo_root / "build" / "test_reports" / "core_chain_full_e2e_report.html"

    builder_inspect = run_command(
        [str(core_chain_tools["builder"]), "inspect", str(core_chain_apkg)],
        repo_root,
    )
    report.log(
        "builder inspect",
        {
            "returncode": builder_inspect.returncode,
            "stdout": builder_inspect.stdout,
            "stderr": builder_inspect.stderr,
        },
    )
    report.check(
        "M00/M02 SDK package status + manifest",
        "Build CoreChain .apkg and inspect package metadata/digest.",
        builder_inspect.returncode == 0 and "openocean.example.core_chain@1.0.0" in builder_inspect.stdout,
        builder_inspect.stdout.strip(),
        "If this fails, fix SDK package generation or PluginManifest validation before testing runtime.",
    )

    install = client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)})
    install_body = json_response(install)
    report.log("POST /plugins/install", install_body)
    report.check(
        "M19 installer + plugin store",
        "Install .apkg through FastAPI/AppHost/OpenOceanEngine, then read registry facts.",
        install.status_code == 200 and install_body.get("plugin_id") == "openocean.example.core_chain",
        f"status={install.status_code}, body={install_body}",
        "If this fails, inspect installer path safety, digest validation, and registry write permissions.",
    )

    templates = client.get("/blueprint/node-templates")
    templates_body = json_response(templates)
    template_sockets = [
        socket
        for template in templates_body.get("templates", [])
        if template.get("plugin_id") == "openocean.example.core_chain"
        for socket in template.get("sockets", [])
    ]
    report.log("GET /blueprint/node-templates", templates_body)
    report.check(
        "PostM20 backend socket catalog",
        "List backend-owned node templates and verify CoreChain input/output field sockets.",
        templates.status_code == 200
        and any(socket.get("pin_id") == "input" and socket.get("field_path") == "lhs"
                for socket in template_sockets)
        and any(socket.get("pin_id") == "input" and socket.get("field_path") == "rhs"
                for socket in template_sockets)
        and any(socket.get("pin_id") == "output" and socket.get("field_path") == "result"
                for socket in template_sockets),
        "found lhs/rhs/result sockets" if templates.status_code == 200 else templates_text,
        "If this fails, repair template export from installed package interface/editor schema.",
    )

    create = client.post("/sessions", json={"session_id": "core.chain.session"})
    load = client.post(
        "/sessions/core.chain.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.example.core_chain", "plugin_version": "1.0.0"},
    )
    graph_after_load = client.get("/sessions/core.chain.session/graph")
    report.log("session create/load/get", {
        "create": json_response(create),
        "load": json_response(load),
        "graph": json_response(graph_after_load),
    })
    report.check(
        "M01 Blueprint Graph + FastAPI session CRUD",
        "Create session, load installed sample graph, and export graph through service state.",
        create.status_code == 200
        and load.status_code == 200
        and graph_after_load.status_code == 200
        and "Example.CoreChain.Sum" in str(json_response(graph_after_load).get("graph_json")),
        f"create={create.status_code}, load={load.status_code}, graph={graph_after_load.status_code}",
        "If this fails, repair FileBackedStateStore session persistence or sample graph loading.",
    )

    control = client.post(
        "/sessions/core.chain.session/graph/socket-control",
        json={
            "target_node_id": "sample_node",
            "target_pin_id": "input",
            "target_field": "lhs",
            "control_kind": "number",
            "value": 5.0,
        },
    )
    sink = client.post(
        "/sessions/core.chain.session/graph/socket-sink",
        json={
            "source_node_id": "sample_node",
            "source_pin_id": "output",
            "source_field": "result",
            "sink_kind": "save_json",
            "path": "core_chain_result.json",
        },
    )
    graph_after_socket = client.get("/sessions/core.chain.session/graph")
    report.log("socket CRUD", {
        "control": json_response(control),
        "sink": json_response(sink),
        "graph": json_response(graph_after_socket),
    })
    graph_socket_text = str(json_response(graph_after_socket).get("graph_json"))
    report.check(
        "M13/M16 payload overlay + field binding CRUD",
        "Create backend-owned value control and sink; verify field_bindings are persisted in graph JSON.",
        control.status_code == 200
        and sink.status_code == 200
        and "Builtin.Value.Number" in graph_socket_text
        and "Builtin.Sink.SaveJson" in graph_socket_text
        and "'target_path': ['lhs']" in graph_socket_text
        and "'target_path': ['value']" in graph_socket_text,
        f"control={control.status_code}, sink={sink.status_code}",
        "If this fails, repair socket-control/socket-sink mutation or Graph::to_json field_bindings.",
    )

    session_record = service_config.sessions_root / "core.chain.session.json"
    session_json = json.loads(session_record.read_text(encoding="utf-8"))
    report.log("file-backed session record", session_json)
    report.check(
        "PostM20 context relationship persistence",
        "Inspect file-backed session after CRUD; sample shortcut must be cleared after graph mutation.",
        session_json.get("graph_revision") == 3
        and session_json.get("sample_plugin_id") == ""
        and session_json.get("sample_node_id") == "",
        f"graph_revision={session_json.get('graph_revision')}, sample_plugin_id={session_json.get('sample_plugin_id')!r}",
        "If this fails, repair EngineService graph mutation state sync so runs use the edited graph.",
    )

    validate = client.post("/sessions/core.chain.session/graph/validate")
    validate_body = json_response(validate)
    report.log("POST /graph/validate", validate_body)
    report.check(
        "M05 GraphCompiler + execution plan validation",
        "Validate edited graph through FastAPI -> AppHost -> OpenOceanEngine -> Runner compile path.",
        validate.status_code == 200 and validate_body.get("ok") is True,
        f"status={validate.status_code}, ok={validate_body.get('ok')}",
        "If this fails, inspect graph edges, socket required fields, and compiler diagnostics.",
    )

    started = client.post(
        "/sessions/core.chain.session/runs",
        json={"run_id": "core-chain-fastapi-run", "workflow_name": "CoreChain FastAPI E2E"},
    )
    run = wait_for_run(client, "core-chain-fastapi-run")
    events = client.get("/runs/core-chain-fastapi-run/events?sequence=0")
    snapshot = client.get("/runs/core-chain-fastapi-run/snapshot")
    run_report = client.get("/runs/core-chain-fastapi-run/report")
    report.log("FastAPI run/status/events/snapshot/report", {
        "started": json_response(started),
        "run": run,
        "events": json_response(events),
        "snapshot_excerpt": json_response(snapshot).get("content", "")[:4000],
        "report_excerpt": json_response(run_report).get("content", "")[:2000],
    })
    report.check(
        "M08/M09 process worker + M17 Runner",
        "Run CoreChain process-worker plugin through FastAPI interactive host and Runner.",
        started.status_code == 200 and run.get("lifecycle") == "completed",
        f"started={started.status_code}, lifecycle={run.get('lifecycle')}",
        "If this fails, inspect ProcessPool worker protocol, runtime resolver, and Runner diagnostics.",
    )

    saved_result = (
        service_config.workspace_root
        / "artifacts"
        / "core-chain-fastapi-run"
        / "core_chain_result.json"
    )
    saved_text = saved_result.read_text(encoding="utf-8") if saved_result.is_file() else ""
    saved_json = json.loads(saved_text) if saved_text else {}
    report.log("saved sink artifact", {"path": str(saved_result), "content": saved_text})
    report.check(
        "PostM20 sink output and context data flow",
        "Verify plugin output field result is materialized into SaveJson sink output.",
        saved_result.is_file() and saved_json.get("value") == 6,
        saved_text,
        "Fixed gate: builtin/command/python executors must prefer materialized target input over raw upstream payload.",
    )

    snapshot_content = json_response(snapshot).get("content", "")
    report.check(
        "M11 RunSnapshot + M19 VersionLock",
        "Read RunSnapshot and verify plugin/version/stable ABI/process worker facts are auditable.",
        snapshot.status_code == 200
        and "openocean.example.core_chain" in snapshot_content
        and "process.worker.protocol" in snapshot_content
        and "stable_abi.interface_hash" in snapshot_content
        and "version_lock.plugin_version" in snapshot_content,
        "snapshot contains core_chain, process.worker, stable_abi, version_lock facts",
        "If this fails, repair runtime resolver snapshot attributes or VersionLock propagation.",
    )
    report.check(
        "M18 HTML report",
        "Fetch HTML report generated from RunSnapshot, not logs.",
        run_report.status_code == 200
        and "OpenOcean RunSnapshot Report" in json_response(run_report).get("content", ""),
        f"report_status={run_report.status_code}",
        "If this fails, inspect report builder and snapshot/report paths.",
    )

    # Verify active context lock with a slow worker payload.
    active_session = client.post("/sessions", json={"session_id": "core.chain.active"})
    active_load = client.post(
        "/sessions/core.chain.active/graph/load-installed-sample",
        json={"plugin_id": "openocean.example.core_chain", "plugin_version": "1.0.0"},
    )
    active_patch = client.patch(
        "/sessions/core.chain.active/graph",
        json={
            "operations": [
                {
                    "kind": "set_node_payload_json",
                    "node_id": "sample_node",
                    "payload_json": {"lhs": 1, "rhs": 1, "mode": "sleep", "ms": 1200},
                }
            ]
        },
    )
    active_start = client.post(
        "/sessions/core.chain.active/runs",
        json={"run_id": "core-chain-active-run", "workflow_name": "CoreChain active context lock"},
    )
    blocked_edit = client.post(
        "/sessions/core.chain.active/graph/socket-control",
        json={
            "target_node_id": "sample_node",
            "target_pin_id": "input",
            "target_field": "rhs",
            "control_kind": "number",
            "value": 9,
        },
    )
    active_run = wait_for_run(client, "core-chain-active-run")
    report.log("active context lock", {
        "session": json_response(active_session),
        "load": json_response(active_load),
        "patch": json_response(active_patch),
        "start": json_response(active_start),
        "blocked_edit": json_response(blocked_edit),
        "run": active_run,
    })
    report.check(
        "PostM20 context active-run edit lock",
        "Start a slow run and verify graph/socket CRUD is rejected while context has active work.",
        active_session.status_code == 200
        and active_load.status_code == 200
        and active_patch.status_code == 200
        and active_start.status_code == 200
        and blocked_edit.status_code == 400
        and "active" in json_response(blocked_edit).get("status", {}).get("message", ""),
        f"blocked_edit={blocked_edit.status_code}",
        "If this fails, repair EngineService._reject_graph_edit_if_active and session lifecycle sync.",
    )

    scenario_path = service_config.workspace_root / "core_chain_cache_scenario.json"
    scenario_result = service_config.workspace_root / "core_chain_cache_result.json"
    scenario = {
        "commands": [
            {"command": "create_session", "session_id": "host.core.chain.cache"},
            {
                "command": "load_installed_sample",
                "session_id": "host.core.chain.cache",
                "plugin_id": "openocean.example.core_chain",
                "plugin_version": "1.0.0",
                "node_id": "sample_node",
            },
            {
                "command": "create_value_control_for_socket",
                "session_id": "host.core.chain.cache",
                "target_node_id": "sample_node",
                "target_pin_id": "input",
                "target_field": "lhs",
                "control_kind": "number",
                "value": 5.0,
            },
            {
                "command": "run_blocking",
                "session_id": "host.core.chain.cache",
                "run_id": "core-chain-cache-1",
                "workflow_name": "CoreChain cache first run",
                "snapshot": "core_chain_cache_1.json",
                "cache_root": "core_chain_shared_cache",
                "write_report": False,
            },
            {
                "command": "run_blocking",
                "session_id": "host.core.chain.cache",
                "run_id": "core-chain-cache-2",
                "workflow_name": "CoreChain cache second run",
                "snapshot": "core_chain_cache_2.json",
                "cache_root": "core_chain_shared_cache",
                "write_report": False,
            },
        ]
    }
    scenario_path.write_text(json.dumps(scenario), encoding="utf-8")
    app_host_run = run_command(
        [
            str(core_chain_tools["app_host"]),
            "scenario",
            str(scenario_path),
            "--workspace",
            str(service_config.workspace_root),
            "--plugin-store",
            str(service_config.plugin_store_root),
            "--out",
            str(scenario_result),
        ],
        repo_root,
    )
    scenario_body = json.loads(scenario_result.read_text(encoding="utf-8")) if scenario_result.is_file() else {}
    cache_snapshot = json.loads((service_config.workspace_root / "core_chain_cache_2.json").read_text(encoding="utf-8"))
    report.log("AppHost cache scenario", {
        "returncode": app_host_run.returncode,
        "stdout": app_host_run.stdout,
        "stderr": app_host_run.stderr,
        "scenario_result": scenario_body,
        "cache_snapshot": cache_snapshot,
    })
    cache_hits = [
        item
        for item in cache_snapshot.get("cache_records", [])
        if item.get("outcome") == "hit"
    ]
    report.check(
        "M10 cache key and cache hit",
        "Run identical CoreChain graph twice through AppHost with the same cache root.",
        app_host_run.returncode == 0 and bool(cache_hits),
        f"cache_hits={len(cache_hits)}, app_host_returncode={app_host_run.returncode}",
        "If this fails, inspect cache key facts: plugin/schema/adapter/mapping/control payload.",
    )

    report.check(
        "M20 full E2E gate",
        "Combine .apkg build/install, FastAPI context CRUD, AppHost cache, Runner, Snapshot, and Report evidence.",
        all(row.passed for row in report.rows),
        "all previous module checks pass",
        "Fix the first failed module row; downstream rows may be secondary failures.",
    )
    report.write(report_path)

    failed = [row for row in report.rows if not row.passed]
    assert not failed, f"CoreChain report failed rows: {[row.module for row in failed]}; report={report_path}"
    assert report_path.is_file()
