import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { CompositePublishPanel } from './CompositePublishPanel';
import { compositePublicPortCandidates } from '../ScratchStudio';

describe('CompositePublishPanel', () => {
  it('publishes the selected project root through an explicit immutable identity', async () => {
    const user = userEvent.setup();
    const onPublish = vi.fn();
    render(<CompositePublishPanel
      asset={{
        asset_id: 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa',
        asset_type: 'workflow_blueprint',
        display_name: 'OOB Pipeline',
        relative_path: 'Assets/Blueprints/oob.oobp.json',
        revision: 4,
        content_digest: 'sha256:content',
        deleted: false,
      }}
      busy={false}
      publicPortCandidates={[{
        id: 'input:entry:input',
        label: '输入 / 请求',
        publicPinId: 'input',
        direction: 'input',
        kind: 'data',
        schemaId: 'oob.request.v1',
        typeId: 'oob.request.v1.payload',
        internalAssetId: 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa',
        internalNodeId: 'entry',
        internalPinId: 'input',
        fieldPath: '',
      }]}
      onClose={vi.fn()}
      onPublish={onPublish}
    />);

    expect(screen.getByText('r4')).toBeVisible();
    await user.click(screen.getByRole('checkbox', { name: '公开端口 输入 / 请求' }));
    await user.click(screen.getByRole('button', { name: '调用 Official Builder' }));
    expect(onPublish).toHaveBeenCalledWith({
      pluginId: 'openocean.project.oob.pipeline',
      pluginVersion: '1.0.0',
      displayName: 'OOB Pipeline',
      outputPath: 'composites/openocean.project.oob.pipeline-1.0.0.apkg',
      bundleDependencies: true,
      publicBindings: [{
        public_pin_id: 'input',
        direction: 'input',
        kind: 'data',
        schema_id: 'oob.request.v1',
        type_id: 'oob.request.v1.payload',
        internal_asset_id: 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa',
        internal_node_id: 'entry',
        internal_pin_id: 'input',
        field_path: '',
      }],
    });
  });
});

describe('compositePublicPortCandidates', () => {
  it('only exposes typed Entry outputs and Return inputs', () => {
    const candidates = compositePublicPortCandidates([
      { id: 'entry', position: { x: 0, y: 0 }, data: {
        manifestNodeId: 'Language.Entry',
        outputs: [{ id: 'request', label: 'Request', schemaId: 'oob.request.v1', typeId: 'oob.request.v1.payload', fields: [] }],
      } },
      { id: 'algorithm', position: { x: 0, y: 0 }, data: {
        manifestNodeId: 'OOB.Run',
        outputs: [{ id: 'result', label: 'Result', schemaId: 'oob.result.v1', typeId: 'oob.result.v1.payload', fields: [] }],
      } },
      { id: 'return', position: { x: 0, y: 0 }, data: {
        manifestNodeId: 'Language.Return',
        inputs: [{ id: 'result', label: 'Result', schemaId: 'oob.result.v1', typeId: 'oob.result.v1.payload', fields: [] }],
      } },
    ], 'aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa');

    expect(candidates.map((candidate) => ({
      publicPinId: candidate.publicPinId,
      direction: candidate.direction,
      internalNodeId: candidate.internalNodeId,
      internalPinId: candidate.internalPinId,
    }))).toEqual([
      { publicPinId: 'input', direction: 'input', internalNodeId: 'entry', internalPinId: 'request' },
      { publicPinId: 'output', direction: 'output', internalNodeId: 'return', internalPinId: 'result' },
    ]);
  });
});
