import { expect, test } from '@playwright/test';

// Browser interaction gate with explicit HTTP contract fixtures. Real AppHost /
// installed SDK consumer certification remains a separate Distribution gate.
test('browses locked nested graphs read-only and returns to the authoring canvas', async ({ page }) => {
  await page.setViewportSize({ width: 1600, height: 1000 });
  const mutations: string[] = [];
  const inspection = (id: string, child?: string) => {
    const node = child
      ? { id: `call-${child}`, plugin_id: child, plugin_version: '1.0.0', display_name: `调用 ${child}` }
      : { id: 'leaf', manifest_node_id: 'Terminal.Result', plugin_id: 'terminal',
          plugin_version: '1.0.0', display_name: '叶节点' };
    return ({
    plugin_id: id, plugin_version: '1.0.0', package_digest: `digest-${id}`,
    root_asset_id: `asset-${id}`, root_content_digest: 'content', root_execution_digest: 'execution',
    max_call_depth: 64, dependencies: [], public_bindings: [],
    assets: [{ asset_id: `asset-${id}`, asset_path: `${id}.oobp.json`, asset_type: 'workflow_blueprint',
      content_digest: 'content', execution_digest: 'execution' }],
    asset_documents: { [`asset-${id}`]: { asset_id: `asset-${id}`, display_name: `内部 ${id}`,
      document: { format: 'openocean.blueprint_document', format_version: 1, revision: 1,
        content_digest: 'content', node_payloads: {}, parameters: {},
        graph: { id, nodes: [node], edges: [] } } } },
    });
  };
  const a = inspection('a', 'b');
  const b = inspection('b', 'c');
  const c = inspection('c');
  const packages = { a, b, c };
  const dependencies = (id: string, child?: string) => ({ root: `${id}@1.0.0`,
    nodes: [id, ...(child ? [child] : []), ...(id === 'c' ? ['terminal'] : [])].map((plugin) => ({ plugin_id: plugin, plugin_version: '1.0.0',
      package_digest: `digest-${plugin}`, interface_hash: '', composite: plugin !== 'terminal',
      dependencies: plugin === id ? [child ?? (id === 'c' ? 'terminal' : '')].filter(Boolean).map((entry) => `${entry}@1.0.0`) : [] })) });
  const sampleGraph = { id: 'parent', nodes: [{ id: 'root-call', plugin_id: 'a', plugin_version: '1.0.0', display_name: '外层调用' }], edges: [] };
  await page.route((url) => url.pathname.startsWith('/api/'), async (route) => {
    const request = route.request();
    const path = new URL(request.url()).pathname;
    if (request.method() !== 'GET') mutations.push(path);
    let response: unknown = { ok: true, session_id: 'fixture', graph_revision: 1, lifecycle: 'editing', active_run_id: '' };
    if (path === '/api/contract') response = { service_name: 'fixture', contract_version: 'v1', endpoints: [], lifecycle_states: [], run_controls: [] };
    else if (path === '/api/plugins') response = { ok: true, package_count: 1, packages: [{ plugin_id: 'a', plugin_version: '1.0.0', package_digest: 'digest-a' }] };
    else if (path.endsWith('/node-templates')) response = { ok: true, templates: [], template_count: 0 };
    else if (path.endsWith('/inspect') || path.endsWith('/editor')) {
      const [, , , pluginId, pluginVersion] = path.split('/');
      response = { ok: true, plugin_id: pluginId, plugin_version: pluginVersion,
        manifest_json: { nodes: [] }, package_json: {}, interfaces: [] };
    }
    else if (path.endsWith('/blueprint')) response = { ok: true, session_id: decodeURIComponent(path.split('/')[3]), graph_revision: 1, graph: sampleGraph,
      blueprint_document: { format: 'openocean.blueprint_document', format_version: 1, revision: 1, content_digest: '', graph: sampleGraph, node_payloads: {}, parameters: {} } };
    else if (path.endsWith('/composite')) {
      const id = path.split('/')[3] as keyof typeof packages;
      response = { ok: true, inspection: packages[id] };
    } else if (path.endsWith('/dependencies')) {
      const id = path.split('/')[3];
      response = { ok: true, dependency_graph: dependencies(id, id === 'a' ? 'b' : id === 'b' ? 'c' : undefined) };
    }
    await route.fulfill({ json: response });
  });
  await page.goto('/');
  await page.getByRole('button', { name: '节点库', exact: true }).click();
  await page.getByRole('button', { name: '加载示例', exact: true }).click();
  await page.locator('.react-flow__node[data-id="root-call"]').dblclick();
  const explorer = page.getByRole('region', { name: '已安装复合蓝图浏览器' });
  await expect(explorer).toBeVisible();
  const before = mutations.length;
  await explorer.locator('.react-flow__node[data-id="call-b"] .plugin-node-header strong').dblclick();
  await expect(explorer.getByRole('button', { name: 'b@1.0.0 / asset-b' })).toBeVisible();
  await explorer.locator('.react-flow__controls-fitview').click();
  await expect(explorer.locator('.react-flow__node[data-id="call-c"]')).toBeVisible();
  await explorer.locator('.react-flow__node[data-id="call-c"] .plugin-node-header strong').dblclick();
  await expect(explorer.getByRole('button', { name: 'c@1.0.0 / asset-c' })).toBeVisible();
  const leaf = explorer.locator('.react-flow__node[data-id="leaf"]');
  await explorer.locator('.react-flow__controls-fitview').click();
  await expect(leaf).toBeVisible();
  await leaf.click();
  await page.keyboard.press('Delete');
  await expect(leaf).toBeVisible();
  expect(mutations).toHaveLength(before);
  await explorer.getByRole('button', { name: 'a@1.0.0 / asset-a' }).click();
  await expect(explorer.locator('.react-flow__node[data-id="call-b"]')).toBeVisible();
  await explorer.getByRole('button', { name: '返回项目画布' }).click();
  await expect(page.locator('.react-flow__node[data-id="root-call"]')).toBeVisible();
});
