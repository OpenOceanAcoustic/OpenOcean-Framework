import { Handle, Position, type NodeProps } from '@xyflow/react';
import type { BlueprintSocketDescriptor } from '../api/client';
import type { NodeRuntimeState } from '../studio/runtimeStatus';
import { runtimeStateLabel } from '../i18n/zh-CN';
import { NodeDeleteButton, type NodeDeleteAction } from './NodeDeleteButton';

export interface FlowNodeData extends NodeDeleteAction {
  label: string;
  nodeId: string;
  flowNodeKind: string;
  sockets: BlueprintSocketDescriptor[];
  disabled?: boolean;
  runtimeStatus?: NodeRuntimeState;
}

export function FlowNode({ data, selected }: NodeProps) {
  const node = data as unknown as FlowNodeData;
  const inputs = node.sockets.filter((socket) => socket.direction === 'input');
  const outputs = node.sockets.filter((socket) => socket.direction === 'output');
  return <div className={selected ? 'flow-node selected' : 'flow-node'}>
    <header>
      <strong>{node.label}</strong>
      <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>
        {runtimeStateLabel(node.runtimeStatus ?? 'idle')}
      </span>
      <NodeDeleteButton nodeId={node.nodeId} label={node.label} action={node} />
    </header>
    <div className="flow-node-kind">{node.flowNodeKind}</div>
    <div className="flow-socket-columns">
      <FlowSocketColumn direction="input" sockets={inputs} />
      <FlowSocketColumn direction="output" sockets={outputs} />
    </div>
  </div>;
}

function FlowSocketColumn({ direction, sockets }: {
  direction: 'input' | 'output'; sockets: BlueprintSocketDescriptor[];
}) {
  return <div className={`flow-socket-column ${direction}`}>
    {sockets.map((socket) => {
      const isExec = (socket.socket_kind ?? 'data') === 'exec';
      const handleId = isExec || !socket.field_path
        ? socket.pin_id
        : `${socket.pin_id}::${socket.field_path}`;
      return <div className={`flow-socket-row ${isExec ? 'exec' : 'data'}`} key={socket.socket_id}>
        <Handle
          className={isExec ? 'exec-handle' : 'field-handle'}
          type={direction === 'input' ? 'target' : 'source'}
          position={direction === 'input' ? Position.Left : Position.Right}
          id={handleId}
        />
        <span>{socket.display_name || socket.field_path || socket.pin_id}</span>
      </div>;
    })}
  </div>;
}
