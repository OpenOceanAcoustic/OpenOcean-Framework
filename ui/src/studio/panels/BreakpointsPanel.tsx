import { CircleDotDashed } from 'lucide-react';

import type { StudioBreakpoint } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function BreakpointsPanel({ breakpoints }: { breakpoints: StudioBreakpoint[] }) {
  if (breakpoints.length === 0) {
    return (
      <PanelEmptyState
        icon={<CircleDotDashed size={18} />}
        title="No breakpoints configured"
        detail="Select a node boundary to add a run-scoped breakpoint."
      />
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
        </div>
      ))}
    </div>
  );
}
