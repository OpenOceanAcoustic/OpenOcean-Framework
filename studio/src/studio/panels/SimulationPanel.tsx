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
        title="仿真状态不可用"
        detail="当前后端没有为本次运行提供仿真时钟。"
      />
    );
  }
  if (!status) {
    return (
      <PanelEmptyState
        icon={<TimerReset size={18} />}
        title="尚未启用仿真时钟"
        detail="批处理工作流仍然有效；仿真运行时将显示混合调度事实。"
      />
    );
  }
  return (
    <dl className="simulation-facts">
      <div><dt>仿真时间</dt><dd>{status.simulationTimeNs} ns</dd></div>
      <div><dt>已处理事件</dt><dd>{status.processedEvents}</dd></div>
      <div><dt>已发出事件</dt><dd>{status.emittedEvents}</dd></div>
      <div><dt>待处理事件</dt><dd>{status.pendingEvents}</dd></div>
      <div><dt>输入</dt><dd>{status.inputClosed ? '已关闭' : '已开启'}</dd></div>
    </dl>
  );
}
