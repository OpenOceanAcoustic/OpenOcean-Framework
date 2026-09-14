import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { ValidatedFieldInput, type PortFieldView } from './PluginNode';
const field: PortFieldView = { id: 'options', label: 'Options', type: 'json', required: true,
  group: 'Options', visibility: 'normal', widget: 'json', connectable: false };
describe('structured input ownership', () => {
  it('keeps malformed editor text separate from committed structured values', () => {
    const commit = vi.fn();
    const { rerender } = render(<ValidatedFieldInput field={field} current={{ valid: 1 }} commit={commit} />);
    const input = screen.getByLabelText('options');
    fireEvent.change(input, { target: { value: '{broken' } });
    fireEvent.blur(input);
    expect(commit).not.toHaveBeenCalled();
    expect(screen.getByRole('alert')).toBeTruthy();
    rerender(<ValidatedFieldInput field={field} current={{ valid: 2 }} commit={commit} />);
    expect((input as HTMLInputElement).value).toBe('{"valid":2}');
    fireEvent.change(input, { target: { value: '{"a":1,"a":2}' } });
    fireEvent.blur(input);
    expect(commit).not.toHaveBeenCalled();
    fireEvent.change(input, { target: { value: '{"next":3}' } });
    fireEvent.blur(input);
    expect(commit).toHaveBeenCalledWith({ next: 3 });
  });
  it('does not interpret JSON-looking string parameters', () => {
    const commit = vi.fn();
    render(<ValidatedFieldInput field={{ ...field, type: 'string', widget: 'text' }} current="" commit={commit} />);
    const input = screen.getByLabelText('options');
    fireEvent.change(input, { target: { value: 'true' } });
    fireEvent.blur(input);
    expect(commit).toHaveBeenCalledWith('true');
  });
});
