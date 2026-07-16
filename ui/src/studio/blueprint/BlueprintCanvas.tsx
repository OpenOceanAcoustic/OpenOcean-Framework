import {
  Background,
  BackgroundVariant,
  Controls,
  MiniMap,
  ReactFlow,
  type Connection,
  type Edge,
  type Node,
  type NodeTypes,
  type OnEdgesChange,
  type OnNodesChange,
} from '@xyflow/react';

export function BlueprintCanvas({
  nodes,
  edges,
  nodeTypes,
  onNodesChange,
  onEdgesChange,
  onNodeSelect,
  onNodeDoubleClick,
  onNodeDragStop,
  onConnect,
  onEdgesDelete,
  onTemplateDrop,
}: {
  nodes: Node[];
  edges: Edge[];
  nodeTypes: NodeTypes;
  onNodesChange: OnNodesChange<Node>;
  onEdgesChange: OnEdgesChange<Edge>;
  onNodeSelect: (nodeId: string) => void;
  onNodeDoubleClick?: (nodeId: string) => void;
  onNodeDragStop?: (node: Node) => void;
  onConnect: (connection: Connection) => void;
  onEdgesDelete?: (edges: Edge[]) => void;
  onTemplateDrop?: (templateId: string, position: { x: number; y: number }) => void;
}) {
  return (
    <section className="canvas-region" aria-label="蓝图画布">
      <ReactFlow
        nodes={nodes}
        edges={edges}
        nodeTypes={nodeTypes}
        onNodesChange={onNodesChange}
        onEdgesChange={onEdgesChange}
        onNodeClick={(_, node) => onNodeSelect(node.id)}
        onNodeDoubleClick={(_, node) => onNodeDoubleClick?.(node.id)}
        onNodeDragStop={(_, node) => onNodeDragStop?.(node)}
        onConnect={onConnect}
        onEdgesDelete={onEdgesDelete}
        deleteKeyCode={['Backspace', 'Delete']}
        onDragOver={(event) => {
          if (event.dataTransfer.types.includes('application/openocean-node-template')) {
            event.preventDefault();
            event.dataTransfer.dropEffect = 'copy';
          }
        }}
        onDrop={(event) => {
          const templateId = event.dataTransfer.getData('application/openocean-node-template');
          if (!templateId) return;
          event.preventDefault();
          const rect = event.currentTarget.getBoundingClientRect();
          onTemplateDrop?.(templateId, { x: event.clientX - rect.left, y: event.clientY - rect.top });
        }}
        fitView
        minZoom={0.35}
        maxZoom={1.8}
      >
        <Background color="#9aa9b8" gap={22} variant={BackgroundVariant.Dots} />
        <MiniMap pannable zoomable className="studio-minimap" />
        <Controls position="bottom-left" />
      </ReactFlow>
    </section>
  );
}
