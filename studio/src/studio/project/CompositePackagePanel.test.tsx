import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { CompositePackagePanel } from './CompositePackagePanel';

const inspection = {
  plugin_id: 'openocean.demo.pipeline',
  plugin_version: '1.0.0',
  package_digest: 'sha256:package',
  root_asset_id: 'asset-root',
  root_content_digest: 'sha256:content',
  root_execution_digest: 'sha256:execution',
  max_call_depth: 8,
  assets: [{
    asset_path: 'assets/main.oobp.json', asset_id: 'asset-root',
    asset_type: 'workflow_blueprint', content_digest: 'sha256:content',
    execution_digest: 'sha256:execution',
  }],
  public_bindings: [],
  dependencies: [],
};

describe('CompositePackagePanel', () => {
  it('shows immutable package facts and blocks derivation without a project', () => {
    render(<CompositePackagePanel
      inspection={inspection}
      dependencyGraph={{ root: 'openocean.demo.pipeline@1.0.0', nodes: [{
        plugin_id: 'openocean.demo.pipeline', plugin_version: '1.0.0',
        package_digest: 'sha256:package', interface_hash: '', composite: true,
        dependencies: ['openocean.demo.compute@1.0.0'],
      }] }}
      projectAvailable={false}
      busy={false}
      onClose={vi.fn()}
      onDerive={vi.fn()}
      onBuild={vi.fn()}
    />);
    expect(screen.getAllByText('openocean.demo.pipeline@1.0.0')).not.toHaveLength(0);
    expect(screen.getByText('assets/main.oobp.json')).toBeVisible();
    expect(screen.getByText('openocean.demo.compute@1.0.0')).toBeVisible();
    expect(screen.getByRole('button', { name: '派生到当前项目' })).toBeDisabled();
  });

  it('submits an explicit new package identity through the official builder action', async () => {
    const user = userEvent.setup();
    const onBuild = vi.fn();
    const onDerive = vi.fn();
    render(<CompositePackagePanel
      inspection={inspection}
      dependencyGraph={{ root: 'openocean.demo.pipeline@1.0.0', nodes: [] }}
      projectAvailable
      busy={false}
      onClose={vi.fn()}
      onDerive={onDerive}
      onBuild={onBuild}
    />);
    await user.click(screen.getByRole('button', { name: '派生到当前项目' }));
    expect(onDerive).toHaveBeenCalledTimes(1);
    await user.clear(screen.getByLabelText('新插件版本'));
    await user.type(screen.getByLabelText('新插件版本'), '1.1.0');
    await user.click(screen.getByRole('checkbox', { name: '内嵌精确依赖包' }));
    await user.click(screen.getByRole('button', { name: '构建复合插件' }));
    expect(onBuild).toHaveBeenCalledWith(expect.objectContaining({
      pluginId: 'openocean.demo.pipeline.derived',
      pluginVersion: '1.1.0',
      outputPath: 'composites/openocean.demo.pipeline.derived-1.1.0.apkg',
      bundleDependencies: true,
    }));
  });
});
