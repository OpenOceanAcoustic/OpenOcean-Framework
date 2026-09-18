import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { ParameterInput } from './ParameterInput';
import type { PortFieldView } from './PluginNode';

const field: PortFieldView = { id: 'positions', label: 'Positions', type: 'json', widget: 'json',
  required: true, group: 'General', visibility: 'normal', connectable: false,
  form: { type: 'array', required: true, items: { type: 'object', required: true,
    fields: { depth: { type: 'float64', required: true, min: 0, unit: 'm' },
      note: { type: 'string', required: false } } } } };

describe('contract parameter forms', () => {
  it('edits nested numeric values without JSON and submits an owned object only on apply', () => {
    const commit = vi.fn();
    const current = [{ depth: 10, note: '{literal text}' }];
    render(<ParameterInput field={field} current={current} commit={commit} />);
    fireEvent.click(screen.getByText('编辑 Positions · 1 项'));
    fireEvent.change(screen.getByLabelText('Positions / 1 / depth'), { target: { value: '25' } });
    expect(commit).not.toHaveBeenCalled();
    fireEvent.click(screen.getByText('应用参数'));
    expect(commit).toHaveBeenCalledWith([{ depth: 25, note: '{literal text}' }]);
    expect(current[0].depth).toBe(10);
  });

  it('adds an incomplete row without silently inventing a physical zero', () => {
    const commit = vi.fn();
    render(<ParameterInput field={field} current={[]} commit={commit} />);
    fireEvent.click(screen.getByText('编辑 Positions · 0 项'));
    fireEvent.click(screen.getByText('添加一项'));
    fireEvent.click(screen.getByText('应用参数'));
    expect(commit).not.toHaveBeenCalled();
    expect(screen.getByRole('alert')).toBeTruthy();
    fireEvent.change(screen.getByLabelText('Positions / 1 / depth'), { target: { value: '-1' } });
    fireEvent.click(screen.getByText('应用参数'));
    expect(commit).not.toHaveBeenCalled();
  });

  it('resets unapplied edits when the owning asset value changes', () => {
    const commit = vi.fn();
    const view = render(<ParameterInput field={field} current={[{ depth: 1 }]} commit={commit} />);
    fireEvent.click(screen.getByText('编辑 Positions · 1 项'));
    fireEvent.change(screen.getByLabelText('Positions / 1 / depth'), { target: { value: '2' } });
    view.rerender(<ParameterInput field={field} current={[{ depth: 9 }]} commit={commit} />);
    expect(screen.getByLabelText('Positions / 1 / depth')).toHaveValue(9);
    expect(commit).not.toHaveBeenCalled();
  });
});
