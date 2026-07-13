import { Eye } from 'lucide-react';

import type { StudioWatch } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function WatchPanel({ watches }: { watches: StudioWatch[] }) {
  if (watches.length === 0) {
    return (
      <PanelEmptyState
        icon={<Eye size={18} />}
        title="No watches configured"
        detail="Add a schema field from the Inspector while a debug run is created or paused."
      />
    );
  }
  return (
    <div className="studio-panel-list">
      {watches.map((watch) => (
        <div className="studio-list-row watch-row" key={watch.id}>
          <div>
            <strong>{watch.label}</strong>
            <code>{watch.path}</code>
          </div>
          <span className="studio-state-chip">{watch.status}</span>
          <pre>{watch.preview ?? 'Waiting for a safe debug boundary.'}</pre>
        </div>
      ))}
    </div>
  );
}
