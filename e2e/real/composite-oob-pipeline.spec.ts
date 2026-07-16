import { stat } from 'node:fs/promises';
import { expect, test, type Locator, type Page } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
const pluginDist = process.env.OPENOCEAN_OOB_PLUGIN_DIST;
if (!workspace) throw new Error('PBE08_E2E_WORKSPACE is required');
if (!pluginDist) throw new Error('OPENOCEAN_OOB_PLUGIN_DIST is required');

test('Studio 发布 OOB 工作流为单个复合包并通过 CallFrame 运行', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await ensureArchiveInstalled(page, `${pluginDist}/oob_compute.apkg`, 'openocean.demo.oob', '1.4.0');
  await ensureArchiveInstalled(
    page,
    `${pluginDist}/oob_shd_writer.apkg`,
    'openocean.demo.oob_shd_writer',
    '1.2.0',
  );

  await page.getByRole('button', { name: '项目资源' }).first().click();
  const projectRoot = `${workspace}/projects/oob-composite`.replaceAll('\\', '/');
  await page.getByLabel('项目目录').fill(projectRoot);
  await page.getByLabel('项目名称').fill('OOBCompositeProject');
  await page.getByRole('button', { name: '创建项目' }).click();
  await expect(output(page).getByText('project created OOBCompositeProject', { exact: false })).toBeVisible();

  await page.getByLabel('新资产').fill('OOB Pipeline');
  await page.getByRole('button', { name: '创建资产' }).click();
  await expect(output(page).getByText('project asset created', { exact: false })).toBeVisible();
  await page.getByRole('treeitem', { name: /OOB Pipeline/ }).click();
  await expect(output(page).getByText('asset opened OOB Pipeline', { exact: false })).toBeVisible();

  await page.getByRole('button', { name: '节点库' }).first().click();
  await dragTemplate(page, 'OOB 计算', 'OOB.Run', { x: 0.08, y: 0.14 });
  await dragTemplate(page, 'OOB SHD 写入器', 'OOB.ShdWriter', { x: 0.70, y: 0.14 });
  const compute = page.getByTestId('rf__node-OOB.Run');
  const writer = page.getByTestId('rf__node-OOB.ShdWriter');
  await editField(page, compute, 'OOB.Run', 'NumThreads', '1');
  await editField(page, compute, 'OOB.Run', 'freq', '50');
  await editField(page, writer, 'OOB.ShdWriter', 'title', 'Composite OOB Field');
  await editField(page, writer, 'OOB.ShdWriter', 'plot_type', 'rectilinear');
  await editField(page, writer, 'OOB.ShdWriter', 'attenuation', '0');
  const exported = `${workspace}/exports/results/composite-oob.shd`.replaceAll('\\', '/');
  await editField(page, writer, 'OOB.ShdWriter', 'output_path', exported);
  await connect(
    page,
    compute.locator('[data-handleid="output::pressure_field"]'),
    writer.locator('[data-handleid="input::field"]'),
  );
  await writer.click({ position: { x: 12, y: 12 }, force: true });
  await page.getByRole('button', { name: '连接兼容字段' }).click();
  await expect(page.locator('.react-flow__edge')).toHaveCount(8);
  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  await expect(output(page).getByText('validate ok', { exact: false })).toBeVisible();

  await page.getByRole('button', { name: '项目资源' }).first().click();
  await page.getByRole('button', { name: '发布当前资产为复合插件' }).click();
  await expect(page.getByRole('complementary', { name: '发布复合蓝图' })).toBeVisible();
  await page.getByRole('button', { name: '调用 Official Builder' }).click();
  const compositePackage = `${workspace}/exports/composites/openocean.project.oob.pipeline-1.0.0.apkg`
    .replaceAll('\\', '/');
  await expect(output(page).getByText('composite published', { exact: false })).toBeVisible({ timeout: 20_000 });
  await expect.poll(async () => (await stat(compositePackage)).size).toBeGreaterThan(0);

  await ensureArchiveInstalled(
    page,
    compositePackage,
    'openocean.project.oob.pipeline',
    '1.0.0',
  );
  const sessionId = `ui.composite.${Date.now()}`;
  await page.getByLabel('会话').fill(sessionId);
  await page.getByRole('button', { name: '创建会话' }).click();
  await expect(output(page).getByText(`session ready ${sessionId}`, { exact: false })).toBeVisible();
  await dragTemplate(page, 'OOB Pipeline', 'Composite.Run', { x: 0.35, y: 0.20 });
  const composite = page.getByTestId('rf__node-Composite.Run');
  await expect(composite).toContainText('openocean.project.oob.pipeline@1.0.0');
  await composite.locator('.plugin-node').dblclick({ position: { x: 24, y: 24 } });
  await expect(page.getByRole('complementary', { name: '复合蓝图包' })).toContainText(
    'openocean.project.oob.pipeline@1.0.0',
  );
  await page.getByRole('button', { name: '关闭复合蓝图' }).click();

  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  await expect(output(page).getByText('validate ok', { exact: false })).toBeVisible();
  await page.getByRole('button', { name: '运行', exact: true }).click();
  const run = await waitForTerminalRun(page, sessionId);
  expect(run.lifecycle).toBe('completed');
  await expect.poll(async () => (await stat(exported)).size, { timeout: 10_000 }).toBeGreaterThan(1024);

  const snapshotResponse = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/snapshot`);
  expect(snapshotResponse.ok(), await snapshotResponse.text()).toBeTruthy();
  const snapshot = JSON.stringify(await snapshotResponse.json());
  expect(snapshot).toContain('openocean.project.oob.pipeline');
  expect(snapshot).toContain('openocean.demo.oob');
  expect(snapshot).toContain('openocean.demo.oob_shd_writer');
  const traceResponse = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/trace/summary`);
  expect(traceResponse.ok(), await traceResponse.text()).toBeTruthy();
  expect((await traceResponse.json()).summary.event_count).toBeGreaterThan(0);
});

