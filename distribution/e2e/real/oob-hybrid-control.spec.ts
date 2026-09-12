import { createHash } from 'node:crypto';
import { readFile, stat } from 'node:fs/promises';
import { expect, test, type Locator, type Page } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
const pluginDist = process.env.OPENOCEAN_OOB_PLUGIN_DIST;
if (!workspace) throw new Error('PBE08_E2E_WORKSPACE is required');
if (!pluginDist) throw new Error('OPENOCEAN_OOB_PLUGIN_DIST is required');

test.setTimeout(180_000);

test('Studio 用 Branch 控制真实 OOB 计算与 SHD 写入的执行和跳过', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await page.getByRole('button', { name: '节点库' }).click();

  await installArchive(page, `${pluginDist}/oob_compute.apkg`, 'openocean.demo.oob@1.4.0');
  await installArchive(page, `${pluginDist}/oob_shd_writer.apkg`, 'openocean.demo.oob_shd_writer@1.2.0');

  const nonce = Date.now();
  const sessionId = `ui.oob.hybrid.${nonce}`;
  await page.getByLabel('会话').fill(sessionId);
  await page.getByRole('button', { name: '创建会话' }).click();
  await openOutput(page);
  await expect(output(page).getByText(`session ready ${sessionId}`, { exact: false })).toBeVisible();
  await page.getByLabel('执行模式').selectOption('hybrid_token');
  await expect(output(page).getByText('execution model hybrid_token', { exact: false })).toBeVisible();

  await dragTemplate(page, 'Entry', 'Flow.Entry', { x: 0.03, y: 0.03 });
  await dragTemplate(page, 'Branch', 'Flow.Branch', { x: 0.34, y: 0.03 });
  await dragTemplate(page, 'Return', 'Flow.Return', { x: 0.78, y: 0.03 });
  await dragTemplate(page, 'Return', 'Flow.Return-2', { x: 0.78, y: 0.22 });

  const branch = page.getByTestId('rf__node-Flow.Branch');

  const conditionRow = branch.locator('[data-handleid="condition::value"]').locator('..');
  const condition = conditionRow.getByRole('checkbox', { name: 'Condition' });
  await expect(condition).toBeVisible();
  await condition.check();
  await expectDocumentField(page, sessionId, 'Flow.Branch', 'value', true);

  await dragTemplate(page, 'OOB 计算', 'OOB.Run', { x: 0.01, y: 0.30 });
  await dragTemplate(page, 'OOB SHD 写入器', 'OOB.ShdWriter', { x: 0.50, y: 0.30 });
  const oob = page.getByTestId('rf__node-OOB.Run');
  const writer = page.getByTestId('rf__node-OOB.ShdWriter');

  await editField(page, sessionId, oob, 'OOB.Run', 'NumThreads', '1');
  await editField(page, sessionId, oob, 'OOB.Run', 'freq', '50');
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'title', 'OpenOcean OOB 混合控制流验收');
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'plot_type', 'rectilinear');
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'attenuation', '0');

  const trueOutput = `${workspace}/absolute-exports/oob-hybrid-true-${nonce}.shd`.replaceAll('\\', '/');
  const falseOutput = `${workspace}/absolute-exports/oob-hybrid-false-${nonce}.shd`.replaceAll('\\', '/');
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'output_path', trueOutput);

  await connect(page, socket(oob, 'output::pressure_field'), socket(writer, 'input::field'));
  await expect(page.locator('.react-flow__edge')).toHaveCount(1);
  await writer.click({ position: { x: 12, y: 12 }, force: true });
  await page.getByRole('button', { name: '连接兼容字段' }).click();
  await expect(page.locator('.react-flow__edge')).toHaveCount(8);

  await connectAndExpectEdgeCount(page,
    socket(page.getByTestId('rf__node-Flow.Entry'), 'out'), socket(branch, 'in'), 9);
  await connectAndExpectEdgeCount(page, socket(branch, 'then'), socket(oob, 'in'), 10);
  await connectAndExpectEdgeCount(page, socket(oob, 'done'), socket(writer, 'in'), 11);
  await connectAndExpectEdgeCount(page,
    socket(writer, 'done'), socket(page.getByTestId('rf__node-Flow.Return'), 'in'), 12);
  await connectAndExpectEdgeCount(page,
    socket(branch, 'else'), socket(page.getByTestId('rf__node-Flow.Return-2'), 'in'), 13);

  await validateAndRun(page);
  const trueRun = await waitForTerminalRun(page, sessionId);
  expect(trueRun.lifecycle).toBe('completed');
  await expect.poll(async () => (await stat(trueOutput)).size, { timeout: 20_000 }).toBe(4_092_088);
  const trueBytes = await readFile(trueOutput);
  const trueDigest = createHash('sha256').update(trueBytes).digest('hex');
  expect(trueDigest).toBe('cf49fb59458662c36325c22b6eb1174ed7a2e777b3d5ee9bc1b40696a58fe88d');
  console.info(`[oob-hybrid-acceptance] ${JSON.stringify({
    output: trueOutput,
    bytes: trueBytes.byteLength,
    sha256: trueDigest,
  })}`);

  const trueSnapshot = await readSnapshot(page, trueRun.run_id);
  expect(trueSnapshot.attributes?.execution_model).toBe('hybrid_token');
  const branchSnapshot = snapshotNode(trueSnapshot, 'Flow.Branch');
  const oobSnapshot = snapshotNode(trueSnapshot, 'OOB.Run');
  const writerSnapshot = snapshotNode(trueSnapshot, 'OOB.ShdWriter');
  expect(branchSnapshot?.attributes?.['control.kind']).toBe('if');
  expect(branchSnapshot?.attributes?.['control.condition_pin_id']).toBe('condition');
  expect(oobSnapshot?.completed).toBe(true);
  expect(oobSnapshot?.plugin_id).toBe('openocean.demo.oob');
  expect(oobSnapshot?.attributes?.['process.worker.plugin_version']).toBe('1.4.0');
  expect(oobSnapshot?.attributes?.['stable_abi.version']).toBe('openocean.stable_abi.v1');
  expect(oobSnapshot?.attributes?.['package.digest'])
    .toBe('xxh256:4eaade77688e1a28be9c1946582c9fdcd2be60d4cef0184a7820b4025c3363fc');
  expect(writerSnapshot?.completed).toBe(true);
  expect(writerSnapshot?.plugin_id).toBe('openocean.demo.oob_shd_writer');
  expect(writerSnapshot?.attributes?.['process.worker.plugin_version']).toBe('1.2.0');
  expect(writerSnapshot?.attributes?.['stable_abi.version']).toBe('openocean.stable_abi.v1');
  expect(writerSnapshot?.attributes?.['package.digest'])
    .toBe('xxh256:cf8e433a1194eb998ffc73587b61ce56f470a97f943ee90add36b37ea22bc5ba');
  expect(writerSnapshot?.attributes?.['process.worker.output.export.bytes']).toBe('4092088');
  expect(writerSnapshot?.attributes?.['process.worker.output.export.sha256']).toBe(trueDigest);
  expect(JSON.stringify(oobSnapshot?.attributes ?? {}).toLowerCase()).not.toContain('execution_token');
  expect(JSON.stringify(writerSnapshot?.attributes ?? {}).toLowerCase()).not.toContain('execution_token');
  expect(snapshotNode(trueSnapshot, 'Flow.Return-2')?.skipped_by_control).toBe(true);
  const trueTrace = await readTrace(page, trueRun.run_id);
  expect(trueTrace.events).toEqual(expect.arrayContaining([
    expect.objectContaining({ channel: 'process', name: 'process.worker.requested', node_id: 'OOB.Run' }),
    expect.objectContaining({ channel: 'process', name: 'process.worker.completed', node_id: 'OOB.Run' }),
    expect.objectContaining({ channel: 'process', name: 'process.worker.requested', node_id: 'OOB.ShdWriter' }),
    expect.objectContaining({ channel: 'process', name: 'process.worker.completed', node_id: 'OOB.ShdWriter' }),
  ]));
  expect(JSON.stringify(trueTrace.events.filter((event) => event.channel === 'process')).toLowerCase())
    .not.toContain('execution_token');

  await expect(condition).toBeEnabled({ timeout: 20_000 });
  await condition.evaluate((element: HTMLInputElement) => element.click());
  await expect(condition).not.toBeChecked();
  await expectDocumentField(page, sessionId, 'Flow.Branch', 'value', false);
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'output_path', falseOutput);
  await validateAndRun(page);
  const falseRun = await waitForTerminalRun(page, sessionId, [trueRun.run_id]);
  expect(falseRun.lifecycle).toBe('completed');
  await expect(stat(falseOutput)).rejects.toThrow();

  const falseSnapshot = await readSnapshot(page, falseRun.run_id);
  expect(falseSnapshot.attributes?.execution_model).toBe('hybrid_token');
  expect(snapshotNode(falseSnapshot, 'OOB.Run')?.skipped_by_control).toBe(true);
  expect(snapshotNode(falseSnapshot, 'OOB.ShdWriter')?.skipped_by_control).toBe(true);
  expect(snapshotNode(falseSnapshot, 'Flow.Return')?.skipped_by_control).toBe(true);
  expect(snapshotNode(falseSnapshot, 'Flow.Return-2')?.completed).toBe(true);
  const falseTrace = await readTrace(page, falseRun.run_id);
  const skipped = falseTrace.events.filter((event) =>
    event.name === 'control.node_skipped');
  expect(JSON.stringify(skipped)).toContain('OOB.Run');
  expect(JSON.stringify(skipped)).toContain('OOB.ShdWriter');

  await condition.evaluate((element: HTMLInputElement) => element.click());
  await expect(condition).toBeChecked();
  await expectDocumentField(page, sessionId, 'Flow.Branch', 'value', true);
  await editField(page, sessionId, writer, 'OOB.ShdWriter', 'output_path', trueOutput);
  await validateAndRun(page);
  const failedRun = await waitForTerminalRun(page, sessionId, [trueRun.run_id, falseRun.run_id]);
  expect(failedRun.lifecycle).toBe('failed');

  const failedSnapshot = await readSnapshot(page, failedRun.run_id);
  expect(failedSnapshot.metadata?.outcome).toBe('failed');
  const defaultFailedWriter = snapshotNode(failedSnapshot, 'OOB.ShdWriter');
  expect(defaultFailedWriter?.failed).toBe(true);
  expect(defaultFailedWriter?.failure_handled).toBe(false);
  expect(defaultFailedWriter?.attributes?.['control.outcome.route']).toBe('graph_failed');

  await dragTemplate(page, 'Return', 'Flow.Return-3', { x: 0.94, y: 0.43 });
  await connectAndExpectEdgeCount(page,
    socket(writer, 'failed'), socket(page.getByTestId('rf__node-Flow.Return-3'), 'in'), 14);
  await validateAndRun(page);
  const recoveredRun = await waitForTerminalRun(
    page, sessionId, [trueRun.run_id, falseRun.run_id, failedRun.run_id],
  );
  expect(recoveredRun.lifecycle).toBe('completed');

  const recoveredSnapshot = await readSnapshot(page, recoveredRun.run_id);
  expect(recoveredSnapshot.metadata?.outcome).toBe('completed_with_recovery');
  const recoveredWriter = snapshotNode(recoveredSnapshot, 'OOB.ShdWriter');
  expect(recoveredWriter?.failed).toBe(true);
  expect(recoveredWriter?.failure_handled).toBe(true);
  expect(recoveredWriter?.completed).toBe(false);
  expect(recoveredWriter?.attributes?.['control.outcome.route']).toBe('explicit_successor');
  expect(snapshotNode(recoveredSnapshot, 'Flow.Return-3')?.completed).toBe(true);
  expect(createHash('sha256').update(await readFile(trueOutput)).digest('hex')).toBe(trueDigest);
});

