import { loadGraphPluginMetadata } from '../../blueprint/loadPluginMetadata';
import { useEffect, useMemo, useRef, useState } from 'react';
import type { NodeTypes } from '@xyflow/react';

import {
  getCompositeDependencyGraph, inspectCompositePackage,
  type BlueprintNodeTemplate, type CompositeDependencyGraph, type CompositePackageInspection,
  type PluginInspectResponse,
} from '../../api/client';
import { graphToReactFlow } from '../../blueprint/toReactFlow';
import { BlueprintCanvas } from '../blueprint/BlueprintCanvas';
import { enrichNodeData, handlesFromEdges } from '../scratch/scratchModel';
import { CompositePackagePanel, type CompositeBuildDraft } from './CompositePackagePanel';

export interface CompositeView {
  inspection: CompositePackageInspection;
  dependencyGraph: CompositeDependencyGraph;
}
export interface CompositeLocation { assetId: string; nodeId?: string; callSite?: string }
interface Frame extends CompositeView { assetId: string; callSite?: string }

export function CompositeExplorer({ initial, nodeTypes, nodeTemplates, pluginMetadata,
  projectAvailable, busy, location, onClose, onDerive, onBuild }: {
  initial: CompositeView;
  nodeTypes: NodeTypes;
  nodeTemplates: BlueprintNodeTemplate[];
  pluginMetadata: Record<string, PluginInspectResponse>;
  projectAvailable: boolean;
  busy: boolean;
  location?: CompositeLocation;
  onClose: () => void;
  onDerive: (inspection: CompositePackageInspection) => void;
  onBuild: (inspection: CompositePackageInspection, draft: CompositeBuildDraft) => void;
}) {
  const [frames, setFrames] = useState<Frame[]>([{ ...initial, assetId: initial.inspection.root_asset_id }]);
  const [selected, setSelected] = useState('');
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');
  const pending = useRef<AbortController | null>(null);
  useEffect(() => () => pending.current?.abort(), []);
  const current = frames[frames.length - 1];
  const asset = current.inspection.asset_documents?.[current.assetId];
  const document = asset?.document;
  const [internalMetadata, setInternalMetadata] = useState(pluginMetadata);
  useEffect(() => {
    if (!document) return;
    const controller = new AbortController();
    void loadGraphPluginMetadata(document.graph, { ...pluginMetadata, ...internalMetadata }, controller.signal)
      .then((metadata) => { if (!controller.signal.aborted) setInternalMetadata(metadata); })
      .catch((failure: unknown) => {
        if (!controller.signal.aborted) setError(failure instanceof Error ? failure.message : String(failure));
      });
    return () => controller.abort();
  }, [document, pluginMetadata]);
  const converted = useMemo(() => document ? graphToReactFlow(document.graph, {
    nodeTemplates, pluginMetadata: { ...pluginMetadata, ...internalMetadata }, payloadDrafts: document.node_payloads as Record<string, Record<string, unknown>>,
  }) : { nodes: [], edges: [] }, [document, nodeTemplates, pluginMetadata, internalMetadata]);
  const handles = handlesFromEdges(converted.edges);
  const nodes = converted.nodes.map((node) => ({
    ...enrichNodeData(node, document?.node_payloads[node.id] as Record<string, unknown> ?? {},
      handles.get(node.id) ?? new Set(), true, {}, () => {}, () => {}, (id) => void openNode(id)),
    selected: node.id === selected,
  }));

  function cancelPending() { pending.current?.abort(); pending.current = null; setLoading(false); }
  function visitAsset(assetId: string, nodeId = '', callSite?: string) {
    cancelPending();
    if (!current.inspection.assets.some((item) => item.asset_id === assetId)) {
      setError(`当前包未声明资产 ${assetId}，无法定位。`); return;
    }
    setError('');
    setSelected(nodeId);
    if (assetId === current.assetId) return;
    if (frames.length >= 64) { setError('已达到 64 层浏览上限。'); return; }
    setFrames([...frames, { ...current, assetId, callSite }]);
  }

  useEffect(() => {
    if (!location) return;
    const index = frames.reduce((found, frame, index) => frame.inspection.assets.some((entry) => entry.asset_id === location.assetId) ? index : found, -1);
    if (index < 0) { setError(`当前调用路径中没有资产 ${location.assetId}，请从对应复合节点打开。`); return; }
    cancelPending();
    setFrames([...frames.slice(0, index), { ...frames[index], assetId: location.assetId, callSite: location.callSite }]);
    setSelected(location.nodeId ?? '');
    setError('');
  }, [location]); // Navigation is requested explicitly; changing frames must not repeat it.

  async function openPackage(pluginId: string, version: string, callSite?: string) {
    cancelPending();
    const locked = current.dependencyGraph.nodes.find((entry) => entry.plugin_id === pluginId && entry.plugin_version === version);
    if (!locked?.composite) { setError('此依赖没有可展开的复合蓝图。'); return; }
    if (frames.length >= 64) { setError('已达到 64 层浏览上限。'); return; }
    if (frames.some((frame) => frame.inspection.plugin_id === pluginId && frame.inspection.plugin_version === version)) {
      setError('检测到返回祖先包的调用，请使用面包屑返回并检查递归依赖。'); return;
    }
    const controller = new AbortController();
    pending.current = controller;
    setLoading(true);
    setError('');
    try {
      const [response, graph] = await Promise.all([
        inspectCompositePackage(pluginId, version, controller.signal),
        getCompositeDependencyGraph(pluginId, version, controller.signal),
      ]);
      if (controller.signal.aborted) return;
      if (!response.ok || !graph.ok || response.inspection.plugin_id !== pluginId
        || response.inspection.plugin_version !== version || response.inspection.package_digest !== locked.package_digest) {
        throw new Error('依赖包身份与当前精确依赖锁不符，未打开内部图。');
      }
      setFrames([...frames, { inspection: response.inspection, dependencyGraph: graph.dependency_graph,
        assetId: response.inspection.root_asset_id, callSite }]);
      setSelected('');
    } catch (failure) {
      if (!controller.signal.aborted) setError(failure instanceof Error ? failure.message : String(failure));
    } finally {
      if (pending.current === controller) { pending.current = null; setLoading(false); }
    }
  }

  async function openNode(nodeId: string) {
    const node = document?.graph.nodes?.find((entry) => entry.id === nodeId);
    if (!node) return;
    const language = node.language as { target_asset_id?: string } | undefined;
    if (language?.target_asset_id) { visitAsset(language.target_asset_id, '', nodeId); return; }
    if (node.plugin_id && node.plugin_version) await openPackage(node.plugin_id, node.plugin_version, nodeId);
  }

  return <section className="composite-explorer" aria-label="已安装复合蓝图浏览器">
    <div className="composite-view-label">只读 · {asset?.display_name || current.assetId}
      {current.callSite ? <code title={current.callSite}>{current.callSite}</code> : null}
    </div>
    {loading ? <p role="status" className="composite-notice">正在读取锁定的内部蓝图…</p> : null}
    {error ? <p role="alert" className="composite-notice">{error}</p> : null}
    {document ? <BlueprintCanvas key={`${current.inspection.plugin_id}@${current.inspection.plugin_version}/${current.assetId}`}
      nodes={nodes} edges={converted.edges} nodeTypes={nodeTypes} readOnly
      onNodesChange={() => {}} onEdgesChange={() => {}}
      // Keep pointer selection local to ReactFlow: rebuilding controlled nodes
      // between the first and second click breaks native double-click targeting.
      onNodeSelect={() => {}}
      onNodeDoubleClick={(id) => void openNode(id)} onConnect={() => {}} />
      : <div className="composite-unavailable" role="status">当前服务没有返回此资产的内部图。可派生到项目后编辑，或升级支持资产文档的服务。</div>}
    <CompositePackagePanel key={`${current.inspection.plugin_id}@${current.inspection.plugin_version}`}
      inspection={current.inspection} dependencyGraph={current.dependencyGraph}
      selectedAssetId={current.assetId} projectAvailable={projectAvailable} busy={busy || loading}
      onClose={onClose} onDerive={() => onDerive(current.inspection)}
      onBuild={(draft) => onBuild(current.inspection, draft)} onOpenAsset={visitAsset}
      onOpenDependency={(id, version) => void openPackage(id, version)}
      breadcrumbs={<nav className="composite-breadcrumb" aria-label="复合蓝图层级">
        <button type="button" onClick={onClose}>返回项目画布</button>
        {frames.map((frame, index) => <button type="button" key={index}
          aria-current={index === frames.length - 1 ? 'page' : undefined}
          title={frame.callSite || frame.assetId}
          onClick={() => { cancelPending(); setFrames(frames.slice(0, index + 1)); setSelected(''); setError(''); }}>
          {frame.inspection.plugin_id}@{frame.inspection.plugin_version} / {frame.assetId}
        </button>)}
      </nav>} />
  </section>;
}
