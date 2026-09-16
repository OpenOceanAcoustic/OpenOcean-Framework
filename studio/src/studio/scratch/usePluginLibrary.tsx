import { useEffect, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { installPlugin, listPlugins, listNodeTemplates, uploadPlugin } from '../../api/client';
interface Dependencies {
    appendLog: (message: string) => void;
    appendError: (error: unknown) => void;
}
export function usePluginLibrary({ appendLog, appendError }: Dependencies) {
    const [apkgPath, setApkgPath] = useState('');
    const [selectedPluginId, setSelectedPluginId] = useState('');
    const [selectedPluginVersion, setSelectedPluginVersion] = useState('');
    const pluginsQuery = useQuery({
        queryKey: ['plugins'],
        queryFn: ({ signal }) => listPlugins(signal),
        refetchInterval: 8000,
    });
    const nodeTemplatesQuery = useQuery({
        queryKey: ['blueprint-node-templates', pluginsQuery.data?.packages.map(p => [p.install_root, p.plugin_id, p.plugin_version, p.package_digest, p.generation]).sort((a, b) => JSON.stringify(a).localeCompare(JSON.stringify(b)))],
        enabled: pluginsQuery.isSuccess,
        staleTime: Infinity,
        queryFn: ({ signal }) => listNodeTemplates(signal),
    });
    const selectedPlugin = pluginsQuery.data?.packages.find((item) => item.plugin_id === selectedPluginId && item.plugin_version === selectedPluginVersion) ?? pluginsQuery.data?.packages[0];
    useEffect(() => {
        if (!selectedPlugin)
            return;
        if (selectedPlugin.plugin_id === selectedPluginId && selectedPlugin.plugin_version === selectedPluginVersion)
            return;
        setSelectedPluginId(selectedPlugin.plugin_id);
        setSelectedPluginVersion(selectedPlugin.plugin_version);
    }, [selectedPlugin, selectedPluginId, selectedPluginVersion]);
    const installMutation = useMutation({
        mutationFn: () => installPlugin(apkgPath),
        onSuccess: async (installed) => {
            appendLog(`installed ${installed.plugin_id}@${installed.plugin_version}`);
            setSelectedPluginId(installed.plugin_id);
            setSelectedPluginVersion(installed.plugin_version);
            await pluginsQuery.refetch();
        },
        onError: appendError,
    });
    const uploadMutation = useMutation({
        mutationFn: (files: FileList) => uploadPlugin(files),
        onSuccess: async (installed) => {
            appendLog(`uploaded ${installed.plugin_id}@${installed.plugin_version}`);
            setSelectedPluginId(installed.plugin_id);
            setSelectedPluginVersion(installed.plugin_version);
            await pluginsQuery.refetch();
        },
        onError: appendError,
    });
    return { apkgPath, setApkgPath, selectedPluginId, setSelectedPluginId, selectedPluginVersion, setSelectedPluginVersion, pluginsQuery, nodeTemplatesQuery, selectedPlugin, installMutation, uploadMutation };
}