function output(page: Page) {
  return page.getByRole('region', { name: '输出' });
}

async function openOutput(page: Page) {
  await page.getByRole('button', { name: '输出' }).click();
}

function socket(node: Locator, id: string) {
  return node.locator(`[data-handleid="${id}"]`);
}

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
  await openOutput(page);
  await expect(output(page).getByText(`installed ${identity}`, { exact: false })).toBeVisible();
}

async function dragTemplate(page: Page, name: string, nodeId: string, position: { x: number; y: number }) {
  const escapedName = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const source = page.getByRole('button', { name: new RegExp(`^${escapedName}(?:\\s|$)`) }).first();
  const canvas = page.locator('.react-flow').first();
  await expect(source).toBeVisible();
  const bounds = await canvas.boundingBox();
  if (!bounds) throw new Error('React Flow canvas has no geometry');
  await source.dragTo(canvas, {
    targetPosition: {
      x: Math.round(bounds.width * position.x),
      y: Math.round(bounds.height * position.y),
    },
  });
  await expect(page.getByTestId(`rf__node-${nodeId}`)).toBeVisible();
}

async function editField(
  page: Page,
  sessionId: string,
  node: Locator,
  nodeId: string,
  field: string,
  value: string,
) {
  const row = socket(node, `input::${field}`).locator('..');
  const select = row.locator('select');
  let expected: string | number = value;
  if (await select.count()) {
    await select.selectOption(value);
  } else {
    const input = row.locator('input');
    if (await input.getAttribute('type') === 'number') expected = Number(value);
    await input.fill(value);
    await input.press('Tab');
  }
  await expectDocumentField(page, sessionId, nodeId, field, expected);
}

