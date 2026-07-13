import { useState } from 'react';
import { FileCode2, FunctionSquare, GitFork, Share2, Waves } from 'lucide-react';

import type { ProjectAssetEntry, ProjectResponse } from '../../api/client';
import { useStudio } from '../StudioContext';

export function ProjectExplorer({
  projectRoot,
  project,
  assets,
  busy,
  onProjectRootChange,
  onCreateProject,
  onOpenProject,
  onCreateAsset,
  onOpenAsset,
}: {
  projectRoot: string;
  project: ProjectResponse['project'] | null;
  assets: ProjectAssetEntry[];
  busy: boolean;
  onProjectRootChange: (value: string) => void;
  onCreateProject: (name: string) => void;
  onOpenProject: () => void;
  onCreateAsset: (name: string, type: ProjectAssetEntry['asset_type']) => void;
  onOpenAsset: (asset: ProjectAssetEntry) => void;
}) {
  const { state } = useStudio();
  const [projectName, setProjectName] = useState('OpenOceanProject');
  const [assetName, setAssetName] = useState('MainWorkflow');
  const [assetType, setAssetType] = useState<ProjectAssetEntry['asset_type']>('workflow_blueprint');
  return (
    <div className="project-explorer">
      <div className="project-summary">
        <Waves size={16} />
        <div>
          <strong>{project?.name ?? (state.workspaceMode === 'scratch' ? 'Scratch Workspace' : 'OpenOcean Project')}</strong>
          <span>{project ? `${project.mode} · journal ${project.journal_sequence}` : 'Open or create a durable project'}</span>
        </div>
      </div>
      <div className="form-stack project-open-controls">
        <label><span>Project directory</span><input value={projectRoot} onChange={(event) => onProjectRootChange(event.target.value)} /></label>
        <label><span>Project name</span><input value={projectName} onChange={(event) => setProjectName(event.target.value)} /></label>
        <div className="scratch-action-grid">
          <button type="button" disabled={busy || !projectRoot} onClick={() => onCreateProject(projectName)}>Create</button>
          <button type="button" disabled={busy || !projectRoot} onClick={onOpenProject}>Open</button>
        </div>
      </div>
      {project ? (
        <div className="form-stack project-asset-controls">
          <label><span>New asset</span><input value={assetName} onChange={(event) => setAssetName(event.target.value)} /></label>
          <label><span>Asset type</span><select value={assetType} onChange={(event) => setAssetType(event.target.value as ProjectAssetEntry['asset_type'])}>
            <option value="workflow_blueprint">Workflow</option>
            <option value="function_blueprint">Function</option>
            <option value="blueprint_interface">Interface</option>
          </select></label>
          <button type="button" disabled={busy || !assetName} onClick={() => onCreateAsset(assetName, assetType)}>Create asset</button>
        </div>
      ) : null}
      <div className="project-tree" role="tree" aria-label="Blueprint assets">
        {assets.length === 0 ? (
          <div className="studio-inline-empty">No project assets.</div>
        ) : assets.map((asset) => {
          const Icon = asset.asset_type === 'function_blueprint' ? FunctionSquare
            : asset.asset_type === 'blueprint_interface' ? Share2 : FileCode2;
          return (
            <button
              type="button"
              className={state.activeAssetId === asset.asset_id ? 'project-tree-row active' : 'project-tree-row'}
              key={asset.asset_id}
              role="treeitem"
              aria-selected={state.activeAssetId === asset.asset_id}
              onClick={() => onOpenAsset(asset)}
            >
              <Icon size={14} />
              <div><strong>{asset.display_name}</strong><span>r{asset.revision} {asset.asset_type.replaceAll('_', ' ')}</span></div>
            </button>
          );
        })}
      </div>
      {!project ? (
        <div className="studio-notice">
          <GitFork size={14} />
          <strong>Scratch compatibility remains available</strong>
          <span>Project assets, journal history and recovery become active after opening a project.</span>
        </div>
      ) : null}
    </div>
  );
}
