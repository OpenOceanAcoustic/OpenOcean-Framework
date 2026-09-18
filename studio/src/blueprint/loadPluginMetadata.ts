import { getPluginEditorDescription, inspectPlugin, type OpenOceanGraph, type PluginInspectResponse } from '../api/client';
import { pluginKey } from './schemaInterpreter';

const builtInPluginIds = new Set(['openocean.builtin', 'openocean.flow', 'openocean.language']);

export async function loadGraphPluginMetadata(
  graph: OpenOceanGraph,
  known: Record<string, PluginInspectResponse>,
  signal?: AbortSignal,
): Promise<Record<string, PluginInspectResponse>> {
  const missing = new Map<string, { id: string; version: string }>();
  for (const node of graph.nodes ?? []) {
    if (!node.plugin_id || !node.plugin_version || builtInPluginIds.has(node.plugin_id)
        || node.manifest_node_id?.startsWith('Builtin.')) continue;
    const key = pluginKey(node.plugin_id, node.plugin_version);
    if (!known[key]) missing.set(key, { id: node.plugin_id, version: node.plugin_version });
  }
  const loaded = await Promise.all([...missing].map(async ([key, ref]) => {
    let metadata: PluginInspectResponse;
    try {
      metadata = await getPluginEditorDescription(ref.id, ref.version, signal);
    } catch (failure) {
      if (signal?.aborted) throw failure;
      metadata = await inspectPlugin(ref.id, ref.version, signal);
    }
    if (metadata.plugin_id !== ref.id || metadata.plugin_version !== ref.version) {
      throw new Error(`插件元数据与锁定引用不一致：${key}`);
    }
    return [key, metadata] as const;
  }));
  return { ...known, ...Object.fromEntries(loaded) };
}