async function expectDocumentField(
  page: Page,
  sessionId: string,
  nodeId: string,
  fieldPath: string,
  expected: unknown,
) {
  await expect.poll(async () => {
    const response = await page.request.get(
      `/api/sessions/${encodeURIComponent(sessionId)}/blueprint`,
    );
    if (!response.ok()) return undefined;
    const payload = await response.json();
    return valueAtPath(payload.blueprint_document_json?.node_payloads?.[nodeId], fieldPath);
  }).toEqual(expected);
}

function valueAtPath(root: unknown, path: string): unknown {
  return path.split('.').filter(Boolean).reduce<unknown>((value, part) =>
    typeof value === 'object' && value !== null
      ? (value as Record<string, unknown>)[part]
      : undefined, root);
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

async function connectAndExpectEdgeCount(
  page: Page,
  source: Locator,
  target: Locator,
  count: number,
) {
  await connect(page, source, target);
  await expect(page.locator('.react-flow__edge')).toHaveCount(count);
}

async function validateAndRun(page: Page) {
  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  await openOutput(page);
  await expect(output(page).getByText('validate ok', { exact: false })).toBeVisible();
  await page.getByRole('button', { name: '运行', exact: true }).click();
}

async function waitForTerminalRun(page: Page, sessionId: string, excludedRunIds: string[] = []) {
  let matched: { run_id: string; lifecycle: string; created_unix?: number } | undefined;
  await expect.poll(async () => {
    const response = await page.request.get('/api/ops/runs');
    if (!response.ok()) return '';
    const payload = await response.json();
    matched = (payload.runs as Array<{
      run_id: string; session_id: string; lifecycle: string; created_unix?: number;
    }>)
      .filter((item) => item.session_id === sessionId && !excludedRunIds.includes(item.run_id))
      .sort((left, right) => (right.created_unix ?? 0) - (left.created_unix ?? 0))[0];
    return matched?.lifecycle ?? '';
  }, { timeout: 90_000 }).toMatch(/completed|failed|canceled|cancelled/);
  if (!matched) throw new Error('terminal run record was not found');
  return matched;
}

async function readSnapshot(page: Page, runId: string): Promise<{
  metadata?: { outcome?: string };
  attributes?: Record<string, string>;
  nodes?: SnapshotNode[];
}> {
  const response = await page.request.get(`/api/runs/${encodeURIComponent(runId)}/snapshot`);
  expect(response.ok(), await response.text()).toBeTruthy();
  const payload = await response.json();
  return JSON.parse(payload.content);
}

interface SnapshotNode {
  node_id: string;
  plugin_id?: string;
  completed?: boolean;
  failed?: boolean;
  failure_handled?: boolean;
  skipped_by_control?: boolean;
  attributes?: Record<string, string>;
}

function snapshotNode(snapshot: { nodes?: SnapshotNode[] }, nodeId: string) {
  return snapshot.nodes?.find((node) => node.node_id === nodeId);
}

async function readTrace(page: Page, runId: string) {
  const response = await page.request.get(`/api/runs/${encodeURIComponent(runId)}/trace?limit=1000`);
  expect(response.ok(), await response.text()).toBeTruthy();
  return response.json() as Promise<{ events: Array<Record<string, unknown>> }>;
}
