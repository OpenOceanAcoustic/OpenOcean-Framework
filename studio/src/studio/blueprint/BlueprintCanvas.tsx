import { useEffect, useState } from 'react';
import { Trash2 } from 'lucide-react';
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
  type ReactFlowInstance,
  type Viewport,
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
  edgeDeletionDisabled = false,
  onTemplateDrop,
  readOnly = false,
  initialViewport,
  onViewportChange,
}: {
  readOnly?: boolean;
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
  edgeDeletionDisabled?: boolean;
  onTemplateDrop?: (templateId: string, position: { x: number; y: number }) => void;
  initialViewport?: Viewport;
  onViewportChange?: (viewport: Viewport) => void;
}) {
  const [edgeMenu, setEdgeMenu] = useState<{
    edge: Edge;
    position: { x: number; y: number };
  } | null>(null);
  const [flow, setFlow] = useState<ReactFlowInstance<Node, Edge> | null>(null);
  useEffect(() => {
    if (flow && initialViewport) void flow.setViewport(initialViewport, { duration: 0 });
  }, [flow, initialViewport]);
  return (
    <section className="canvas-region" aria-label="蓝图画布">
      <ReactFlow
        nodes={nodes}
        edges={edges}
        onInit={setFlow}
        nodeTypes={nodeTypes}
        zoomOnDoubleClick={!readOnly && !onNodeDoubleClick}
        nodesDraggable={!readOnly}
        nodesConnectable={!readOnly}
        edgesReconnectable={!readOnly}
        onNodesChange={readOnly ? undefined : onNodesChange}
        onEdgesChange={readOnly ? undefined : onEdgesChange}
        onNodeClick={(_, node) => onNodeSelect(node.id)}
        onNodeDoubleClick={(_, node) => onNodeDoubleClick?.(node.id)}
        onNodeDragStop={(_, node) => { if (!readOnly) onNodeDragStop?.(node); }}
        onConnect={readOnly ? undefined : onConnect}
        onEdgesDelete={readOnly ? undefined : onEdgesDelete}
        onEdgeContextMenu={(event, edge) => {
          event.preventDefault();
          setEdgeMenu({ edge, position: { x: event.clientX, y: event.clientY } });
        }}
        onPaneClick={() => setEdgeMenu(null)}
        onMoveStart={() => setEdgeMenu(null)}
        onMoveEnd={(_, viewport) => onViewportChange?.(viewport)}
        deleteKeyCode={readOnly || edgeDeletionDisabled ? null : ['Backspace', 'Delete']}
        onDragOver={(event) => {
          if (!readOnly && event.dataTransfer.types.includes('application/openocean-node-template')) {
            event.preventDefault();
            event.dataTransfer.dropEffect = 'copy';
          }
        }}
        onDrop={(event) => {
          if (readOnly) return;
          const templateId = event.dataTransfer.getData('application/openocean-node-template');
          if (!templateId) return;
          event.preventDefault();
          const rect = event.currentTarget.getBoundingClientRect();
          onTemplateDrop?.(templateId, { x: event.clientX - rect.left, y: event.clientY - rect.top });
        }}
        onlyRenderVisibleElements={nodes.length > 100}
        defaultViewport={initialViewport}
        fitView={!initialViewport}
        minZoom={0.35}
        maxZoom={1.8}
      >
        <Background color="#9aa9b8" gap={22} variant={BackgroundVariant.Dots} />
        <MiniMap pannable zoomable className="studio-minimap" />
        <Controls position="bottom-left" showInteractive={!readOnly} />
      </ReactFlow>
      {edgeMenu ? <EdgeContextMenu
        edge={edgeMenu.edge}
        position={edgeMenu.position}
        disabled={readOnly || edgeDeletionDisabled}
        onDelete={(edge) => onEdgesDelete?.([edge])}
        onDismiss={() => setEdgeMenu(null)}
      /> : null}
    </section>
  );
}

export function EdgeContextMenu({ edge, position, disabled, onDelete, onDismiss }: {
  edge: Edge;
  position: { x: number; y: number };
  disabled: boolean;
  onDelete: (edge: Edge) => void;
  onDismiss: () => void;
}) {
  return <div className="edge-context-menu" role="menu"
    style={{ left: position.x, top: position.y }}>
    <button type="button" role="menuitem" disabled={disabled} aria-label="删除连接"
      title="删除连接" onClick={() => { onDelete(edge); onDismiss(); }}>
      <Trash2 size={14} aria-hidden="true" />
      <span>删除连接</span>
    </button>
  </div>;
}
