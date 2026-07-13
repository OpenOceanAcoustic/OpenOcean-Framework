import { ListTree } from 'lucide-react';

import type { StudioCallFrame } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function CallStackPanel({ frames }: { frames: StudioCallFrame[] }) {
  if (frames.length === 0) {
    return (
      <PanelEmptyState
        icon={<ListTree size={18} />}
        title="No paused call stack"
        detail="Frames appear when a debug session pauses at a callable boundary."
      />
    );
  }
  return (
    <ol className="call-stack-list">
      {frames.map((frame, index) => (
        <li key={frame.id}>
          <span>{index}</span>
          <div>
            <strong>{frame.callableName}</strong>
            <code>{frame.nodeId ?? frame.assetId}</code>
          </div>
        </li>
      ))}
    </ol>
  );
}
