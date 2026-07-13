import { FileCode2, FunctionSquare, GitFork, Share2, Waves } from 'lucide-react';

import { useStudio } from '../StudioContext';

export function ProjectExplorer() {
  const { state } = useStudio();
  return (
    <div className="project-explorer">
      <div className="project-summary">
        <Waves size={16} />
        <div>
          <strong>{state.workspaceMode === 'scratch' ? 'Scratch Workspace' : 'OpenOcean Project'}</strong>
          <span>{state.workspaceMode === 'scratch' ? 'Ephemeral OOB compatibility session' : 'Project asset registry'}</span>
        </div>
      </div>
      <div className="project-tree" role="tree" aria-label="Blueprint assets">
        {state.openAssets.length === 0 ? (
          <div className="studio-inline-empty">No blueprint assets are open.</div>
        ) : (
          state.openAssets.map((asset) => {
            const Icon = asset.assetType === 'function_blueprint'
              ? FunctionSquare
              : asset.assetType === 'blueprint_interface'
                ? Share2
                : asset.assetType === 'scratch'
                  ? GitFork
                  : FileCode2;
            return (
              <div
                className={state.activeAssetId === asset.assetId ? 'project-tree-row active' : 'project-tree-row'}
                key={asset.assetId}
                role="treeitem"
                aria-selected={state.activeAssetId === asset.assetId}
              >
                <Icon size={14} />
                <div>
                  <strong>{asset.name}</strong>
                  <span>r{asset.revision} {asset.assetType.replaceAll('_', ' ')}</span>
                </div>
              </div>
            );
          })
        )}
      </div>
      {state.workspaceMode === 'scratch' ? (
        <div className="studio-notice">
          <strong>Project service not opened</strong>
          <span>Scratch remains fully runnable. Durable assets, journal history, and recovery appear after a project is opened.</span>
        </div>
      ) : null}
    </div>
  );
}
