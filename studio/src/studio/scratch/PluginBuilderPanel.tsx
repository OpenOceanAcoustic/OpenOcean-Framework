import { useMemo, useState } from 'react';
import { Hammer } from 'lucide-react';
import { buildPluginPackage } from '../../api/client';

export function PluginBuilderPanel({ onBuilt }: { onBuilt: (path: string) => void }) {
  const [pluginId, setPluginId] = useState('openocean.demo.executable');
  const [version, setVersion] = useState('1.0.0');
  const [nodeId, setNodeId] = useState('Demo.Execute');
  const [role, setRole] = useState('algorithm');
  const [kind, setKind] = useState('native_worker');
  const [executable, setExecutable] = useState('');
  const [adapterSource, setAdapterSource] = useState('');
  const [adapterTarget, setAdapterTarget] = useState('');
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState('');
  const packageName = pluginId.replace(/[^A-Za-z0-9_.-]/g, '_');
  const spec = useMemo(() => ({
    format: 'openocean.plugin_package_spec.v1',
    plugin: {
      plugin_id: pluginId, name: pluginId, version, abi_version: 'openocean.plugin.abi.v1',
      runtime_requirements: [], payloads: [],
      nodes: [{ id: nodeId, display_name: nodeId, domain_role: 'control', parameter_schemas: [], input_schemas: [], output_schemas: [], provided_capabilities: 0, required_capabilities: 0, input_modes: ['memory'], streaming_modes: ['none'] }],
    },
    license: '',
    nodes: [{ node_id: nodeId, role, ...(role === 'adapter' ? { adapter: { source_schema_id: adapterSource, target_schema_id: adapterTarget, lossless: false, deterministic: true, stateful: false, streaming: false } } : {}) }],
    execution: {
      kind, entrypoint: `runtime/${executable.split(/[\\/]/).pop() || 'worker.exe'}`,
      source_executable: executable, timeout_ms: 30000,
      max_stdout_bytes: 1048576, max_stderr_bytes: 262144,
      cli: { argv_template: kind === 'generic_cli' ? ['--input', '{input}', '--output', '{output}'] : [], stdin_json: false, stdout_json: false, input_artifact_field: '', output_file_field: kind === 'generic_cli' ? 'output.json' : '' },
    },
  }), [adapterSource, adapterTarget, executable, kind, nodeId, pluginId, role, version]);

  async function build() {
    setBusy(true); setStatus('');
    try {
      const result = await buildPluginPackage(packageName, spec);
      onBuilt(result.package_path);
      setStatus(`Built ${result.package_path}`);
    } catch (error) {
      setStatus(error instanceof Error ? error.message : String(error));
    } finally { setBusy(false); }
  }

  return <details className="plugin-builder-panel">
    <summary><Hammer size={14} /> Package existing executable</summary>
    <div className="form-stack">
      <label><span>插件 ID</span><input value={pluginId} onChange={(event) => setPluginId(event.target.value)} /></label>
      <label><span>版本</span><input value={version} onChange={(event) => setVersion(event.target.value)} /></label>
      <label><span>节点 ID</span><input value={nodeId} onChange={(event) => setNodeId(event.target.value)} /></label>
      <label><span>角色</span><select value={role} onChange={(event) => setRole(event.target.value)}><option value="algorithm">算法</option><option value="adapter">适配器</option><option value="source">数据源</option><option value="sink">输出</option><option value="visualization">可视化</option></select></label>
      {role === 'adapter' ? <><label><span>源 Schema</span><input value={adapterSource} onChange={(event) => setAdapterSource(event.target.value)} /></label><label><span>目标 Schema</span><input value={adapterTarget} onChange={(event) => setAdapterTarget(event.target.value)} /></label></> : null}
      <label><span>运行方式</span><select value={kind} onChange={(event) => setKind(event.target.value)}><option value="native_worker">原生 Worker</option><option value="generic_cli">通用 CLI/文件 EXE</option></select></label>
      <label><span>可执行文件路径</span><input value={executable} onChange={(event) => setExecutable(event.target.value)} /></label>
      <button type="button" onClick={() => void build()} disabled={busy || !executable}>构建 .apkg</button>
      <details><summary>规范化契约预览</summary><pre>{JSON.stringify(spec, null, 2)}</pre></details>
      {status ? <output>{status}</output> : null}
    </div>
  </details>;
}
