import { TimerReset } from 'lucide-react';

import type { PanelAvailability, StudioSimulationStatus } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function SimulationPanel({
  status,
  availability,
}: {
  status: StudioSimulationStatus | null;
  availability: PanelAvailability;
}) {
  if (availability === 'degraded') {
    return (
      <PanelEmptyState
        icon={<TimerReset size={18} />}
        title="Simulation status unavailable"
        detail="The current backend does not expose a simulation clock for this run."
      />
    );
  }
  if (!status) {
    return (
      <PanelEmptyState
        icon={<TimerReset size={18} />}
        title="No simulation clock"
        detail="Batch workflows remain valid; hybrid scheduler facts appear for simulation runs."
      />
    );
  }
  return (
    <dl className="simulation-facts">
      <div><dt>Simulation time</dt><dd>{status.simulationTimeNs} ns</dd></div>
      <div><dt>Processed</dt><dd>{status.processedEvents}</dd></div>
      <div><dt>Emitted</dt><dd>{status.emittedEvents}</dd></div>
      <div><dt>Pending</dt><dd>{status.pendingEvents}</dd></div>
      <div><dt>Input</dt><dd>{status.inputClosed ? 'closed' : 'open'}</dd></div>
    </dl>
  );
}
