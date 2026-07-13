import { Handle, Position, type NodeProps } from '@xyflow/react';
import type { NodeRuntimeState } from '../studio/runtimeStatus';

export interface ValueControlNodeData {
  label: string;
  nodeId: string;
  manifestNodeId: string;
  valueKind: string;
  value: unknown;
  runtimeStatus?: NodeRuntimeState;
}

export function ValueControlNode({ data, selected }: NodeProps) {
  const node = data as unknown as ValueControlNodeData;
  return (
    <div className={selected ? 'value-control-node selected' : 'value-control-node'}>
      <div className="mini-node-header">
        <strong>{node.label}</strong>
        <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>{node.runtimeStatus ?? node.valueKind}</span>
      </div>
      <div className="value-display">{formatValue(node.value)}</div>
      <Handle
        className="field-handle value-output"
        type="source"
        position={Position.Right}
        id="value::value"
      />
    </div>
  );
}

function formatValue(value: unknown): string {
  if (value === undefined || value === null || value === '') return 'unset';
  if (typeof value === 'object') return JSON.stringify(value);
  return String(value);
}
