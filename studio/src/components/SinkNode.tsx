import { Handle, Position, type NodeProps } from '@xyflow/react';
import { LineChart, Save } from 'lucide-react';
import type { NodeRuntimeState } from '../studio/runtimeStatus';
import { NodeDeleteButton, type NodeDeleteAction } from './NodeDeleteButton';

export interface SinkNodeData extends NodeDeleteAction {
  inputHandle?: string;
  summaryHandle?: string;
  label: string;
  nodeId: string;
  manifestNodeId: string;
  sinkKind: 'save-json' | 'save-artifact' | 'plot-preview';
  inputPinId: 'data' | 'artifact';
  path?: string;
  runtimeStatus?: NodeRuntimeState;
}

export function SinkNode({ data, selected }: NodeProps) {
  const node = data as unknown as SinkNodeData;
  const Icon = node.sinkKind === 'plot-preview' ? LineChart : Save;
  return (
    <div className={selected ? 'sink-node selected' : 'sink-node'}>
      <Handle
        className="field-handle sink-input"
        type="target"
        position={Position.Left}
        id={node.inputHandle}
      />
      <div className="mini-node-header">
        <Icon size={14} aria-hidden="true" />
        <strong>{node.label}</strong>
        <div className="node-card-actions">
          <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>{node.runtimeStatus ?? 'idle'}</span>
          <NodeDeleteButton nodeId={node.nodeId} label={node.label} action={node} />
        </div>
      </div>
      <div className="sink-path">{node.path || node.sinkKind}</div>
      <Handle
        className="field-handle sink-output"
        type="source"
        position={Position.Right}
        id={node.summaryHandle}
      />
    </div>
  );
}
