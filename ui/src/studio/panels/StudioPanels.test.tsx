import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { BreakpointsPanel } from './BreakpointsPanel';
import { CallStackPanel } from './CallStackPanel';
import { SimulationPanel } from './SimulationPanel';
import { TracePanel } from './TracePanel';
import { WatchPanel } from './WatchPanel';

describe('Studio panels', () => {
  it('renders actionable empty states before a debug run starts', () => {
    render(
      <>
        <BreakpointsPanel breakpoints={[]} selectedNodeId="" editable onAdd={vi.fn()} onRemove={vi.fn()} />
        <WatchPanel watches={[]} selectedNodeId="" editable onAdd={vi.fn()} onRemove={vi.fn()} />
        <CallStackPanel frames={[]} />
      </>,
    );

    expect(screen.getByText('No breakpoints configured')).toBeInTheDocument();
    expect(screen.getByText('No watches configured')).toBeInTheDocument();
    expect(screen.getByText('No paused call stack')).toBeInTheDocument();
  });

  it('distinguishes unavailable trace and simulation services from empty data', () => {
    render(
      <>
        <TracePanel events={[]} availability="degraded" />
        <SimulationPanel status={null} availability="degraded" />
      </>,
    );

    expect(screen.getByText('Trace service unavailable')).toBeInTheDocument();
    expect(screen.getByText('Simulation status unavailable')).toBeInTheDocument();
  });

  it('creates debugger controls only for a selected node', async () => {
    const user = userEvent.setup();
    const addBreakpoint = vi.fn();
    const addWatch = vi.fn();
    render(<>
      <BreakpointsPanel breakpoints={[]} selectedNodeId="node-a" editable onAdd={addBreakpoint} onRemove={vi.fn()} />
      <WatchPanel watches={[]} selectedNodeId="node-a" editable onAdd={addWatch} onRemove={vi.fn()} />
    </>);
    await user.click(screen.getByRole('button', { name: 'Before node' }));
    await user.click(screen.getByRole('button', { name: 'Watch selected input' }));
    expect(addBreakpoint).toHaveBeenCalledWith('before_node');
    expect(addWatch).toHaveBeenCalledTimes(1);
  });
});
