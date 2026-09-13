import type { Node } from '@xyflow/react';
import { Bug, Eye, RadioTower, Workflow } from 'lucide-react';

import type { RunResponse, ServiceContract, ConnectionCandidate } from '../../api/client';
import type { PluginNodeData, PortFieldView } from '../../components/PluginNode';
import { SocketInspector } from '../blueprint/SocketInspector';
import { useStudio } from '../StudioContext';
import { shortPath, type SnapshotSummary } from '../scratch/scratchModel';

export function ScratchInspectorPanel({
  contract,
  contractLoading,
  contractError,
  selectedNode,
  payload,
  connectedHandles,
  graphEditDisabled,
  compatibleSources,
  activeRunId,
  run,
  resultSummary,
  onPayloadChange,
  onPayloadApply,
  onConnectCompatible,
  connectionChoices,
  onInstanceAliasChange,
  onLoadSnapshot,
  onLoadReport,
}: {
  contract?: ServiceContract;
  contractLoading: boolean;
  contractError: boolean;
  selectedNode?: Node;
  payload: Record<string, unknown>;
  connectedHandles: Set<string>;
  graphEditDisabled: boolean;
  compatibleSources: Array<{ id: string; label: string }>;
  activeRunId: string;
  run?: RunResponse;
  resultSummary: SnapshotSummary | null;
  onPayloadChange: (field: PortFieldView, rawValue: unknown) => void;
  onPayloadApply: () => void;
  onConnectCompatible: (sourceNodeId: string, choice?: ConnectionCandidate) => void;
  connectionChoices?: { sourceNodeId: string; candidates: ConnectionCandidate[] } | null;
  onInstanceAliasChange: (nodeId: string, alias: string) => void;
  onLoadSnapshot: () => void;
  onLoadReport: () => void;
}) {
  const { dispatch } = useStudio();
  const nodeId = selectedNode?.id ?? '';
  const pluginNode = selectedNode?.type === 'pluginNode'
    ? selectedNode.data as unknown as PluginNodeData
    : undefined;
  return (
    <div className="studio-inspector-sections">
      <section className="studio-inspector-section">
        <div className="section-title"><RadioTower size={15} /><span>服务</span></div>
        <dl className="facts">
          <dt>状态</dt><dd>{contractLoading ? '正在连接' : contractError ? '异常' : '就绪'}</dd>
          <dt>契约</dt><dd>{contract?.contract_version ?? '不可用'}</dd>
          <dt>接口数</dt><dd>{contract?.endpoints.length ?? 0}</dd>
        </dl>
      </section>
      <section className="studio-inspector-section">
        <div className="section-title"><Workflow size={15} /><span>字段端点</span></div>
        {pluginNode ? (
          <label className="form-stack">
            <span>实例别名</span>
            <input
              key={`${nodeId}:${pluginNode.instanceAlias ?? ''}`}
              defaultValue={pluginNode.instanceAlias ?? ''}
              placeholder={pluginNode.typeLabel ?? pluginNode.label}
              disabled={graphEditDisabled}
              onBlur={(event) => onInstanceAliasChange(nodeId, event.target.value)}
            />
            <small>类型名称由已安装 .apkg 决定；别名只属于当前蓝图节点。</small>
          </label>
        ) : null}
        <SocketInspector
          node={selectedNode}
          payload={payload}
          connectedHandles={connectedHandles}
          onChange={onPayloadChange}
          onApply={onPayloadApply}
          disabled={!nodeId || graphEditDisabled}
        />
        {connectionChoices?.candidates.length ? <div className="connection-choices">
          <strong>连接分析：选择来源或插入适配器</strong>
          {connectionChoices.candidates.map(choice => <button type="button"
            key={`${choice.source_pin_id}:${choice.source_field}:${choice.target_pin_id}:${choice.target_field}`}
            disabled={graphEditDisabled || choice.status !== "ambiguous"} onClick={() => onConnectCompatible(connectionChoices.sourceNodeId, choice)}>
            {choice.source_pin_id}{choice.source_field ? `.${choice.source_field}` : ""} → {choice.target_pin_id}{choice.target_field ? `.${choice.target_field}` : ""}
            {choice.status === "adapter_required" ? "（需要显式适配器）" : choice.status === "incompatible" ? "（没有兼容输出）" : ""}
          </button>)}
        </div> : null}
        {compatibleSources.length > 0 ? (
          <div className="debug-quick-actions">
            {compatibleSources.map((source) => (
              <button
                key={source.id}
                type="button"
                disabled={graphEditDisabled}
                title={`连接来自 ${source.label} 的兼容字段`}
                onClick={() => onConnectCompatible(source.id)}
              >
                <Workflow size={13} />从 {source.label} 自动连接
              </button>
            ))}
          </div>
        ) : null}
      </section>
      <section className="studio-inspector-section">
        <div className="section-title"><Bug size={15} /><span>调试设置</span></div>
        {nodeId ? (
          <div className="debug-quick-actions">
            <button type="button" onClick={() => dispatch({ type: 'breakpoint/add', breakpoint: { id: `${nodeId}:before`, nodeId, boundary: 'before_node', enabled: true } })}><Bug size={13} />执行前</button>
            <button type="button" onClick={() => dispatch({ type: 'breakpoint/add', breakpoint: { id: `${nodeId}:after`, nodeId, boundary: 'after_node', enabled: true } })}><Bug size={13} />执行后</button>
            <button type="button" onClick={() => dispatch({ type: 'watch/add', watch: { id: `${nodeId}:output`, label: `${nodeId} output`, path: 'output', status: 'pending' } })}><Eye size={13} />监视</button>
          </div>
        ) : <span className="small-muted">选择节点以配置本次运行的调试控件。</span>}
      </section>
      <section className="studio-inspector-section">
        <div className="section-title">运行事实</div>
        <dl className="facts">
          <dt>运行</dt><dd>{activeRunId || '无'}</dd>
          <dt>生命周期</dt><dd>{run?.lifecycle ?? '空闲'}</dd>
          <dt>运行快照</dt><dd>{shortPath(run?.snapshot_path)}</dd>
          <dt>报告</dt><dd>{shortPath(run?.report_path)}</dd>
          <dt>输出</dt><dd>{resultSummary ? `${resultSummary.outputs.length} 个` : '等待中'}</dd>
        </dl>
        <div className="button-row">
          <button type="button" onClick={onLoadSnapshot} disabled={!activeRunId || !run?.snapshot_path}>运行快照</button>
          <button type="button" onClick={onLoadReport} disabled={!activeRunId || !run?.report_path}>报告</button>
        </div>
      </section>
    </div>
  );
}
