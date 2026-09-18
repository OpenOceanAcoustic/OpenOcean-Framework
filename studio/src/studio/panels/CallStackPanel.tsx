import { ListTree } from 'lucide-react';

import type { StudioCallFrame } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function CallStackPanel({ frames, onOpen }: {
  frames: StudioCallFrame[]; onOpen?: (frame: StudioCallFrame) => void;
}) {
  if (frames.length === 0) {
    return (
      <PanelEmptyState
        icon={<ListTree size={18} />}
        title="当前没有暂停的调用栈"
        detail="调试会话在可调用边界暂停后，调用帧将显示在此处。"
      />
    );
  }
  return (
    <ol className="call-stack-list">
      {frames.map((frame, index) => (
        <li key={frame.id}>
          <span>{index}</span>
          <div>
            {onOpen ? <button type="button" className="call-stack-location" title={frame.callSite}
              onClick={() => onOpen(frame)}>{frame.callableName}</button> : <strong>{frame.callableName}</strong>}
            <code>{frame.nodeId ?? frame.assetId}</code>
          </div>
        </li>
      ))}
    </ol>
  );
}
