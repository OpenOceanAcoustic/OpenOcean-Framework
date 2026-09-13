import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import type { BlueprintNodeTemplate } from '../../api/client';
import { PluginReferencePanel } from './PluginReferencePanel';

const templates = ['1.0.0', '2.0.0'].map((version) => ({
  node_template_id: `demo@${version}`, plugin_id: 'demo', plugin_version: version,
  display_name: '复合计算', manifest_node_id: 'Run', abi_version: '1', sockets: [],
} as unknown as BlueprintNodeTemplate));

describe('Explicit parent reference updates', () => {
  it('requires a selected version and an explicit action for one call site', () => {
    const update = vi.fn();
    render(<PluginReferencePanel nodeId="parent-call" pluginId="demo" version="1.0.0"
      templates={templates} connectionCount={2} disabled={false} onUpdate={update} />);
    const apply = screen.getByRole('button', { name: '更新此调用点' });
    expect(apply).toBeDisabled();
    fireEvent.change(screen.getByLabelText('目标插件版本'), { target: { value: 'demo@2.0.0' } });
    expect(update).not.toHaveBeenCalled();
    fireEvent.click(apply);
    expect(update).toHaveBeenCalledExactlyOnceWith('demo@2.0.0');
    expect(screen.getByText(/parent-call.*2 条连线/)).toBeInTheDocument();
  });
  it('cannot mutate a running or installed read-only graph', () => {
    render(<PluginReferencePanel nodeId="parent-call" pluginId="demo" version="1.0.0"
      templates={templates} connectionCount={0} disabled onUpdate={vi.fn()} />);
    expect(screen.getByLabelText('目标插件版本')).toBeDisabled();
    expect(screen.getByRole('button', { name: '更新此调用点' })).toBeDisabled();
  });
});
