import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import { StudioProvider } from '../StudioContext';
import { ProjectExplorer } from './ProjectExplorer';

describe('ProjectExplorer', () => {
  it('opens durable assets and exposes project creation controls', async () => {
    const user = userEvent.setup();
    const onCreateProject = vi.fn();
    const onOpenAsset = vi.fn();
    render(
      <StudioProvider>
        <ProjectExplorer
          projectRoot="E:/projects/demo"
          project={{
            project_id: 'project-1', name: 'Demo', root: 'E:/projects/demo',
            mode: 'read_write', journal_sequence: 3, active_asset_count: 1,
            autosave_healthy: true, autosave_error: '',
          }}
          assets={[{
            asset_id: 'asset-1', relative_path: 'Assets/Blueprints/main.oobp.json',
            asset_type: 'workflow_blueprint', display_name: 'Main',
            content_digest: 'digest', revision: 2,
          }]}
          busy={false}
          onProjectRootChange={vi.fn()}
          onCreateProject={onCreateProject}
          onOpenProject={vi.fn()}
          onCreateAsset={vi.fn()}
          onOpenAsset={onOpenAsset}
        />
      </StudioProvider>,
    );

    await user.click(screen.getByRole('treeitem', { name: /Main/ }));
    expect(onOpenAsset).toHaveBeenCalledWith(expect.objectContaining({ asset_id: 'asset-1' }));
    await user.click(screen.getByRole('button', { name: 'Create' }));
    expect(onCreateProject).toHaveBeenCalledWith('OpenOceanProject');
    expect(screen.getByText(/journal 3/)).toBeVisible();
  });
});
