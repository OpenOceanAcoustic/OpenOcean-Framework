import { randomUUID } from 'node:crypto';
import { expect, test, type Page } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
const coreChain = process.env.OPENOCEAN_CORE_CHAIN_APKG;
if (!workspace || !coreChain) throw new Error('Use OPENOCEAN_E2E_FIXTURE=core-chain with the real E2E runner');
const prefix = 'openocean.e2e.nested';
const cId = `${prefix}.c`;
const bId = `${prefix}.b`;
const aId = `${prefix}.a`;

test.setTimeout(180_000);
test.use({ actionTimeout: 10_000 });

test('real Service preserves nested package identities through browsing, derivation and explicit parent updates', async ({ page }) => {
  await page.setViewportSize({ width: 1680, height: 1050 });
  const fixtures = await seedPackages(page);
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await page.getByRole('button', { name: '项目资源', exact: true }).first().click();
  await page.getByLabel('项目目录').fill(`${workspace}/projects/editable`);
  await page.getByLabel('项目名称').fill('NestedEdits');
  const projectResponse = page.waitForResponse((r) => r.url().endsWith('/api/projects') && r.request().method() === 'POST');
  await page.getByRole('button', { name: '创建项目', exact: true }).click();
  const project = (await (await projectResponse).json()).project;
  expect(project.project_id).toBeTruthy();

  await newSession(page, 'browse');
  await drop(page, 'Nested A', 'Composite.Run');
  await openComposite(page, 'Nested A', aId);
  await openComposite(page, 'Nested B', bId);
  await openComposite(page, 'Nested C', cId);
  const crumbs = page.getByRole('navigation', { name: '复合蓝图层级' });
  await expect(crumbs.getByRole('button')).toHaveCount(4);
  await expect(page.getByTestId('rf__node-Example.CoreChain.Sum')).toBeVisible();
  await expect(page.locator('.composite-view-label').filter({ hasText: '只读' })).toBeVisible();
  await page.keyboard.press('Delete');
  await expect(page.getByTestId('rf__node-Example.CoreChain.Sum')).toBeVisible();
  const original = await inspect(page, cId, '1.0.0');
  await page.getByRole('button', { name: '派生到当前项目', exact: true }).click();
  await expect(page.getByRole('complementary', { name: '复合蓝图包' })).toHaveCount(0);
  await expect(output(page)).toContainText('composite derived');
  await expect(page.getByLabel('会话', { exact: true })).toHaveValue(new RegExp(`^studio\\.${fixtures.cAsset}\\.`));
  const derivedSession = await page.getByLabel('会话', { exact: true }).inputValue();
  const sum = page.getByTestId('rf__node-Example.CoreChain.Sum');
  await page.locator('.react-flow__controls-fitview').click();
  await sum.locator('.node-title-line > strong').click();
  await editField(page, sum, 'lhs', '41');
  await editField(page, sum, 'rhs', '1');
  const saved = await api(page, 'GET', `/projects/${project.project_id}/assets/${fixtures.cAsset}`);
  expect(saved.asset.document.node_payloads['Example.CoreChain.Sum']).toMatchObject({ lhs: 41, rhs: 1 });
  expect((await inspect(page, cId, '1.0.0')).package_digest).toBe(original.package_digest);
  expect((await inspect(page, cId, '1.0.0')).asset_documents).toEqual(original.asset_documents);

  // Reopen the installed source to publish its explicitly derived working copy.
  await newSession(page, 'publish');
  await drop(page, 'Nested C', 'Composite.Run');
  await openComposite(page, 'Nested C', cId);
  const buildForm = page.getByRole('region', { name: '构建复合插件', exact: true });
  await buildForm.getByLabel('新插件 ID', { exact: true }).fill(cId);
  await buildForm.getByLabel('新插件版本', { exact: true }).fill('1.1.0');
  await buildForm.getByLabel('显示名称', { exact: true }).fill('Nested C revised');
  const buildResponse = page.waitForResponse((r) => r.url().includes('/composites/build') && r.request().method() === 'POST');
  await buildForm.getByRole('button', { name: '构建复合插件', exact: true }).click();
  const built = await buildResponse;
  expect(built.ok(), await built.text()).toBeTruthy();
  const revisedArchive = (await built.json()).build.package_path;
  await page.getByRole('button', { name: '关闭复合蓝图' }).click();
  await installViaUi(page, revisedArchive, cId, '1.1.0');
  const revised = await inspect(page, cId, '1.1.0');
  expect(revised.package_digest).not.toBe(original.package_digest);
  expect(revised.public_bindings).toEqual(original.public_bindings);
  expect(revised.asset_documents[fixtures.cAsset].document.node_payloads['Example.CoreChain.Sum']).toMatchObject({ lhs: 41, rhs: 1 });

  await newSession(page, 'parent');
  await drop(page, 'Nested B', 'Composite.Run');
  await openComposite(page, 'Nested B', bId);
  await page.getByRole('button', { name: '派生到当前项目', exact: true }).click();
  await expect(page.getByRole('complementary', { name: '复合蓝图包' })).toHaveCount(0);
  await expect(page.getByLabel('会话', { exact: true })).toHaveValue(new RegExp(`^studio\\.${fixtures.bAsset}\\.`));
  const parentSession = await page.getByLabel('会话', { exact: true }).inputValue();
  await page.locator('.react-flow__controls-fitview').click();
  await page.getByTestId('rf__node-Composite.Run').locator('.node-title-line > strong').click();
  const before = await api(page, 'GET', `/sessions/${parentSession}/graph`);
  expect(before.graph_json.edges.length).toBeGreaterThan(0);
  const refEndpoint = `/sessions/${parentSession}/graph/nodes/Composite.Run/plugin-reference`;
  const revisedTemplate = await template(page, cId, '1.1.0');
  const stale = await page.request.put(`/api${refEndpoint}`, { data: {
    template_id: revisedTemplate.node_template_id, expected_revision: before.graph_revision - 1,
  } });
  expect(stale.status(), await stale.text()).toBe(409);
  expect((await api(page, 'GET', `/sessions/${parentSession}/graph`)).graph_json).toEqual(before.graph_json);
  await page.getByLabel('目标插件版本').selectOption(revisedTemplate.node_template_id);
  const updateResponse = page.waitForResponse((r) => r.url().endsWith('/plugin-reference') && r.request().method() === 'PUT');
  await page.getByRole('button', { name: '更新此调用点', exact: true }).click();
  const update = await updateResponse;
  expect(update.ok(), await update.text()).toBeTruthy();
  const after = await api(page, 'GET', `/sessions/${parentSession}/graph`);
  expect(after.graph_revision).toBeGreaterThan(before.graph_revision);
  expect(after.graph_json.nodes.find((n: any) => n.id === 'Composite.Run').plugin_version).toBe('1.1.0');
  expect(after.graph_json.edges).toEqual(before.graph_json.edges);
  expect(after.graph_json.nodes.length).toBe(before.graph_json.nodes.length);
  expect((await inspect(page, bId, '1.0.0')).asset_documents[fixtures.bAsset]
    .document.graph.nodes.find((n: any) => n.id === 'Composite.Run').plugin_version).toBe('1.0.0');

  // The same plugin identity with a removed connected public output is incompatible.
  const incompatible = await publish(page, fixtures.projectId, fixtures.cAsset, cId, '2.0.0', 'Nested C incompatible', []);
  await installViaUi(page, incompatible, cId, '2.0.0');
  const incompatibleTemplate = await template(page, cId, '2.0.0');
  await page.getByLabel('目标插件版本').selectOption(incompatibleTemplate.node_template_id);
  const rejectedResponse = page.waitForResponse((r) => r.url().endsWith('/plugin-reference') && r.request().method() === 'PUT');
  await page.getByRole('button', { name: '更新此调用点', exact: true }).click();
  const rejected = await rejectedResponse;
  expect(rejected.ok()).toBeFalsy();
  expect(await rejected.text()).toContain('incompatible');
  expect((await api(page, 'GET', `/sessions/${parentSession}/graph`)).graph_json).toEqual(after.graph_json);
  await page.getByRole('button', { name: '输出', exact: true }).click();
  await expect(output(page)).toContainText('incompatible');

  // Run the originally locked A -> B -> C closure through the real native Runner.
  await newSession(page, 'run');
  await drop(page, 'Nested A', 'Composite.Run');
  const runSession = await page.getByLabel('会话', { exact: true }).inputValue();
  const validationResponse = page.waitForResponse((r) => r.url().endsWith(`/sessions/${runSession}/graph/validate`));
  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  const validation = await (await validationResponse).json();
  expect(validation.ok, JSON.stringify(validation)).toBeTruthy();
  const started = page.waitForResponse((r) => r.url().includes(`/sessions/${runSession}/runs`) && r.request().method() === 'POST');
  await page.getByRole('button', { name: '运行', exact: true }).click();
  const start = await started;
  expect(start.ok(), await start.text()).toBeTruthy();
  const runId = (await start.json()).run_id;
  await expect.poll(async () => (await api(page, 'GET', `/runs/${runId}`)).lifecycle,
    { timeout: 30_000 }).toMatch(/^(completed|completed_with_recovery|failed|cancelled)$/);
  const runResult = await api(page, 'GET', `/runs/${runId}`);
  const snapshotResponse = await api(page, 'GET', `/runs/${runId}/snapshot`);
  const snapshot = JSON.parse(snapshotResponse.content);
  const installedClosure = await Promise.all([aId, bId, cId].map((id) => inspect(page, id, '1.0.0')));
  await test.info().attach('real-nested-evidence.json', {
    body: Buffer.from(JSON.stringify({ projectId: project.project_id, derivedSession, parentSession,
      runId, originalDigest: original.package_digest, revisedDigest: revised.package_digest,
      parentBefore: before, parentAfter: after, installedClosure, runResult, snapshot }, null, 2)), contentType: 'application/json',
  });
  expect(runResult.lifecycle, JSON.stringify({ runResult, diagnostics: snapshot.diagnostics })).toBe('completed');
  for (const [index, dependency] of [bId, cId, 'openocean.example.core_chain'].entries()) {
    expect(installedClosure[index].dependencies).toEqual(expect.arrayContaining([
      expect.objectContaining({ plugin_id: dependency, version: '1.0.0',
        package_digest: expect.stringMatching(/^xxh256:/), interface_hash: expect.stringMatching(/^xxh256:/) }),
    ]));
  }
  for (const id of [aId, bId, cId, 'openocean.example.core_chain']) {
    expect(JSON.stringify(snapshot)).toContain(id);
  }
  const nativeRecord = snapshot.nodes.find((node: any) => node.manifest_node_id === 'Example.CoreChain.Sum');
  expect(nativeRecord).toMatchObject({ started: true, completed: true, failed: false,
    plugin_id: 'openocean.example.core_chain', attributes: {
      'language.asset_id': fixtures.cAsset, 'language.source_node_id': 'Example.CoreChain.Sum',
      'version_lock.plugin_version': '1.0.0', 'language.internal': 'true',
    } });
  expect(nativeRecord.attributes['language.frame_id']).toBeTruthy();
  expect(nativeRecord.attributes['language.parent_frame_id']).toBeTruthy();
  expect(nativeRecord.attributes['language.call_site_path']).toContain('/Composite.Run/Composite.Run/Composite.Run');
  expect(snapshot.attributes).toMatchObject({
    'language.callable_count': '3',
    'language.frame.count': '3',
    'language.dependency_closure.count': '4',
    'language.composite.Composite.Run.plugin_id': aId,
    'language.composite.Composite.Run.plugin_version': '1.0.0',
    'language.composite.Composite.Run.dependency.0.plugin_id': bId,
    'resource.final.quiescent': 'true', 'resource.final.active_runs': '0',
    'resource.final.active_worker_leases': '0', 'resource.final.shared_allocations': '0',
    'resource.final.shared_bytes': '0',
  });
});

