import { createHash } from 'node:crypto';
import { readFile, stat } from 'node:fs/promises';
import { expect, test, type Locator, type Page } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
const pluginDist = process.env.OPENOCEAN_RAYMODE_PLUGIN_DIST;
if (!workspace) throw new Error('PBE08_E2E_WORKSPACE is required');
if (!pluginDist) throw new Error('OPENOCEAN_RAYMODE_PLUGIN_DIST is required');

test('中文 Studio 拖入 Bellhop 声场计算和 SHD 写入器并导出真实 SHD', async ({ page }) => {
  test.setTimeout(120_000); // Includes editing the explicit model grid through the UI.
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await page.getByRole('button', { name: '节点库' }).click();

  await installArchive(page, `${pluginDist}/bellhop_compute.apkg`, 'openocean.bellhop.compute@0.2.0');
  await installArchive(page, `${pluginDist}/bellhop_shd_writer.apkg`, 'openocean.bellhop.shd_writer@0.2.0');

  const sessionId = `ui.oob.visual.${Date.now()}`;
  await page.getByLabel('会话').fill(sessionId);
  await page.getByRole('button', { name: '创建会话' }).click();
  await page.getByRole('button', { name: '输出' }).click();
  await expect(page.getByRole('region', { name: '输出' }).getByText(`session ready ${sessionId}`, { exact: false })).toBeVisible();

  await dragTemplate(page, 'Bellhop 声场计算', 'Bellhop.Compute', { x: 0.05, y: 0.12 });
  await dragTemplate(page, 'Bellhop SHD 写入器', 'Bellhop.ShdWriter', { x: 0.72, y: 0.12 });

  const oob = page.getByTestId('rf__node-Bellhop.Compute');
  const writer = page.getByTestId('rf__node-Bellhop.ShdWriter');
  await expect(oob).toBeVisible();
  await expect(writer).toBeVisible();
  await expect(oob.getByText('Bellhop 声场计算', { exact: true })).toBeVisible();
  await expect(oob).toContainText('openocean.bellhop.compute@0.2.0');

  await oob.click({ position: { x: 12, y: 12 }, force: true });
  const aliasInput = page.getByPlaceholder('Bellhop 声场计算');
  await aliasInput.fill('50Hz RayMode 实例');
  await aliasInput.press('Tab');
  await expect(oob.getByText('50Hz RayMode 实例', { exact: true })).toBeVisible();

  await expect(oob.locator('[data-handleid^="input::"]')).toHaveCount(23);
  await expect(oob.locator('[data-handleid="input::freq"]')).toBeVisible();
  await expect(oob.getByText('计算区域', { exact: true })).toBeVisible();
  await expect(oob.locator('[data-handleid="input::Box.r"]')).toBeVisible();
  await oob.getByText('高级参数', { exact: true }).click();
  await expect(oob.locator('[data-handleid="input::SSP"]')).toBeVisible();
  await expect(oob.locator('[data-handleid="input::RunType"]')).toBeVisible();
  await expect(oob.locator('[data-handleid="output::pressure_field"]')).toBeVisible();
  await expect(writer.locator('[data-handleid="input::field"]')).toBeVisible();
  await editField(page, oob, 'Bellhop.Compute', 'NumThreads', '1');
  await editField(page, oob, 'Bellhop.Compute', 'freq', '50');
  for (const [field, value] of Object.entries({
    'RecvDepth.Start': '100', 'RecvDepth.End': '2000', 'RecvDepth.NRz': '5',
    'RecvRange.Start': '100', 'RecvRange.End': '3000', 'RecvRange.NRr': '7',
    'Angles.NumRays': '31', 'Box.r': '4000', deltas: '100',
  })) await editField(page, oob, 'Bellhop.Compute', field, value);
  await editField(page, writer, 'Bellhop.ShdWriter', 'field_kind', 'pressure');
  await editField(page, writer, 'Bellhop.ShdWriter', 'title', 'OpenOcean RayMode 演示');
  await editField(page, writer, 'Bellhop.ShdWriter', 'plot_type', 'rectilinear');
  await editField(page, writer, 'Bellhop.ShdWriter', 'attenuation', '0');
  const exported = `${workspace}/absolute-exports/oob-output.shd`.replaceAll('\\', '/');
  await editField(page, writer, 'Bellhop.ShdWriter', 'output_path', exported);

  await connect(page, oob.locator('[data-handleid="output::pressure_field"]'), writer.locator('[data-handleid="input::field"]'));
  await expect(page.locator('.react-flow__edge')).toHaveCount(1);
  await writer.click({ position: { x: 12, y: 12 }, force: true });
  await page.getByRole('button', { name: '连接兼容字段' }).click();
  await expect(page.locator('.react-flow__edge')).toHaveCount(9);

  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  await expect(page.getByRole('region', { name: '输出' }).getByText('validate ok', { exact: false })).toBeVisible();
  await page.getByRole('button', { name: '运行', exact: true }).click();
  const run = await waitForTerminalRun(page, sessionId);
  expect(run.lifecycle).toBe('completed');

  await expect(page.getByRole('region', { name: '输出' })
    .getByText('Bellhop calculation completed; pressure field published', { exact: false })).toBeVisible();

  await expect.poll(async () => (await stat(exported)).size, { timeout: 10_000 }).toBeGreaterThan(0);
  const bytes = await readFile(exported);
  const digest = createHash('sha256').update(bytes).digest('hex');
  expect(bytes.length).toBeGreaterThan(1024);
  expect(digest).toMatch(/^[0-9a-f]{64}$/);

  const snapshotResponse = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/snapshot`);
  expect(snapshotResponse.ok(), await snapshotResponse.text()).toBeTruthy();
  const snapshot = await snapshotResponse.json();
  const snapshotText = JSON.stringify(snapshot);
  expect(snapshotText).toContain('openocean.bellhop.compute');
  expect(snapshotText).toContain('openocean.bellhop.shd_writer');
  expect(snapshotText).toContain('pressure_field');
  expect(snapshotText).toContain(exported);
  expect(snapshotText).toContain(digest);
  const resources = await page.request.get('/api/ops/resources');
  expect(resources.ok(), await resources.text()).toBeTruthy();
  expect((await resources.json()).quiescent).toBe(true);
  await expect(page.getByTestId('rf__node-Bellhop2D')).toHaveCount(0);

  const report = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/report`);
  expect(report.ok(), await report.text()).toBeTruthy();

  const firstEdge = page.locator('.react-flow__edge').first();
  await firstEdge.click({ force: true });
  await page.keyboard.press('Delete');
  await expect(page.locator('.react-flow__edge')).toHaveCount(8);
  await expect.poll(async () => {
    const response = await page.request.get(`/api/sessions/${encodeURIComponent(sessionId)}/blueprint`);
    if (!response.ok()) return -1;
    return (await response.json()).blueprint_document_json.graph.edges.length;
  }).toBe(1);

  const deleteWriter = writer.getByRole('button', { name: '删除节点 Bellhop SHD 写入器' });
  await expect(deleteWriter).toBeEnabled();
  page.once('dialog', (dialog) => dialog.accept());
  await deleteWriter.click();
  await expect(writer).toHaveCount(0);
  await expect(page.locator('.react-flow__edge')).toHaveCount(0);

  const documentResponse = await page.request.get(`/api/sessions/${encodeURIComponent(sessionId)}/blueprint`);
  expect(documentResponse.ok(), await documentResponse.text()).toBeTruthy();
  const document = (await documentResponse.json()).blueprint_document_json;
  expect(document.graph.nodes.find((node: { id: string }) => node.id === 'Bellhop.Compute')
    ?.metadata?.ui?.instance_alias).toBe('50Hz RayMode 实例');
  expect(document.graph.nodes.some((node: { id: string }) => node.id === 'Bellhop.ShdWriter')).toBe(false);
  expect(document.graph.edges.some((edge: { from_node_id: string; to_node_id: string }) =>
    edge.from_node_id === 'Bellhop.ShdWriter' || edge.to_node_id === 'Bellhop.ShdWriter')).toBe(false);
  expect(document.node_payloads['Bellhop.ShdWriter']).toBeUndefined();
});

