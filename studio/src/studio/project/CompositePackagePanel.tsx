import { useMemo, useState } from 'react';
import { Boxes, GitFork, Hammer, X } from 'lucide-react';

import { pluginKey } from '../../blueprint/schemaInterpreter';
import type { CompositeDependencyGraph, CompositePackageInspection } from '../../api/client';

export interface CompositeBuildDraft {
  pluginId: string;
  pluginVersion: string;
  displayName: string;
  outputPath: string;
  bundleDependencies: boolean;
}

// Legacy dependency graph DTO only. New runtime identities remain component pairs.
export function legacyPackageReference(value: string): { id: string; version: string } | null {
  const at = value.indexOf('@');
  if (at <= 0 || at === value.length - 1 || value.indexOf('@', at + 1) !== -1) return null;
  return { id: value.slice(0, at), version: value.slice(at + 1) };
}
export function CompositePackagePanel({
  inspection,
  dependencyGraph,
  projectAvailable,
  busy,
  onClose,
  onDerive,
  onBuild,
  breadcrumbs,
  selectedAssetId,
  onOpenAsset,
  onOpenDependency,
}: {
  inspection: CompositePackageInspection;
  dependencyGraph: CompositeDependencyGraph;
  projectAvailable: boolean;
  busy: boolean;
  onClose: () => void;
  onDerive: () => void;
  onBuild: (draft: CompositeBuildDraft) => void;
  breadcrumbs?: React.ReactNode;
  selectedAssetId?: string;
  onOpenAsset?: (assetId: string, nodeId?: string) => void;
  onOpenDependency?: (pluginId: string, version: string) => void;
}) {
  const defaultId = `${inspection.plugin_id}.derived`;
  const dependencyRoot = dependencyGraph ? legacyPackageReference(dependencyGraph.root) : null;
  const [pluginId, setPluginId] = useState(defaultId);
  const [pluginVersion, setPluginVersion] = useState('1.1.0');
  const [displayName, setDisplayName] = useState(`${inspection.plugin_id} 工作副本`);
  const [bundleDependencies, setBundleDependencies] = useState(false);
  const outputPath = useMemo(
    () => `composites/${pluginId || 'composite'}-${pluginVersion || 'next'}.apkg`,
    [pluginId, pluginVersion],
  );

  return <aside className="composite-package-panel" aria-label="复合蓝图包">
    <header>
      <div><Boxes size={17} /><strong>复合蓝图</strong></div>
      <button type="button" aria-label="关闭复合蓝图" title="关闭" onClick={onClose}><X size={16} /></button>
    </header>
    {breadcrumbs ?? <nav className="composite-breadcrumb" aria-label="复合蓝图层级">
      <span>已安装包</span><strong>{inspection.plugin_id}@{inspection.plugin_version}</strong>
    </nav>}
    <p className="composite-hint">已安装包只读。派生后编辑项目副本，发布新版本不会自动更新父级引用。</p>
    <dl className="composite-facts">
      <div><dt>根资产</dt><dd>{inspection.root_asset_id}</dd></div>
      <div><dt>包摘要</dt><dd title={inspection.package_digest}>{inspection.package_digest}</dd></div>
      <div><dt>最大调用深度</dt><dd>{inspection.max_call_depth}</dd></div>
    </dl>
    <section>
      <h3>内部资产</h3>
      <ul className="composite-asset-list">{inspection.assets.map((asset) => <li key={asset.asset_id}>
        {onOpenAsset ? <button type="button" disabled={busy}
          aria-current={selectedAssetId === asset.asset_id ? 'page' : undefined}
          onClick={() => onOpenAsset(asset.asset_id)}>{asset.asset_path}</button>
          : <strong>{asset.asset_path}</strong>}<span>{asset.asset_type}</span>
      </li>)}</ul>
    </section>
    <section aria-label="公共接口绑定">
      <h3>公共接口绑定</h3>
      {inspection.public_bindings.length === 0 ? <p className="studio-inline-empty">未声明公共绑定</p> :
        <ul className="composite-asset-list">{inspection.public_bindings.map((binding, index) => <li key={index}>
          <strong>{String(binding.public_pin_id ?? '')} · {String(binding.direction ?? '')} / {String(binding.kind ?? '')}</strong>
          <span>{String(binding.schema_id ?? binding.type_id ?? '')}</span>
          <button type="button" disabled={busy || !onOpenAsset}
            onClick={() => onOpenAsset?.(String(binding.internal_asset_id ?? inspection.root_asset_id),
              String(binding.internal_node_id ?? ''))}>
            {String(binding.internal_node_id ?? '')}.{String(binding.internal_pin_id ?? '')}
          </button>
        </li>)}</ul>}
    </section>
    <section>
      <h3>精确依赖锁</h3>
      {dependencyGraph.nodes.length === 0 ? <p className="studio-inline-empty">无外部依赖</p> : <>
        {!dependencyRoot ? <p role="alert">依赖根身份格式有歧义，无法导航；请更新包目录。</p> : null}
        <ul className="composite-dependency-list">{dependencyGraph.nodes.map((node) => <li key={pluginKey(node.plugin_id, node.plugin_version)}>
          {node.composite && dependencyRoot && (dependencyRoot.id !== node.plugin_id || dependencyRoot.version !== node.plugin_version) && onOpenDependency
            ? <button type="button" disabled={busy}
              onClick={() => onOpenDependency(node.plugin_id, node.plugin_version)}>{node.plugin_id}@{node.plugin_version}</button>
            : <strong>{node.plugin_id}@{node.plugin_version}</strong>}
          {node.dependencies.map((dependency) => <span key={dependency}>{dependency}</span>)}
        </li>)}</ul></>}
    </section>
    <button className="composite-primary-action" type="button" disabled={!projectAvailable || busy} onClick={onDerive}>
      <GitFork size={15} />派生到当前项目
    </button>
    {!projectAvailable ? <p className="composite-hint">请先创建或打开项目，已安装包保持不可变。</p> : null}
    <section className="composite-build-form" aria-label="构建复合插件">
      <h3>构建新版本</h3>
      <label><span>新插件 ID</span><input value={pluginId} onChange={(event) => setPluginId(event.target.value)} /></label>
      <label><span>新插件版本</span><input value={pluginVersion} onChange={(event) => setPluginVersion(event.target.value)} /></label>
      <label><span>显示名称</span><input value={displayName} onChange={(event) => setDisplayName(event.target.value)} /></label>
      <label><span>输出路径</span><input value={outputPath} readOnly /></label>
      <label className="composite-checkbox"><input type="checkbox" aria-label="内嵌精确依赖包"
        checked={bundleDependencies} onChange={(event) => setBundleDependencies(event.target.checked)} />
        <span>内嵌精确依赖包</span></label>
      <button type="button" disabled={!projectAvailable || busy || !pluginId || !pluginVersion || !displayName}
        onClick={() => onBuild({ pluginId, pluginVersion, displayName, outputPath, bundleDependencies })}>
        <Hammer size={15} />构建复合插件
      </button>
    </section>
  </aside>;
}
