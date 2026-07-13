import type { PluginEntry } from '../../api/client';

export function ScratchNodeLibrary({
  apkgPath,
  sessionId,
  plugins,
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
  onAddPluginNode,
  onValidate,
  onRunAll,
}: {
  apkgPath: string;
  sessionId: string;
  plugins: PluginEntry[];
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
  onAddPluginNode: () => void;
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
          <span>Upload .apkg directory</span>
          <input type="file" multiple {...{ webkitdirectory: '' }} onChange={(event) => {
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
          <button type="button" onClick={onAddPluginNode} disabled={busy || graphEditDisabled}>Add Plugin</button>
          <button type="button" onClick={onValidate} disabled={busy}>Validate</button>
        </div>
        <button className="primary-wide" type="button" onClick={onRunAll} disabled={busy}>Install + Run Selected</button>
      </div>
      <div className="plugin-selection-summary">
        <strong>{selected?.plugin_id ?? 'No plugin selected'}</strong>
        <span>{selected?.plugin_version ?? `${plugins.length} installed package(s)`}</span>
      </div>
    </div>
  );
}