async function installArchive(page: Page, archive: string, identity: string) {
  const separator = identity.lastIndexOf('@');
  const pluginId = identity.slice(0, separator);
  const pluginVersion = identity.slice(separator + 1);
  const installed = await page.request.get('/api/plugins');
  expect(installed.ok(), await installed.text()).toBeTruthy();
  const packages = (await installed.json()).packages as Array<{
    plugin_id: string;
    plugin_version: string;
  }>;
  if (packages.some((item) => item.plugin_id === pluginId && item.plugin_version === pluginVersion)) return;
  await page.getByRole('textbox', { name: '.apkg 路径', exact: true }).fill(archive);
  await page.getByRole('button', { name: '安装', exact: true }).click();
  await page.getByRole('button', { name: '输出' }).click();
  await expect(page.getByRole('region', { name: '输出' }).getByText(`installed ${identity}`, { exact: false })).toBeVisible();
}

async function dragTemplate(page: Page, name: string, nodeId: string, position: { x: number; y: number }) {
  const escapedName = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const source = page.getByRole('button', {
    name: new RegExp(`^${escapedName}(?:\\s|$)`),
  });
  const canvas = page.locator('.react-flow').first();
  await expect(source).toBeVisible();
  await source.dragTo(canvas, {
    targetPosition: {
      x: Math.round((await canvas.boundingBox())!.width * position.x),
      y: Math.round((await canvas.boundingBox())!.height * position.y),
    },
  });
  await expect(page.getByTestId(`rf__node-${nodeId}`)).toBeVisible();
}

