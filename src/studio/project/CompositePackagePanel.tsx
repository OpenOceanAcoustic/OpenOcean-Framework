import { useMemo, useState } from 'react';
import { Boxes, GitFork, Hammer, X } from 'lucide-react';

import type { CompositeDependencyGraph, CompositePackageInspection } from '../../api/client';

export interface CompositeBuildDraft {
  pluginId: string;
  pluginVersion: string;
  displayName: string;
  outputPath: string;
  bundleDependencies: boolean;
}

export function CompositePackagePanel({
  inspection,
  dependencyGraph,
  projectAvailable,
  busy,
  onClose,
  onDerive,
  onBuild,
}: {
  inspection: CompositePackageInspection;
  dependencyGraph: CompositeDependencyGraph;
  projectAvailable: boolean;
  busy: boolean;
  onClose: () => void;
  onDerive: () => void;
  onBuild: (draft: CompositeBuildDraft) => void;
}) {
  const defaultId = `${inspection.plugin_id}.derived`;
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
    <nav className="composite-breadcrumb" aria-label="复合蓝图层级">
      <span>已安装包</span><strong>{inspection.plugin_id}@{inspection.plugin_version}</strong>
    </nav>
    <dl className="composite-facts">
      <div><dt>根资产</dt><dd>{inspection.root_asset_id}</dd></div>
      <div><dt>包摘要</dt><dd title={inspection.package_digest}>{inspection.package_digest}</dd></div>
      <div><dt>最大调用深度</dt><dd>{inspection.max_call_depth}</dd></div>
    </dl>
    <section>
      <h3>内部资产</h3>
      <ul className="composite-asset-list">{inspection.assets.map((asset) => <li key={asset.asset_id}>
        <strong>{asset.asset_path}</strong><span>{asset.asset_type}</span>
      </li>)}</ul>
    </section>
    <section>
      <h3>精确依赖锁</h3>
      {dependencyGraph.nodes.length === 0 ? <p className="studio-inline-empty">无外部依赖</p> :
        <ul className="composite-dependency-list">{dependencyGraph.nodes.map((node) => <li key={`${node.plugin_id}@${node.plugin_version}`}>
          <strong>{node.plugin_id}@{node.plugin_version}</strong>
          {node.dependencies.map((dependency) => <span key={dependency}>{dependency}</span>)}
        </li>)}</ul>}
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
