import { useState } from 'react';
import { useMutation } from '@tanstack/react-query';
import type { Node } from '@xyflow/react';
import { buildCompositePackage, deriveCompositePackage, inspectCompositePackage, getCompositeDependencyGraph, type CompositeDependencyGraph, type CompositePackageInspection, type ProjectAssetEntry, type ProjectAssetListResponse, type ProjectResponse, type BlueprintNodeTemplate } from '../../api/client';
import type { PluginNodeData } from '../../components/PluginNode';
import type { CompositeBuildDraft } from '../project/CompositePackagePanel';
import type { CompositePublishDraft } from '../project/CompositePublishPanel';
import type { CompositeLocation } from '../project/CompositeExplorer';
import type { RequestScope } from './requestScope';
interface Dependencies {
    project: ProjectResponse['project'] | null;
    getNodes: () => Node[];
    nodeTemplates: BlueprintNodeTemplate[] | undefined;
    refetchAssets: () => Promise<{
        data?: ProjectAssetListResponse;
    }>;
    refreshHistory: () => Promise<unknown>;
    openProjectAsset: (asset: ProjectAssetEntry) => Promise<void>;
    navigationRequests: RequestScope;
    appendLog: (message: string) => void;
    appendError: (error: unknown) => void;
}
export function useCompositePackages({ project, getNodes, nodeTemplates, refetchAssets, refreshHistory, openProjectAsset, navigationRequests, appendLog, appendError }: Dependencies) {
    const [compositeView, setCompositeView] = useState<{
        inspection: CompositePackageInspection;
        dependencyGraph: CompositeDependencyGraph;
    } | null>(null);
    const [compositeLocation, setCompositeLocation] = useState<CompositeLocation>();
    const [compositePublishAsset, setCompositePublishAsset] = useState<ProjectAssetEntry | null>(null);
    const deriveCompositeMutation = useMutation({
        mutationFn: (inspection: CompositePackageInspection) => {
            if (!project)
                throw new Error('请先创建或打开项目');
            if (!compositeView)
                throw new Error('没有选中的复合蓝图包');
            return deriveCompositePackage(project.project_id, inspection.plugin_id, inspection.plugin_version);
        },
        onSuccess: async (response) => {
            const rootAssetId = String(response.derivation.root_asset_id ?? '');
            const refreshed = await refetchAssets();
            await refreshHistory();
            const rootAsset = refreshed.data?.assets.find((asset) => asset.asset_id === rootAssetId);
            if (!rootAsset)
                throw new Error(`派生已保存，但项目未返回根资产 ${rootAssetId}，请刷新项目资产。`);
            appendLog(`composite derived ${rootAssetId}`);
            setCompositeView(null);
            await openProjectAsset(rootAsset);
        },
        onError: appendError,
    });
    const buildCompositeMutation = useMutation({
        mutationFn: ({ inspection, draft }: {
            inspection: CompositePackageInspection;
            draft: CompositeBuildDraft;
        }) => {
            if (!project)
                throw new Error('请先创建或打开项目');
            if (!compositeView)
                throw new Error('没有选中的复合蓝图包');
            return buildCompositePackage(project.project_id, {
                source_plugin_id: inspection.plugin_id,
                source_plugin_version: inspection.plugin_version,
                plugin_id: draft.pluginId,
                plugin_version: draft.pluginVersion,
                display_name: draft.displayName,
                output_path: draft.outputPath,
                bundle_dependencies: draft.bundleDependencies,
            });
        },
        onSuccess: (response) => {
            appendLog(`composite built ${String(response.build.package_path ?? '')}`);
        },
        onError: appendError,
    });
    const publishCompositeMutation = useMutation({
        mutationFn: (draft: CompositePublishDraft) => {
            if (!project || !compositePublishAsset) {
                throw new Error('请选择项目中的工作流或函数资产');
            }
            return buildCompositePackage(project.project_id, {
                project_root_asset_id: compositePublishAsset.asset_id,
                plugin_id: draft.pluginId,
                plugin_version: draft.pluginVersion,
                display_name: draft.displayName,
                output_path: draft.outputPath,
                bundle_dependencies: draft.bundleDependencies,
                public_bindings: draft.publicBindings,
            });
        },
        onSuccess: (response) => {
            appendLog(`composite published ${String(response.build.package_path ?? '')}`);
            setCompositePublishAsset(null);
        },
        onError: appendError,
    });
    async function inspectCompositeNode(nodeId: string) {
        const isCurrent = navigationRequests.next();
        const node = getNodes().find((item) => item.id === nodeId);
        const data = node?.data as unknown as Partial<PluginNodeData> | undefined;
        const currentTemplate = nodeTemplates?.find((item) => item.plugin_id === data?.pluginId
            && item.plugin_version === data?.pluginVersion
            && item.manifest_node_id === data?.manifestNodeId);
        if (!data?.pluginId || !data.pluginVersion) {
            return;
        }
        try {
            const [inspection, dependencyGraph] = await Promise.all([
                inspectCompositePackage(data.pluginId, data.pluginVersion),
                getCompositeDependencyGraph(data.pluginId, data.pluginVersion),
            ]);
            if (!isCurrent())
                return;
            setCompositeLocation(undefined);
            setCompositeView({
                inspection: inspection.inspection,
                dependencyGraph: dependencyGraph.dependency_graph,
            });
            setCompositePublishAsset(null);
            appendLog(`composite opened ${data.pluginId}@${data.pluginVersion}`);
        }
        catch (error) {
            if (data.packageExecutionKind === 'blueprint_program'
                || currentTemplate?.package_execution_kind === 'blueprint_program') {
                appendError(error);
            }
        }
    }
    return { compositeView, compositeLocation, compositePublishAsset, deriveCompositeMutation, buildCompositeMutation, publishCompositeMutation, inspectCompositeNode, setCompositeView, setCompositeLocation, setCompositePublishAsset };
}