async function ensureArchiveInstalled(
  page: Page,
  archive: string,
  pluginId: string,
  pluginVersion: string,
) {
  const installed = await page.request.get('/api/plugins');
  expect(installed.ok(), await installed.text()).toBeTruthy();
  const packages = (await installed.json()).packages as Array<{
    plugin_id: string;
    plugin_version: string;
  }>;
  if (packages.some((item) => item.plugin_id === pluginId && item.plugin_version === pluginVersion)) return;
  await page.getByRole('button', { name: '节点库' }).first().click();
  await page.getByRole('textbox', { name: '.apkg 路径', exact: true }).fill(archive);
  await page.getByRole('button', { name: '安装', exact: true }).click();
  await page.getByRole('button', { name: '输出' }).click();
  await expect(output(page).getByText(`installed ${pluginId}@${pluginVersion}`, { exact: false })).toBeVisible();
}

function output(page: Page) {
  return page.getByRole('region', { name: '输出' });
}

async function dragTemplate(page: Page, name: string, nodeId: string, position: { x: number; y: number }) {
  const escapedName = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const source = page.getByRole('button', { name: new RegExp(`^${escapedName}(?:\\s|$)`) });
  const canvas = page.locator('.react-flow').first();
  await expect(source).toBeVisible();
  const box = await canvas.boundingBox();
  if (!box) throw new Error('Blueprint canvas has no geometry');
  await source.dragTo(canvas, {
    targetPosition: { x: Math.round(box.width * position.x), y: Math.round(box.height * position.y) },
  });
  await expect(page.getByTestId(`rf__node-${nodeId}`)).toBeVisible();
}

async function editField(page: Page, node: Locator, nodeId: string, field: string, value: string) {
  const row = node.locator(`[data-handleid="input::${field}"]`).locator('..');
  const select = row.locator('select');
  if (await select.count()) await select.selectOption(value);
  else {
    const input = row.locator('input');
    await input.fill(value);
    await input.press('Tab');
  }
  await expect(output(page).getByText(`field updated ${nodeId}.${field}`, { exact: false })).toBeVisible();
}

async function connect(page: Page, source: Locator, target: Locator) {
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
