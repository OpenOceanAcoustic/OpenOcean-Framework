import { useState } from 'react';
import type { BlueprintNodeTemplate } from '../../api/client';

export function PluginReferencePanel({ nodeId, pluginId, version, templates, connectionCount, disabled, onUpdate }: {
  nodeId: string; pluginId: string; version: string; templates: BlueprintNodeTemplate[];
  connectionCount: number; disabled: boolean; onUpdate: (templateId: string) => void;
}) {
  const [target, setTarget] = useState('');
  const candidates = templates.filter((item) => item.plugin_id === pluginId && item.plugin_version !== version);
  if (!candidates.length) return null;
  return <section className="plugin-reference-panel" aria-label="更新插件调用引用">
    <h3>插件调用引用</h3>
    <p>{pluginId}@{version}</p>
    <p>更新调用点 {nodeId}，重新校验 {connectionCount} 条连线。其他调用点保留原版本。</p>
    <label>目标版本 <select aria-label="目标插件版本" value={target} disabled={disabled}
      onChange={(event) => setTarget(event.target.value)}>
      <option value="">选择已安装版本</option>
      {candidates.map((item) => <option key={item.node_template_id} value={item.node_template_id}>
        {item.plugin_version} / {item.display_name}
      </option>)}
    </select></label>
    <button type="button" disabled={disabled || !candidates.some((item) => item.node_template_id === target)}
      onClick={() => onUpdate(target)}>更新此调用点</button>
  </section>;
}
