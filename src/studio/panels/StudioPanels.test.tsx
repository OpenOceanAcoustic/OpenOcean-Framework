import { render, screen } from '@testing-library/react';
import { describe, expect, it } from 'vitest';

import { BreakpointsPanel } from './BreakpointsPanel';
import { CallStackPanel } from './CallStackPanel';
import { SimulationPanel } from './SimulationPanel';
import { TracePanel } from './TracePanel';
import { WatchPanel } from './WatchPanel';

describe('Studio panels', () => {
  it('renders actionable empty states before a debug run starts', () => {
    render(
      <>
        <BreakpointsPanel breakpoints={[]} />
        <WatchPanel watches={[]} />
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
});
