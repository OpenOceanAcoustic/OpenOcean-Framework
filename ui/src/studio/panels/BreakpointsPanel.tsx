import { CircleDotDashed } from 'lucide-react';

import type { StudioBreakpoint } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function BreakpointsPanel({ breakpoints, selectedNodeId, editable, onAdd, onRemove }: {
  breakpoints: StudioBreakpoint[];
  selectedNodeId: string;
  editable: boolean;
  onAdd: (boundary: StudioBreakpoint['boundary']) => void;
  onRemove: (id: string) => void;
}) {
  if (breakpoints.length === 0) {
    return (
      <div><PanelEmptyState icon={<CircleDotDashed size={18} />} title="No breakpoints configured" detail="Select a node boundary to add a run-scoped breakpoint." />
        <BreakpointActions selectedNodeId={selectedNodeId} editable={editable} onAdd={onAdd} />
      </div>
    );
  }
  return (
    <div className="studio-panel-list">
      {breakpoints.map((breakpoint) => (
        <div className="studio-list-row" key={breakpoint.id}>
          <span className={breakpoint.enabled ? 'status-dot active' : 'status-dot'} />
          <div>
            <strong>{breakpoint.nodeId}</strong>
            <span>{breakpoint.boundary.replaceAll('_', ' ')}</span>
          </div>
          <button type="button" aria-label={`Remove ${breakpoint.id}`} onClick={() => onRemove(breakpoint.id)} disabled={!editable}>×</button>
        </div>
      ))}
      <BreakpointActions selectedNodeId={selectedNodeId} editable={editable} onAdd={onAdd} />
    </div>
  );
}

function BreakpointActions({ selectedNodeId, editable, onAdd }: {
  selectedNodeId: string;
  editable: boolean;
  onAdd: (boundary: StudioBreakpoint['boundary']) => void;
}) {
  return <div className="scratch-action-grid">
    <button type="button" disabled={!editable || !selectedNodeId} onClick={() => onAdd('before_node')}>Before node</button>
    <button type="button" disabled={!editable || !selectedNodeId} onClick={() => onAdd('after_node')}>After node</button>
  </div>;
}
