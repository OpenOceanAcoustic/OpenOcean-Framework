import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { getProjectAsset, updateBlueprintLanguage } from '../../api/client';
import { FunctionContractEditor } from './FunctionContractEditor';

vi.mock('../../api/client', async (original) => ({
  ...await original<typeof import('../../api/client')>(),
  getProjectAsset: vi.fn(),
  updateBlueprintLanguage: vi.fn(),
}));

const asset = {
  asset_id: 'asset-function', relative_path: 'Assets/Blueprints/function.oobp.json',
  asset_type: 'function_blueprint' as const, display_name: 'Function',
  content_digest: 'digest', revision: 7,
};

beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(getProjectAsset).mockResolvedValue({
    ok: true,
    asset: {
      asset_id: asset.asset_id, asset_type: asset.asset_type, display_name: asset.display_name,
      document: {} as never,
      language: {
        callable: { kind: 'procedure', signature_id: 'function.compute', version: 1,
          parameters: [{ id: 'count', direction: 'input', schema_id: 'schema.integer',
            type_id: 'int64', required: false }] },
        state_cells: [{ id: 'state', schema_id: 'schema.integer', type_id: 'int64',
          default_value: 0, max_bytes: 64 }],
        interface_methods: [], interface_bindings: [],
      },
    },
  });
  vi.mocked(updateBlueprintLanguage).mockResolvedValue({ ok: true });
});

describe('FunctionContractEditor', () => {
  it('persists stable typed parameters, defaults and pure-function constraints', async () => {
    const user = userEvent.setup();
    const onUpdated = vi.fn();
    render(<FunctionContractEditor projectId="project-1" asset={asset} disabled={false}
      onUpdated={onUpdated} />);

    await screen.findByDisplayValue('function.compute');
    await user.selectOptions(screen.getByLabelText('调用类型'), 'pure_function');
    fireEvent.change(screen.getByLabelText('count 默认值'), { target: { value: '3' } });
    fireEvent.blur(screen.getByLabelText('count 默认值'));
    await user.click(screen.getByRole('button', { name: /保存接口/ }));

    await waitFor(() => expect(updateBlueprintLanguage).toHaveBeenCalledTimes(1));
    expect(updateBlueprintLanguage).toHaveBeenCalledWith('project-1', asset.asset_id,
      expect.objectContaining({
        callable: expect.objectContaining({ kind: 'pure_function', version: 2,
          parameters: [expect.objectContaining({ id: 'count', default_value: 3 })] }),
        state_cells: [],
      }), 7);
    expect(onUpdated).toHaveBeenCalledTimes(1);
  });
});
