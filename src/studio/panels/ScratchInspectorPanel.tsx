import type { Node } from '@xyflow/react';
import { Bug, Eye, RadioTower, Workflow } from 'lucide-react';

import type { RunResponse, ServiceContract } from '../../api/client';
import type { PortFieldView } from '../../components/PluginNode';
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
  activeRunId,
  run,
  resultSummary,
  onPayloadChange,
  onPayloadApply,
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
  activeRunId: string;
  run?: RunResponse;
  resultSummary: SnapshotSummary | null;
  onPayloadChange: (field: PortFieldView, rawValue: unknown) => void;
  onPayloadApply: () => void;
  onLoadSnapshot: () => void;
  onLoadReport: () => void;
}) {
  const { dispatch } = useStudio();
  const nodeId = selectedNode?.id ?? '';
  return (
    <div className="studio-inspector-sections">
      <section className="studio-inspector-section">
        <div className="section-title"><RadioTower size={15} /><span>Service</span></div>
        <dl className="facts">
          <dt>Status</dt><dd>{contractLoading ? 'connecting' : contractError ? 'degraded' : 'ready'}</dd>
          <dt>Contract</dt><dd>{contract?.contract_version ?? 'unavailable'}</dd>
          <dt>Endpoints</dt><dd>{contract?.endpoints.length ?? 0}</dd>
        </dl>
      </section>
      <section className="studio-inspector-section">
        <div className="section-title"><Workflow size={15} /><span>Field Sockets</span></div>
        <SocketInspector
          node={selectedNode}
          payload={payload}
          connectedHandles={connectedHandles}
          onChange={onPayloadChange}
          onApply={onPayloadApply}
          disabled={!nodeId || graphEditDisabled}
        />
      </section>
      <section className="studio-inspector-section">
        <div className="section-title"><Bug size={15} /><span>Debug Setup</span></div>
        {nodeId ? (
          <div className="debug-quick-actions">
            <button type="button" onClick={() => dispatch({ type: 'breakpoint/add', breakpoint: { id: `${nodeId}:before`, nodeId, boundary: 'before_node', enabled: true } })}><Bug size={13} />Before</button>
            <button type="button" onClick={() => dispatch({ type: 'breakpoint/add', breakpoint: { id: `${nodeId}:after`, nodeId, boundary: 'after_node', enabled: true } })}><Bug size={13} />After</button>
            <button type="button" onClick={() => dispatch({ type: 'watch/add', watch: { id: `${nodeId}:output`, label: `${nodeId} output`, path: 'output', status: 'pending' } })}><Eye size={13} />Watch</button>
          </div>
        ) : <span className="small-muted">Select a node to stage run-scoped debug controls.</span>}
      </section>
      <section className="studio-inspector-section">
        <div className="section-title">Run Facts</div>
        <dl className="facts">
          <dt>Run</dt><dd>{activeRunId || 'none'}</dd>
          <dt>Lifecycle</dt><dd>{run?.lifecycle ?? 'idle'}</dd>
          <dt>Snapshot</dt><dd>{shortPath(run?.snapshot_path)}</dd>
          <dt>Report</dt><dd>{shortPath(run?.report_path)}</dd>
          <dt>Outputs</dt><dd>{resultSummary ? `${resultSummary.outputs.length} output(s)` : 'pending'}</dd>
        </dl>
        <div className="button-row">
          <button type="button" onClick={onLoadSnapshot} disabled={!activeRunId}>Snapshot</button>
          <button type="button" onClick={onLoadReport} disabled={!activeRunId}>Report</button>
        </div>
      </section>
    </div>
  );
}
