import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { Node } from '@xyflow/react';

import { BreakpointsPanel } from './BreakpointsPanel';
import { OutputPanel } from './BottomPanels';
import { CallStackPanel } from './CallStackPanel';
import { SimulationPanel } from './SimulationPanel';
import { ScratchInspectorPanel } from './ScratchInspectorPanel';
import { TracePanel } from './TracePanel';
import { WatchPanel } from './WatchPanel';
import { StudioProvider } from '../StudioContext';

describe('Studio panels', () => {
  it('keeps plot rendering out of the snapshot output view', () => {
    render(<OutputPanel
      mode="snapshot"
      snapshot={{ ok: true, path: 'snapshot.json', data: { metadata: { outcome: 'completed' } } }}
      report={null}
      operationLog={[]}
      resultSummary={{
        graphId: 'graph',
        outcome: 'completed',
        outputs: [{ id: 'field', schemaId: 'grid', sizeBytes: 16, digest: 'sha256:grid', preview: true }],
      }}
      onModeChange={vi.fn()}
    />);

    expect(screen.getByText(/"outcome": "completed"/)).toBeInTheDocument();
    expect(screen.queryByRole('region', { name: '绘图控件' })).not.toBeInTheDocument();
  });

  it('renders actionable empty states before a debug run starts', () => {
    render(
      <>
        <BreakpointsPanel breakpoints={[]} selectedNodeId="" editable onAdd={vi.fn()} onRemove={vi.fn()} />
        <WatchPanel watches={[]} selectedNodeId="" editable onAdd={vi.fn()} onRemove={vi.fn()} />
        <CallStackPanel frames={[]} />
      </>,
    );

    expect(screen.getByText('尚未配置断点')).toBeInTheDocument();
    expect(screen.getByText('尚未配置监视项')).toBeInTheDocument();
    expect(screen.getByText('当前没有暂停的调用栈')).toBeInTheDocument();
  });

  it('distinguishes unavailable trace and simulation services from empty data', () => {
    render(
      <>
        <TracePanel events={[]} availability="degraded" />
        <SimulationPanel status={null} availability="degraded" />
      </>,
    );

    expect(screen.getByText('运行追踪服务不可用')).toBeInTheDocument();
    expect(screen.getByText('仿真状态不可用')).toBeInTheDocument();
  });

  it('creates debugger controls only for a selected node', async () => {
    const user = userEvent.setup();
    const addBreakpoint = vi.fn();
    const addWatch = vi.fn();
    render(<>
      <BreakpointsPanel breakpoints={[]} selectedNodeId="node-a" editable onAdd={addBreakpoint} onRemove={vi.fn()} />
      <WatchPanel watches={[]} selectedNodeId="node-a" editable onAdd={addWatch} onRemove={vi.fn()} />
    </>);
    await user.click(screen.getByRole('button', { name: '节点执行前' }));
    await user.click(screen.getByRole('button', { name: '监视选中节点的输入' }));
    expect(addBreakpoint).toHaveBeenCalledWith('before_node');
    expect(addWatch).toHaveBeenCalledTimes(1);
  });

  it('enables snapshot and report actions only after their paths exist', () => {
    const run = {
      ok: true,
      run_id: 'run-1',
      session_id: 'session-1',
      lifecycle: 'running',
      snapshot_path: '',
      report_path: '',
      result: null,
      status: null,
    };
    const props = {
      contractLoading: false,
      contractError: false,
      payload: {},
      connectedHandles: new Set<string>(),
      graphEditDisabled: false,
      compatibleSources: [],
      activeRunId: 'run-1',
      run,
      resultSummary: null,
      onPayloadChange: vi.fn(),
      onPayloadApply: vi.fn(),
      onConnectCompatible: vi.fn(),
      onInstanceAliasChange: vi.fn(),
      onLoadSnapshot: vi.fn(),
      onLoadReport: vi.fn(),
    };
    const { rerender } = render(<StudioProvider><ScratchInspectorPanel {...props} /></StudioProvider>);

    expect(screen.getByRole('button', { name: '运行快照' })).toBeDisabled();
    expect(screen.getByRole('button', { name: '报告' })).toBeDisabled();

    rerender(<StudioProvider><ScratchInspectorPanel {...props} run={{
      ...run,
      lifecycle: 'completed',
      snapshot_path: 'runs/run-1/snapshot.json',
      report_path: 'runs/run-1/report.html',
    }} /></StudioProvider>);
    expect(screen.getByRole('button', { name: '运行快照' })).toBeEnabled();
    expect(screen.getByRole('button', { name: '报告' })).toBeEnabled();
  });

  it('edits only the selected node alias while retaining its APKG type name', async () => {
    const user = userEvent.setup();
    const onInstanceAliasChange = vi.fn();
    const selectedNode: Node = {
      id: 'compute-1',
      type: 'pluginNode',
      position: { x: 0, y: 0 },
      data: {
        nodeId: 'compute-1',
        label: '旧别名',
        instanceAlias: '旧别名',
        typeLabel: 'OOB 计算',
        pluginDisplayName: '第三方 OOB 工具包',
        inputs: [],
        outputs: [],
      },
    };
    render(<StudioProvider><ScratchInspectorPanel
      contractLoading={false}
      contractError={false}
      selectedNode={selectedNode}
      payload={{}}
      connectedHandles={new Set<string>()}
      graphEditDisabled={false}
      compatibleSources={[]}
      activeRunId=""
      resultSummary={null}
      onPayloadChange={vi.fn()}
      onPayloadApply={vi.fn()}
      onConnectCompatible={vi.fn()}
      onInstanceAliasChange={onInstanceAliasChange}
      onLoadSnapshot={vi.fn()}
      onLoadReport={vi.fn()}
    /></StudioProvider>);

    const alias = screen.getByPlaceholderText('OOB 计算');
    await user.clear(alias);
    await user.type(alias, '50Hz 测试实例');
    await user.tab();

    expect(onInstanceAliasChange).toHaveBeenCalledWith('compute-1', '50Hz 测试实例');
    expect(screen.getByText(/类型名称由已安装 \.apkg 决定/)).toBeInTheDocument();
  });

  it('inspects a Framework flow node without treating it as a plugin node', () => {
    const selectedNode: Node = {
      id: 'branch', type: 'flowNode', position: { x: 0, y: 0 },
      data: {
        nodeId: 'branch', label: 'Branch', flowNodeKind: 'if', sockets: [],
      },
    };
    render(<StudioProvider><ScratchInspectorPanel
      contractLoading={false}
      contractError={false}
      selectedNode={selectedNode}
      payload={{ value: true }}
      connectedHandles={new Set<string>()}
      graphEditDisabled={false}
      compatibleSources={[]}
      activeRunId=""
      resultSummary={null}
      onPayloadChange={vi.fn()}
      onPayloadApply={vi.fn()}
      onConnectCompatible={vi.fn()}
      onInstanceAliasChange={vi.fn()}
      onLoadSnapshot={vi.fn()}
      onLoadReport={vi.fn()}
    /></StudioProvider>);

    expect(screen.getByText('Branch')).toBeInTheDocument();
    expect(screen.getByText('Framework 流程节点')).toBeInTheDocument();
  });
});