async function editField(page: Page, node: Locator, nodeId: string, field: string, value: string) {
  const row = node.locator(`[data-handleid="input::${field}"]`).locator('..');
  const collapsed = row.locator('xpath=ancestor::details[not(@open)]');
  while (await collapsed.count()) {
    await collapsed.first().locator(':scope > summary').click();
  }
  const select = row.locator('select');
  if (await select.count()) {
    await select.selectOption(value);
  } else {
    const input = row.locator('input');
    await input.fill(value);
    await input.press('Tab');
  }
  await page.getByRole('button', { name: '输出' }).click();
  await expect(page.getByRole('region', { name: '输出' })
    .getByText(`field updated ${nodeId}.${field}`, { exact: false })).toBeVisible();
}

async function connect(page: Page, source: Locator, target: Locator) {
  await expect(source).toBeVisible();
  await expect(target).toBeVisible();
  const from = await source.boundingBox();
  const to = await target.boundingBox();
  if (!from || !to) throw new Error('socket handle has no pointer geometry');
  await page.mouse.move(from.x + from.width / 2, from.y + from.height / 2);
  await page.mouse.down();
  await page.mouse.move(to.x + to.width / 2, to.y + to.height / 2, { steps: 12 });
  await page.mouse.up();
}

async function waitForTerminalRun(page: Page, sessionId: string) {
  await expect.poll(async () => {
    const response = await page.request.get('/api/ops/runs');
    if (!response.ok()) return '';
    const payload = await response.json();
    return payload.runs?.find((item: { session_id: string }) => item.session_id === sessionId)?.lifecycle ?? '';
  }, { timeout: 60_000 }).toMatch(/completed|failed|canceled|cancelled/);
  const response = await page.request.get('/api/ops/runs');
  const payload = await response.json();
  return payload.runs.find((item: { session_id: string }) => item.session_id === sessionId) as {
    run_id: string;
    lifecycle: string;
  };
}
