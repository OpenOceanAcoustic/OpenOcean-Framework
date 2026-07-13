import { GripVertical } from 'lucide-react';
import type { BlueprintNodeTemplate, PluginEntry } from '../../api/client';

export function ScratchNodeLibrary({
  apkgPath,
  sessionId,
  plugins,
  templates,
  selectedPluginKey,
  busy,
  graphEditDisabled,
  onApkgPathChange,
  onSessionIdChange,
  onPluginSelect,
  onUpload,
  onInstall,
  onCreateSession,
  onLoadSample,
  onTemplateAdd,
  onValidate,
  onRunAll,
}: {
  apkgPath: string;
  sessionId: string;
  plugins: PluginEntry[];
  templates: BlueprintNodeTemplate[];
  selectedPluginKey: string;
  busy: boolean;
  graphEditDisabled: boolean;
  onApkgPathChange: (value: string) => void;
  onSessionIdChange: (value: string) => void;
  onPluginSelect: (pluginId: string, pluginVersion: string) => void;
  onUpload: (files: FileList) => void;
  onInstall: () => void;
  onCreateSession: () => void;
  onLoadSample: () => void;
  onTemplateAdd: (templateId: string) => void;
  onValidate: () => void;
  onRunAll: () => void;
}) {
  const selected = plugins.find((plugin) => `${plugin.plugin_id}@${plugin.plugin_version}` === selectedPluginKey);
  return (
    <div className="scratch-node-library">
      <div className="studio-notice compact"><strong>Scratch / OOB</strong><span>Direct local plugin-chain validation.</span></div>
      <div className="form-stack">
        <label><span>.apkg path</span><input value={apkgPath} onChange={(event) => onApkgPathChange(event.target.value)} /></label>
        <label>
          <span>Upload .apkg</span>
          <input type="file" accept=".apkg" onChange={(event) => {
            if (event.currentTarget.files?.length) onUpload(event.currentTarget.files);
          }} />
        </label>
        <label>
          <span>Installed plugin</span>
          <select value={selectedPluginKey} onChange={(event) => {
            const [pluginId, ...versionParts] = event.target.value.split('@');
            onPluginSelect(pluginId, versionParts.join('@'));
          }}>
            {plugins.length === 0 ? <option value={selectedPluginKey}>No installed package</option> : null}
            {plugins.map((plugin) => <option value={`${plugin.plugin_id}@${plugin.plugin_version}`} key={`${plugin.plugin_id}@${plugin.plugin_version}`}>{plugin.plugin_id}@{plugin.plugin_version}</option>)}
          </select>
        </label>
        <label><span>Session</span><input value={sessionId} onChange={(event) => onSessionIdChange(event.target.value)} /></label>
        <div className="scratch-action-grid">
          <button type="button" onClick={onInstall} disabled={busy}>Install</button>
          <button type="button" onClick={onCreateSession} disabled={busy}>Create Session</button>
          <button type="button" onClick={onLoadSample} disabled={busy}>Load Sample</button>
          <button type="button" onClick={onValidate} disabled={busy}>Validate</button>
        </div>
        <button className="primary-wide" type="button" onClick={onRunAll} disabled={busy}>Install + Run Selected</button>
      </div>
      <div className="template-library" aria-label="Installed plugin node library">
        {(['algorithm', 'adapter', 'output'] as const).map((category) => {
          const items = templates.filter((item) => item.category === category);
          if (items.length === 0) return null;
          return <section className="template-group" key={category}>
            <h4>{category === 'algorithm' ? 'Algorithms' : category === 'adapter' ? 'Adapters' : 'Outputs'}</h4>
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
              <span><strong>{item.display_name}</strong><small>{item.plugin_id}@{item.plugin_version}</small></span>
            </button>)}
          </section>;
        })}
      </div>
      <div className="plugin-selection-summary">
        <strong>{selected?.plugin_id ?? 'No plugin selected'}</strong>
        <span>{selected?.plugin_version ?? `${plugins.length} installed package(s)`}</span>
      </div>
    </div>
  );
}
