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
  onNodeDragStop,
  onConnect,
}: {
  nodes: Node[];
  edges: Edge[];
  nodeTypes: NodeTypes;
  onNodesChange: OnNodesChange<Node>;
  onEdgesChange: OnEdgesChange<Edge>;
  onNodeSelect: (nodeId: string) => void;
  onNodeDragStop?: (node: Node) => void;
  onConnect: (connection: Connection) => void;
}) {
  return (
    <section className="canvas-region" aria-label="Blueprint canvas">
      <ReactFlow
        nodes={nodes}
        edges={edges}
        nodeTypes={nodeTypes}
        onNodesChange={onNodesChange}
        onEdgesChange={onEdgesChange}
        onNodeClick={(_, node) => onNodeSelect(node.id)}
        onNodeDragStop={(_, node) => onNodeDragStop?.(node)}
        onConnect={onConnect}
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
