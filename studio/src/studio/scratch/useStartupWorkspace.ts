import { useEffect, useRef } from 'react';
import { getProject, openProject, type ProjectAssetEntry } from '../../api/client';

// Deployment defaults only; project contents still load through normal backend APIs.
export const startupWorkspace = {
  projectRoot: (import.meta.env.VITE_OPENOCEAN_STARTUP_PROJECT ?? '').trim(),
  projectId: (import.meta.env.VITE_OPENOCEAN_STARTUP_PROJECT_ID ?? '').trim(),
  assetId: (import.meta.env.VITE_OPENOCEAN_STARTUP_ASSET ?? '').trim(),
};

export async function openWorkspaceProject(root: string) {
  if (root !== startupWorkspace.projectRoot || !startupWorkspace.projectId) return openProject(root);
  const findOpenProject = async () => {
    const existing = await getProject(startupWorkspace.projectId).catch(() => null);
    if (existing && existing.project.root !== root) throw new Error('默认项目身份与目录不一致。');
    return existing;
  };
  const existing = await findOpenProject();
  if (existing) return existing;
  try {
    return await openProject(root);
  } catch (error) {
    // Another browser tab may have acquired the project between lookup and open.
    const opened = await findOpenProject();
    if (opened) return opened;
    throw error;
  }
}

interface Options {
  ready: boolean;
  projectRoot: string;
  openedProjectRoot?: string;
  activeAssetId: string;
  assets?: ProjectAssetEntry[];
  assetsError: unknown;
  openProject: () => void;
  openAsset: (asset: ProjectAssetEntry) => Promise<void>;
  onError: (error: unknown) => void;
}

export function useStartupWorkspace(options: Options) {
  const phase = useRef<'idle' | 'project' | 'done'>('idle');
  useEffect(() => {
    if (!startupWorkspace.projectRoot || !startupWorkspace.assetId || phase.current === 'done') return;
    // Explicit navigation or a changed project directory takes precedence over startup.
    if (options.projectRoot !== startupWorkspace.projectRoot ||
        (options.activeAssetId && options.activeAssetId !== 'scratch.local')) {
      phase.current = 'done';
      return;
    }
    if (!options.ready) return;
    if (phase.current === 'idle') {
      phase.current = 'project';
      options.openProject();
      return;
    }
    if (!options.openedProjectRoot) return;
    if (options.openedProjectRoot !== startupWorkspace.projectRoot) {
      phase.current = 'done';
      return;
    }
    if (options.assetsError) {
      phase.current = 'done';
      options.onError(options.assetsError);
      return;
    }
    if (!options.assets) return;
    phase.current = 'done';
    const asset = options.assets.find(item => item.asset_id === startupWorkspace.assetId && !item.deleted);
    if (!asset) {
      options.onError(new Error('默认蓝图不存在，请在项目面板选择要打开的资产。'));
      return;
    }
    void options.openAsset(asset).catch(options.onError);
  }, [options]);
}
