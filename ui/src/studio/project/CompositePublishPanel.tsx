import { useMemo, useState } from 'react';
import { PackagePlus, X } from 'lucide-react';

import type { CompositePublicPortBinding, ProjectAssetEntry } from '../../api/client';

export interface CompositePublicPortCandidate {
  id: string;
  label: string;
  publicPinId: string;
  direction: 'input' | 'output';
  kind: 'data' | 'exec' | 'event';
  schemaId: string;
  typeId: string;
  internalAssetId: string;
  internalNodeId: string;
  internalPinId: string;
  fieldPath: string;
}

export interface CompositePublishDraft {
  pluginId: string;
  pluginVersion: string;
  displayName: string;
  outputPath: string;
  bundleDependencies: boolean;
  publicBindings: CompositePublicPortBinding[];
}

function safeId(value: string) {
  return value.toLowerCase().replace(/[^a-z0-9._-]+/g, '.').replace(/^\.+|\.+$/g, '') || 'workflow';
}

export function CompositePublishPanel({
  asset,
  publicPortCandidates,
  busy,
  onClose,
  onPublish,
}: {
  asset: ProjectAssetEntry;
  publicPortCandidates: CompositePublicPortCandidate[];
  busy: boolean;
  onClose: () => void;
  onPublish: (draft: CompositePublishDraft) => void;
}) {
  const [pluginId, setPluginId] = useState(`openocean.project.${safeId(asset.display_name)}`);
  const [pluginVersion, setPluginVersion] = useState('1.0.0');
  const [displayName, setDisplayName] = useState(asset.display_name);
  const [bundleDependencies, setBundleDependencies] = useState(true);
  const [selectedPublicPorts, setSelectedPublicPorts] = useState<string[]>([]);
  const outputPath = useMemo(
    () => `composites/${pluginId || 'composite'}-${pluginVersion || 'next'}.apkg`,
    [pluginId, pluginVersion],
  );
  const publicBindings = useMemo(() => publicPortCandidates
    .filter((candidate) => selectedPublicPorts.includes(candidate.id))
    .map((candidate) => ({
      public_pin_id: candidate.publicPinId,
      direction: candidate.direction,
      kind: candidate.kind,
      schema_id: candidate.schemaId,
      type_id: candidate.typeId,
      internal_asset_id: candidate.internalAssetId,
      internal_node_id: candidate.internalNodeId,
      internal_pin_id: candidate.internalPinId,
      field_path: candidate.fieldPath,
    } satisfies CompositePublicPortBinding)), [publicPortCandidates, selectedPublicPorts]);

  return <aside className="composite-package-panel" aria-label="发布复合蓝图">
    <header>
      <div><PackagePlus size={17} /><strong>发布复合蓝图</strong></div>
      <button type="button" aria-label="关闭发布面板" title="关闭" onClick={onClose}><X size={16} /></button>
    </header>
    <dl className="composite-facts">
      <div><dt>根资产</dt><dd>{asset.display_name}</dd></div>
      <div><dt>AssetId</dt><dd title={asset.asset_id}>{asset.asset_id}</dd></div>
      <div><dt>资产版本</dt><dd>r{asset.revision}</dd></div>
    </dl>
    <p className="composite-hint">
      Builder 会闭包收集资产引用，并从内部插件节点生成精确依赖锁。已安装依赖可选择递归内嵌。
    </p>
    <section className="composite-public-ports" aria-label="复合插件公共端口">
      <h3>公共输入输出</h3>
      {publicPortCandidates.length === 0
        ? <p className="studio-inline-empty">当前根资产没有可公开的 Entry/Return 数据端口；将发布为无数据端口的动作节点。</p>
        : publicPortCandidates.map((candidate) => <label key={candidate.id}>
          <input
            type="checkbox"
            aria-label={`公开端口 ${candidate.label}`}
            checked={selectedPublicPorts.includes(candidate.id)}
            onChange={(event) => setSelectedPublicPorts((current) => event.target.checked
              ? [...current, candidate.id]
              : current.filter((id) => id !== candidate.id))}
          />
          <span><strong>{candidate.label}</strong><small>{candidate.schemaId} / {candidate.typeId}</small></span>
        </label>)}
    </section>
    <section className="composite-build-form" aria-label="首次发布配置">
      <label><span>插件 ID</span><input aria-label="发布插件 ID" value={pluginId} onChange={(event) => setPluginId(event.target.value)} /></label>
      <label><span>插件版本</span><input aria-label="发布插件版本" value={pluginVersion} onChange={(event) => setPluginVersion(event.target.value)} /></label>
      <label><span>显示名称</span><input aria-label="发布显示名称" value={displayName} onChange={(event) => setDisplayName(event.target.value)} /></label>
      <label><span>输出路径</span><input value={outputPath} readOnly /></label>
      <label className="composite-checkbox"><input type="checkbox" aria-label="发布时内嵌依赖"
        checked={bundleDependencies} onChange={(event) => setBundleDependencies(event.target.checked)} />
        <span>递归内嵌精确依赖</span></label>
      <button type="button" disabled={busy || !pluginId || !pluginVersion || !displayName}
        onClick={() => onPublish({ pluginId, pluginVersion, displayName, outputPath, bundleDependencies, publicBindings })}>
        <PackagePlus size={15} />调用 Official Builder
      </button>
    </section>
  </aside>;
}
