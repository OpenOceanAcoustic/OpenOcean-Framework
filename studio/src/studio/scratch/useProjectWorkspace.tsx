import { useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { createProject, getProjectHistory, listProjectAssets, openProject, type ProjectResponse } from '../../api/client';
import type { Dispatch } from 'react';
import type { StudioAction } from '../studioState';
interface Dependencies {
    dispatch: import("/mnt/repo/ly/OOA_Framework/OpenOcean-Framework/studio/node_modules/@types/react/index").Dispatch<import("../../studio/studioState").StudioAction>;
    appendLog: (message: string) => void;
    appendError: (error: unknown) => void;
}
export function useProjectWorkspace({ dispatch, appendLog, appendError }: Dependencies) {
    const [projectRoot, setProjectRoot] = useState('E:/phD_sysu/Framework/OpenOceanProjects/OpenOceanProject');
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
        mutationFn: () => openProject(projectRoot),
        onSuccess: (response) => {
            setProject(response.project);
            dispatch({ type: 'workspace/set-mode', mode: 'project' });
            appendLog(`project opened ${response.project.name}`);
        },
        onError: appendError,
    });
    return { projectRoot, setProjectRoot, project, setProject, projectAssetsQuery, projectHistoryQuery, createProjectMutation, openProjectMutation };
}