test('real backend diagnostics remain visible and prevent a malformed control draft from starting', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await newSession(page, 'invalid-control');
  await page.getByLabel('执行模式').selectOption('hybrid_token');
  await drop(page, 'Branch', 'Flow.Branch');
  const session = await page.getByLabel('会话', { exact: true }).inputValue();
  const before = await api(page, 'GET', `/sessions/${session}/graph`);
  const validated = page.waitForResponse((r) => r.url().endsWith(`/sessions/${session}/graph/validate`));
  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  const response = await validated;
  expect(response.ok(), await response.text()).toBeTruthy();
  const diagnostics = await response.json();
  expect(diagnostics.ok).toBe(false);
  await page.getByRole('button', { name: '问题', exact: true }).click();
  await expect(page.locator('.problem-row').filter({ hasText: '编译器' }).first()).toBeVisible();
  const runPosts: string[] = [];
  page.on('request', (r) => {
    if (r.method() === 'POST' && r.url().endsWith(`/sessions/${session}/runs`)) runPosts.push(r.url());
  });
  const revalidated = page.waitForResponse((r) => r.url().endsWith(`/sessions/${session}/graph/validate`));
  await page.getByRole('button', { name: '运行', exact: true }).click();
  await revalidated;
  await page.getByRole('button', { name: '输出', exact: true }).click();
  await expect(output(page)).toContainText('后端蓝图校验未通过，运行未启动');
  expect(runPosts).toEqual([]);
  expect((await api(page, 'GET', `/sessions/${session}/graph`)).graph_json).toEqual(before.graph_json);
  await test.info().attach('native-compiler-diagnostics.json', {
    body: Buffer.from(JSON.stringify(diagnostics, null, 2)), contentType: 'application/json',
  });
});

