import { createProjectAsset, undoProject, redoProject, type ProjectAssetEntry } from '../../api/client';
import { useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { createProject, getProjectHistory, listProjectAssets, type ProjectResponse } from '../../api/client';
import type { Dispatch } from 'react';
import type { StudioAction } from '../studioState';
import { openWorkspaceProject, startupWorkspace } from './useStartupWorkspace';
interface Dependencies {
    refreshProjectAssetDocument: () => Promise<void>;
    dispatch: Dispatch<StudioAction>;
    appendLog: (message: string) => void;
    appendError: (error: unknown) => void;
}
export function useProjectWorkspace({ refreshProjectAssetDocument, dispatch, appendLog, appendError }: Dependencies) {
    const [projectRoot, setProjectRoot] = useState(startupWorkspace.projectRoot);
    const [project, setProject] = useState<ProjectResponse['project'] | null>(null);
    const projectAssetsQuery = useQuery({
        queryKey: ['project-assets', project?.project_id],
        queryFn: () => listProjectAssets(project!.project_id),
        enabled: Boolean(project?.project_id),
    });
    const projectHistoryQuery = useQuery({
        queryKey: ['project-history', project?.project_id],
        queryFn: () => getProjectHistory(project!.project_id),
        enabled: Boolean(project?.project_id),
    });
    const createProjectMutation = useMutation({
        mutationFn: (name: string) => createProject(projectRoot, name),
        onSuccess: (response) => {
            setProject(response.project);
            dispatch({ type: 'workspace/set-mode', mode: 'project' });
            appendLog(`project created ${response.project.name}`);
        },
        onError: appendError,
    });
    const openProjectMutation = useMutation({
        mutationFn: () => openWorkspaceProject(projectRoot),
        onSuccess: (response) => {
            setProject(response.project);
            dispatch({ type: 'workspace/set-mode', mode: 'project' });
            appendLog(`project opened ${response.project.name}`);
        },
        onError: appendError,
    });
    const createAssetMutation = useMutation({
        mutationFn: ({ name, type }: {
            name: string;
            type: ProjectAssetEntry['asset_type'];
        }) => {
            if (!project)
                throw new Error('open a project before creating assets');
            const request: {
                asset_type: ProjectAssetEntry['asset_type'];
                display_name: string;
                language?: import('../../api/client').BlueprintLanguageContract;
            } = {
                asset_type: type,
                display_name: name,
            };
            if (type === 'function_blueprint') {
                request.language = {
                    callable: { kind: 'procedure', signature_id: `studio.${name}`, version: 1, parameters: [] },
                    state_cells: [], interface_methods: [], interface_bindings: [],
                };
            }
            else if (type === 'blueprint_interface') {
                request.language = {
                    callable: { kind: 'none', signature_id: '', version: 1, parameters: [] },
                    state_cells: [], interface_bindings: [],
                    interface_methods: [{
                            method_id: 'execute', kind: 'function',
                            signature: { kind: 'procedure', signature_id: `studio.${name}.execute`, version: 1, parameters: [] },
                        }],
                };
            }
            return createProjectAsset(project.project_id, request);
        },
        onSuccess: async () => {
            appendLog('project asset created');
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
        },
        onError: appendError,
    });
    const undoMutation = useMutation({
        mutationFn: () => {
            if (!project)
                throw new Error('open a project before Undo');
            return undoProject(project.project_id);
        },
        onSuccess: async () => {
            await refreshProjectAssetDocument();
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
            appendLog('project transaction undone');
        },
        onError: appendError,
    });
    const redoMutation = useMutation({
        mutationFn: () => {
            if (!project)
                throw new Error('open a project before Redo');
            return redoProject(project.project_id);
        },
        onSuccess: async () => {
            await refreshProjectAssetDocument();
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
            appendLog('project transaction redone');
        },
        onError: appendError,
    });
    return { createAssetMutation, undoMutation, redoMutation, projectRoot, setProjectRoot, project, setProject, projectAssetsQuery, projectHistoryQuery, createProjectMutation, openProjectMutation };
}
