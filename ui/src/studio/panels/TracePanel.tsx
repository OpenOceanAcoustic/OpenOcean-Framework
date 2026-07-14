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
        title="运行追踪服务不可用"
        detail="实时事件仍可读取，但无法查询已持久化的追踪事实。"
      />
    );
  }
  if (availability === 'loading') {
    return <PanelEmptyState title="正在加载运行追踪" detail="正在读取本次运行的受限追踪事件。" />;
  }
  if (events.length === 0) {
    return (
      <PanelEmptyState
        icon={<Activity size={18} />}
        title="暂无追踪事件"
        detail="启动带追踪的运行后，此处将显示时间线。"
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