async function api(page: Page, method: string, path: string, data?: unknown): Promise<any> {
  const response = await page.request.fetch(`/api${path}`, { method, data });
  expect(response.ok(), `${method} ${path}: ${await response.text()}`).toBeTruthy();
  return response.json();
}
async function template(page: Page, pluginId: string, version: string, nodeId?: string) {
  const response = await api(page, 'GET', '/blueprint/node-templates');
  const result = response.templates.find((t: any) => t.plugin_id === pluginId && t.plugin_version === version && (!nodeId || t.manifest_node_id === nodeId));
  expect(result, `installed template ${pluginId}@${version}`).toBeTruthy();
  expect(result.package_execution_kind).toBe(pluginId === 'openocean.example.core_chain' ? 'native_worker' : 'blueprint_program');
  return result;
}
async function inspect(page: Page, pluginId: string, version: string) {
  return (await api(page, 'GET', `/plugins/${pluginId}/${version}/composite`)).inspection;
}
async function publish(page: Page, projectId: string, assetId: string, pluginId: string,
  version: string, name: string, bindings: any[]) {
  const result = await api(page, 'POST', `/projects/${projectId}/composites/build`, {
    project_root_asset_id: assetId, plugin_id: pluginId, plugin_version: version,
    display_name: name, output_path: `composites/${pluginId}-${version}.apkg`,
    bundle_dependencies: true, public_bindings: bindings,
  });
  return result.build.package_path;
}
async function seedPackages(page: Page) {
  await api(page, 'POST', '/plugins/install', { apkg_path: coreChain });
  const project = (await api(page, 'POST', '/projects', { project_root: `${workspace}/projects/source`, name: 'NestedSource' })).project;
  const cAsset = randomUUID(); const bAsset = randomUUID(); const aAsset = randomUUID();
  let dependency = await template(page, 'openocean.example.core_chain', '1.0.0', 'Example.CoreChain.Sum');
  for (const [asset, pluginId, name] of [[cAsset, cId, 'Nested C'], [bAsset, bId, 'Nested B'], [aAsset, aId, 'Nested A']]) {
    const dependencyOutput = dependency.sockets.find((socket: any) =>
      socket.pin_id === 'output' && socket.socket_kind === 'data' && socket.field_path === 'result');
    if (pluginId === cId && !dependencyOutput) throw new Error('CoreChain output socket is missing');
    await api(page, 'POST', `/projects/${project.project_id}/assets`, {
      asset_id: asset, asset_type: pluginId === cId ? 'function_blueprint' : 'workflow_blueprint', display_name: name,
      ...(pluginId === cId ? { language: { callable: { kind: 'procedure', signature_id: 'e2e.nested.c', version: 1,
        parameters: [{ id: 'result', direction: 'output', schema_id: dependencyOutput.schema_id,
          type_id: dependencyOutput.type_id, required: false }] },
        state_cells: [], interface_methods: [], interface_bindings: [] } } : {}),
    });
    const session = `seed.${asset}`;
    await api(page, 'POST', '/sessions', { session_id: session });
    await api(page, 'PUT', `/sessions/${session}/asset-binding`, { project_id: project.project_id, asset_id: asset });
    const created = await api(page, 'POST', `/sessions/${session}/graph/nodes`, { template_id: dependency.node_template_id, position_x: 100, position_y: 100 });
    const nodeId = created.created_node_id;
    if (pluginId === cId) {
      for (const [field, value] of [['lhs', 20], ['rhs', 22]]) await api(page, 'PUT', `/sessions/${session}/graph/nodes/${nodeId}/fields`, { pin_id: 'input', field_path: field, value });
      const current = await api(page, 'GET', `/sessions/${session}/graph`);
      await api(page, 'PATCH', `/sessions/${session}/graph`, { expected_revision: current.graph_revision, operations: [
        { kind: 'remove_edge', edge_id: 'language.default-flow' },
        { kind: 'add_edge', edge: { id: 'sum.to.return', from_node_id: nodeId, from_pin_id: 'output',
          to_node_id: 'language.return', to_pin_id: 'result', kind: 'data' } },
        { kind: 'add_edge', edge: { id: 'entry.to.sum', from_node_id: 'language.entry', from_pin_id: 'out',
          to_node_id: nodeId, to_pin_id: 'in', kind: 'exec' } },
        { kind: 'add_edge', edge: { id: 'sum.to.exit', from_node_id: nodeId, from_pin_id: 'done',
          to_node_id: 'language.return', to_pin_id: 'in', kind: 'exec' } },
      ] });
    }
    if (pluginId === bId) await api(page, 'POST', `/sessions/${session}/graph/socket-sink`, {
      source_node_id: nodeId, source_pin_id: 'output', source_field: 'result', sink_kind: 'plot_preview',
    });
    const bindings = pluginId === cId ? [{
      public_pin_id: 'output', direction: 'output', kind: 'data',
      schema_id: dependency.sockets.find((s: any) => s.pin_id === 'output').schema_id,
      type_id: created.graph_json.nodes.find((n: any) => n.id === nodeId).outputs.find((p: any) => p.id === 'output').type_id,
      internal_asset_id: asset, internal_node_id: 'language.return', internal_pin_id: 'result', field_path: '',
    }] : [];
    const archive = await publish(page, project.project_id, asset, pluginId, '1.0.0', name, bindings);
    await api(page, 'POST', '/plugins/install', { apkg_path: archive });
    dependency = await template(page, pluginId, '1.0.0');
  }
  return { projectId: project.project_id, cAsset, bAsset, aAsset };
}
function output(page: Page) { return page.getByRole('region', { name: '输出', exact: true }); }
async function newSession(page: Page, label: string) {
  await page.getByRole('tab', { name: '临时蓝图', exact: true }).click();
  await page.getByRole('button', { name: '节点库', exact: true }).first().click();
  await page.getByLabel('会话', { exact: true }).fill(`ui.real.${label}.${Date.now()}`);
  await page.getByRole('button', { name: '创建会话', exact: true }).click();
  await page.getByRole('button', { name: '输出', exact: true }).click();
  await expect(output(page)).toContainText(`session ready ui.real.${label}`);
}
async function drop(page: Page, name: string, nodeId: string) {
  const source = page.getByRole('button', { name: new RegExp(`^${name}(?:\\s|$)`) }).first();
  const canvas = page.locator('.react-flow').first();
  const box = await canvas.boundingBox();
  if (!box) throw new Error('No rendered graph geometry');
  const session = await page.getByLabel('会话', { exact: true }).inputValue();
  const created = page.waitForResponse((r) => r.request().method() === 'POST' &&
    (r.url().endsWith(`/sessions/${session}/graph/nodes`) || r.url().endsWith(`/sessions/${session}/graph/flow-nodes`)));
  await source.dragTo(canvas, { targetPosition: { x: box.width * .3, y: box.height * .25 } });
  const response = await created;
  expect(response.ok(), await response.text()).toBeTruthy();
  await expect(page.getByTestId(`rf__node-${nodeId}`)).toBeVisible();
  await expect(page.getByTestId(`rf__node-${nodeId}`)).toContainText(name);
  await expect(output(page)).toContainText(`node created ${name}`);
  await page.locator('.react-flow__controls-fitview').click();
}
async function openComposite(page: Page, name: string, pluginId: string) {
  await page.locator('.node-title-line > strong').filter({ hasText: name }).dblclick();
  await expect(page.getByRole('navigation', { name: '复合蓝图层级' })
    .getByRole('button', { name: new RegExp(`${pluginId.replaceAll('.', '\\.')}@1.0.0`) })).toHaveAttribute('aria-current', 'page');
}
async function editField(page: Page, node: ReturnType<Page['locator']>, field: string, value: string) {
  const input = node.getByRole('spinbutton', { name: field });
  await input.fill(value); await input.press('Tab');
  await expect(output(page)).toContainText(`field updated Example.CoreChain.Sum.${field}`);
}
async function installViaUi(page: Page, path: string, pluginId: string, version: string) {
  await page.getByRole('button', { name: '节点库', exact: true }).first().click();
  await page.getByRole('textbox', { name: '.apkg 路径', exact: true }).fill(path);
  const installed = page.waitForResponse((r) => r.url().endsWith('/plugins/install') && r.request().method() === 'POST');
  await page.getByRole('button', { name: '安装', exact: true }).click();
  const response = await installed;
  expect(response.ok(), await response.text()).toBeTruthy();
  await expect(output(page)).toContainText(`installed ${pluginId}@${version}`);
}
