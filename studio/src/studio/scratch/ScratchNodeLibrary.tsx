import { pluginKey } from '../../blueprint/schemaInterpreter';
import { GripVertical } from 'lucide-react';
import type { BlueprintNodeTemplate, PluginEntry } from '../../api/client';
import { PluginBuilderPanel } from './PluginBuilderPanel';

export function ScratchNodeLibrary({
  apkgPath,
  sessionId,
  plugins,
  templates,
  selectedPluginKey,
  busy,
  graphEditDisabled,
  executionModel,
  onApkgPathChange,
  onSessionIdChange,
  onPluginSelect,
  onUpload,
  onInstall,
  onCreateSession,
  onLoadSample,
  onReload,
  onTemplateAdd,
  onValidate,
  onRunAll,
  onExecutionModelChange,
}: {
  apkgPath: string;
  sessionId: string;
  plugins: PluginEntry[];
  templates: BlueprintNodeTemplate[];
  selectedPluginKey: string;
  busy: boolean;
  graphEditDisabled: boolean;
  executionModel: 'dataflow' | 'hybrid_token';
  onApkgPathChange: (value: string) => void;
  onSessionIdChange: (value: string) => void;
  onPluginSelect: (pluginId: string, pluginVersion: string) => void;
  onUpload: (files: FileList) => void;
  onInstall: () => void;
  onCreateSession: () => void;
  onLoadSample: () => void;
  onReload: () => void;
  onTemplateAdd: (templateId: string) => void;
  onValidate: () => void;
  onRunAll: () => void;
  onExecutionModelChange: (value: 'dataflow' | 'hybrid_token') => void;
}) {
  const installedPackageKeys = new Set(plugins.map((plugin) =>
    pluginKey(plugin.plugin_id, plugin.plugin_version)));
  const installedTemplates = templates.filter((item) =>
    item.category === 'flow' || installedPackageKeys.has(pluginKey(item.plugin_id, item.plugin_version)));
  const selected = plugins.find((plugin) => pluginKey(plugin.plugin_id, plugin.plugin_version) === selectedPluginKey);
  const packageName = (plugin: PluginEntry) => installedTemplates.find((item) =>
    item.plugin_id === plugin.plugin_id && item.plugin_version === plugin.plugin_version,
  )?.plugin_display_name || plugin.plugin_id;
  const roles = [...new Set(installedTemplates.map((item) => item.node_role || item.category))]
    .sort((left, right) => roleOrder(left) - roleOrder(right) || left.localeCompare(right));
  return (
    <div className="scratch-node-library">
      <div className="studio-notice compact"><strong>插件节点库</strong><span>节点名称、端口与字段均来自已安装 .apkg。</span></div>
      <div className="form-stack">
        <label><span>.apkg 路径</span><input value={apkgPath} onChange={(event) => onApkgPathChange(event.target.value)} /></label>
        <label>
          <span>上传 .apkg</span>
          <input type="file" accept=".apkg" onChange={(event) => {
            if (event.currentTarget.files?.length) onUpload(event.currentTarget.files);
          }} />
        </label>
        <label>
          <span>已安装插件</span>
          <select value={selectedPluginKey} onChange={(event) => {
            const selected = plugins.find(plugin => pluginKey(plugin.plugin_id, plugin.plugin_version) === event.target.value);
            if (selected) onPluginSelect(selected.plugin_id, selected.plugin_version);
          }}>
            {plugins.length === 0 ? <option value={selectedPluginKey}>尚无已安装插件</option> : null}
            {plugins.map((plugin) => <option value={pluginKey(plugin.plugin_id, plugin.plugin_version)} key={pluginKey(plugin.plugin_id, plugin.plugin_version)}>{packageName(plugin)} · {plugin.plugin_version}</option>)}
          </select>
        </label>
        <label><span>会话</span><input value={sessionId} onChange={(event) => onSessionIdChange(event.target.value)} /></label>
        <label><span>执行模式</span><select value={executionModel} disabled={graphEditDisabled}
          onChange={(event) => onExecutionModelChange(event.target.value as 'dataflow' | 'hybrid_token')}>
          <option value="dataflow">数据流 DAG</option>
          <option value="hybrid_token">混合控制流</option>
        </select></label>
        {executionModel === 'hybrid_token' ? (
          <div className="graph-control-policy" role="status">
            未处理失败：终止整图
          </div>
        ) : null}
        <div className="scratch-action-grid">
          <button type="button" onClick={onInstall} disabled={busy}>安装</button>
          <button type="button" onClick={onCreateSession} disabled={busy}>创建会话</button>
          <button type="button" onClick={onLoadSample} disabled={busy}>加载示例</button>
          <button type="button" onClick={onReload} disabled={busy}>刷新蓝图</button>
          <button type="button" onClick={onValidate} disabled={busy}>校验</button>
        </div>
        <button className="primary-wide" type="button" onClick={onRunAll} disabled={busy}>安装并运行选中插件</button>
      </div>
      <PluginBuilderPanel onBuilt={onApkgPathChange} />
      <div className="template-library" aria-label="已安装插件节点库">
        {roles.map((role) => {
          const items = installedTemplates.filter((item) => (item.node_role || item.category) === role);
          if (items.length === 0) return null;
          return <section className="template-group" key={role}>
            <h4>{roleLabel(role)}</h4>
            {items.map((item) => <button
              type="button"
              className="template-item"
              draggable={!graphEditDisabled}
              disabled={graphEditDisabled}
              key={item.node_template_id}
              onDragStart={(event) => {
                event.dataTransfer.setData('application/openocean-node-template', item.node_template_id);
                event.dataTransfer.effectAllowed = 'copy';
              }}
              onDoubleClick={() => onTemplateAdd(item.node_template_id)}
            >
              <GripVertical size={14} aria-hidden="true" />
              <span><strong>{item.display_name}</strong><small>{item.plugin_display_name || item.plugin_id} · {item.plugin_version}</small></span>
            </button>)}
          </section>;
        })}
      </div>
      <div className="plugin-selection-summary">
        <strong>{selected ? packageName(selected) : '尚未选择插件'}</strong>
        <span>{selected?.plugin_version ?? `已安装 ${plugins.length} 个插件包`}</span>
      </div>
    </div>
  );
}

const preferredRoles = ['flow', 'algorithm', 'adapter', 'source', 'sink', 'output', 'visualization', 'language'];

function roleOrder(role: string): number {
  const index = preferredRoles.indexOf(role);
  return index < 0 ? preferredRoles.length : index;
}

function roleLabel(role: string): string {
  return {
    flow: '流程',
    algorithm: '算法',
    adapter: '适配器',
    source: '数据源',
    sink: '输出',
    output: '输出',
    visualization: '可视化',
    language: '蓝图语言',
  }[role] ?? role;
}
