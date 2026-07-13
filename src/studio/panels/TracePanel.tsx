import { Activity } from 'lucide-react';

import type { PanelAvailability, StudioTraceEvent } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function TracePanel({
  events,
  availability,
}: {
  events: StudioTraceEvent[];
  availability: PanelAvailability;
}) {
  if (availability === 'degraded') {
    return (
      <PanelEmptyState
        icon={<Activity size={18} />}
        title="Trace service unavailable"
        detail="Live run events remain available; persisted trace facts could not be queried."
      />
    );
  }
  if (availability === 'loading') {
    return <PanelEmptyState title="Loading trace" detail="Reading bounded trace events for this run." />;
  }
  if (events.length === 0) {
    return (
      <PanelEmptyState
        icon={<Activity size={18} />}
        title="No trace events"
        detail="Start a traced run to populate the runtime timeline."
      />
    );
  }
  return (
    <div className="trace-event-list">
      {events.map((event) => (
        <div className="trace-event-row" key={`${event.sequence}:${event.channel}:${event.name}`}>
          <code>{event.sequence}</code>
          <span className={`trace-lane trace-lane-${event.channel}`}>{event.channel}</span>
          <strong>{event.name}</strong>
          <span>{event.nodeId ?? 'run'}</span>
        </div>
      ))}
    </div>
  );
}
