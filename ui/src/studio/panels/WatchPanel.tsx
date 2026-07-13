import { Eye } from 'lucide-react';

import type { StudioWatch } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function WatchPanel({ watches, selectedNodeId, editable, onAdd, onRemove }: {
  watches: StudioWatch[];
  selectedNodeId: string;
  editable: boolean;
  onAdd: () => void;
  onRemove: (id: string) => void;
}) {
  if (watches.length === 0) {
    return (
      <div><PanelEmptyState icon={<Eye size={18} />} title="No watches configured" detail="Add the selected node input while a debug run is created or paused." />
        <button type="button" disabled={!editable || !selectedNodeId} onClick={onAdd}>Watch selected input</button>
      </div>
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
          <button type="button" aria-label={`Remove ${watch.id}`} onClick={() => onRemove(watch.id)} disabled={!editable}>×</button>
        </div>
      ))}
      <button type="button" disabled={!editable || !selectedNodeId} onClick={onAdd}>Watch selected input</button>
    </div>
  );
}
