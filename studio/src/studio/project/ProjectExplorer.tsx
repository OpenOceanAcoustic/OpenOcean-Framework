import { useState } from 'react';
import { FileCode2, FunctionSquare, GitFork, PackagePlus, Share2, Waves } from 'lucide-react';

import type { ProjectAssetEntry, ProjectResponse } from '../../api/client';
import { useStudio } from '../StudioContext';
import { FunctionContractEditor } from './FunctionContractEditor';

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
  onPublishAsset,
  onFunctionContractUpdated,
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
  onPublishAsset?: (asset: ProjectAssetEntry) => void;
  onFunctionContractUpdated?: () => Promise<void> | void;
}) {
  const { state } = useStudio();
  const [projectName, setProjectName] = useState('OpenOceanProject');
  const [assetName, setAssetName] = useState('MainWorkflow');
  const [assetType, setAssetType] = useState<ProjectAssetEntry['asset_type']>('workflow_blueprint');
  const activeAsset = assets.find((asset) => asset.asset_id === state.activeAssetId);
  return (
    <div className="project-explorer">
      <div className="project-summary">
        <Waves size={16} />
        <div>
          <strong>{project?.name ?? (state.workspaceMode === 'scratch' ? '临时工作区' : 'OpenOcean 项目')}</strong>
          <span>{project ? `${project.mode} · 日志序号 ${project.journal_sequence}` : '打开或创建可持久项目'}</span>
        </div>
      </div>
      <div className="form-stack project-open-controls">
        <label><span>项目目录</span><input value={projectRoot} onChange={(event) => onProjectRootChange(event.target.value)} /></label>
        <label><span>项目名称</span><input value={projectName} onChange={(event) => setProjectName(event.target.value)} /></label>
        <div className="scratch-action-grid">
          <button type="button" disabled={busy || !projectRoot} onClick={() => onCreateProject(projectName)}>创建项目</button>
          <button type="button" disabled={busy || !projectRoot} onClick={onOpenProject}>打开项目</button>
        </div>
      </div>
      {project ? (
        <div className="form-stack project-asset-controls">
          <label><span>新资产</span><input value={assetName} onChange={(event) => setAssetName(event.target.value)} /></label>
          <label><span>资产类型</span><select value={assetType} onChange={(event) => setAssetType(event.target.value as ProjectAssetEntry['asset_type'])}>
            <option value="workflow_blueprint">工作流</option>
            <option value="function_blueprint">函数</option>
            <option value="blueprint_interface">接口</option>
          </select></label>
          <button type="button" disabled={busy || !assetName} onClick={() => onCreateAsset(assetName, assetType)}>创建资产</button>
        </div>
      ) : null}
      <div className="project-tree" role="tree" aria-label="蓝图资产">
        {assets.length === 0 ? (
          <div className="studio-inline-empty">项目中尚无蓝图资产。</div>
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
      {project && activeAsset?.asset_type === 'function_blueprint' ? <FunctionContractEditor
        projectId={project.project_id} asset={activeAsset} disabled={busy}
        onUpdated={onFunctionContractUpdated ?? (() => {})} /> : null}
      {activeAsset && onPublishAsset ? <button
        type="button"
        className="project-publish-action"
        disabled={busy || activeAsset.asset_type === 'blueprint_interface'}
        onClick={() => onPublishAsset(activeAsset)}
      ><PackagePlus size={14} />发布当前资产为复合插件</button> : null}
      {!project ? (
        <div className="studio-notice">
          <GitFork size={14} />
          <strong>仍可使用临时工作区</strong>
          <span>打开项目后将启用资产、事务日志和恢复功能。</span>
        </div>
      ) : null}
    </div>
  );
}
