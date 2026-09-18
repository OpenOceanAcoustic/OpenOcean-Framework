import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';

import { StudioProvider } from './StudioContext';
import { StudioShell } from './StudioShell';
import type { StudioAssetTab } from './studioState';

const scratch: StudioAssetTab = {
  assetId: 'scratch',
  name: 'Scratch Blueprint',
  assetType: 'scratch',
  sessionId: 'scratch.session',
  revision: 0,
  digest: '',
};

describe('StudioShell', () => {
  it('renders the fixed workspace regions and open asset tabs', () => {
    renderShell();

    expect(screen.getByRole('banner', { name: 'Studio 命令栏' })).toBeInTheDocument();
    expect(screen.getByRole('complementary', { name: '项目资源' })).toBeInTheDocument();
    expect(screen.getByRole('main', { name: '蓝图工作区' })).toBeInTheDocument();
    expect(screen.getByRole('complementary', { name: '属性检查器' })).toBeInTheDocument();
    expect(screen.getByRole('region', { name: '问题' })).toBeInTheDocument();
    expect(screen.getByRole('tab', { name: 'Scratch Blueprint' })).toHaveAttribute('aria-selected', 'true');
  });

  it('switches left, right and bottom panel slots without losing the editor', async () => {
    const user = userEvent.setup();
    renderShell();

    await user.click(screen.getByRole('button', { name: '节点库' }));
    await user.click(screen.getByRole('button', { name: '监视' }));
    await user.click(screen.getByRole('button', { name: '绘图' }));

    expect(screen.getByText('node-library-slot')).toBeVisible();
    expect(screen.getByText('watch-slot')).toBeVisible();
    expect(screen.getByText('plot-slot')).toBeVisible();
    expect(screen.getByText('editor-slot')).toBeVisible();
  });

  it('collapses and restores the bottom dock content', async () => {
    const user = userEvent.setup();
    renderShell();

    await user.click(screen.getByRole('button', { name: '折叠底部面板' }));
    expect(screen.queryByText('problems-slot')).not.toBeInTheDocument();
    expect(screen.getByRole('region', { name: '问题' }).parentElement).toHaveAttribute('data-panel-size', '4.0');

    await user.click(screen.getByRole('button', { name: '展开底部面板' }));
    expect(screen.getByText('problems-slot')).toBeVisible();
    expect(screen.getByRole('region', { name: '问题' }).parentElement).not.toHaveAttribute('data-panel-size', '4.0');
  });
});

function renderShell() {
  return render(
    <StudioProvider initialState={{ openAssets: [scratch], activeAssetId: scratch.assetId }}>
      <StudioShell
        commandBar={<div>command-bar-slot</div>}
        projectExplorer={<div>project-slot</div>}
        nodeLibrary={<div>node-library-slot</div>}
        editor={<div>editor-slot</div>}
        inspector={<div>inspector-slot</div>}
        breakpoints={<div>breakpoints-slot</div>}
        watch={<div>watch-slot</div>}
        callStack={<div>call-stack-slot</div>}
        problems={<div>problems-slot</div>}
        output={<div>output-slot</div>}
        plot={<div>plot-slot</div>}
        history={<div>history-slot</div>}
        trace={<div>trace-slot</div>}
        simulation={<div>simulation-slot</div>}
      />
    </StudioProvider>,
  );
}
