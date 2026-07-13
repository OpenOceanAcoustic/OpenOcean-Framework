import { createHash } from 'node:crypto';
import { readFile, stat } from 'node:fs/promises';
import { expect, test, type Locator, type Page } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
const pluginDist = process.env.OPENOCEAN_OOB_PLUGIN_DIST;
if (!workspace) throw new Error('PBE08_E2E_WORKSPACE is required');
if (!pluginDist) throw new Error('OPENOCEAN_OOB_PLUGIN_DIST is required');

test('drags the external OOB plugin chain and exports a real artifact', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('Engine ready')).toBeVisible();
  await page.getByRole('button', { name: 'Node Library' }).click();

  await installArchive(page, `${pluginDist}/oob_demo.apkg`, 'openocean.demo.oob@1.0.0');
  await installArchive(page, `${pluginDist}/oob_artifact_adapter.apkg`, 'openocean.demo.oob_artifact_adapter@1.0.0');
  await installArchive(page, `${pluginDist}/file_export.apkg`, 'openocean.official.file_export@1.0.0');

  const sessionId = `ui.oob.visual.${Date.now()}`;
  await page.getByLabel('Session').fill(sessionId);
  await page.getByRole('button', { name: 'Create Session' }).click();
  await page.getByRole('button', { name: 'Output' }).click();
  await expect(page.getByRole('region', { name: 'Output' }).getByText(`session ready ${sessionId}`, { exact: false })).toBeVisible();

  await dragTemplate(page, 'OOB Demo', 'OOB.Demo', { x: 0.08, y: 0.12 });
  await dragTemplate(page, 'OOB Artifact Adapter', 'OOB.ArtifactAdapter', { x: 0.43, y: 0.58 });
  await dragTemplate(page, 'File Export', 'OpenOcean.FileExport', { x: 0.78, y: 0.12 });

  const oob = page.getByTestId('rf__node-OOB.Demo');
  const adapter = page.getByTestId('rf__node-OOB.ArtifactAdapter');
  const exporter = page.getByTestId('rf__node-OpenOcean.FileExport');
  await expect(oob).toBeVisible();
  await expect(adapter).toBeVisible();
  await expect(exporter).toBeVisible();

  await editField(page, oob, 'OOB.Demo', 'mode', 'deterministic');
  await editField(page, oob, 'OOB.Demo', 'sample_count', '8');
  await editField(page, oob, 'OOB.Demo', 'artifact_name', 'oob-demo.dat');
  await editField(page, adapter, 'OOB.ArtifactAdapter', 'selector', 'primary');
  await editField(page, exporter, 'OpenOcean.FileExport', 'relative_path', 'results/oob-output.dat');

  await connect(page, oob.locator('[data-handleid="output::artifacts"]'), adapter.locator('[data-handleid="input::artifacts"]'));
  await expect(page.locator('.react-flow__edge')).toHaveCount(1);
  await adapter.click({ position: { x: 12, y: 12 }, force: true });
  await connect(page, adapter.locator('[data-handleid="output::artifact"]'), exporter.locator('[data-handleid="input::artifact"]'));
  await expect(page.locator('.react-flow__edge')).toHaveCount(2);

  await page.getByRole('button', { name: 'Validate', exact: true }).first().click();
  await expect(page.getByRole('region', { name: 'Output' }).getByText('validate ok', { exact: false })).toBeVisible();
  await page.getByRole('button', { name: 'Run', exact: true }).click();
  const run = await waitForTerminalRun(page, sessionId);
  expect(run.lifecycle).toBe('completed');

  const exported = `${workspace}/exports/results/oob-output.dat`;
  await expect.poll(async () => (await stat(exported)).size, { timeout: 10_000 }).toBeGreaterThan(0);
  const bytes = await readFile(exported);
  const digest = createHash('sha256').update(bytes).digest('hex');
  expect(bytes.length).toBe(128);
  expect(digest).toBe('e1312aa2f532b2c9519b30ca083b48ffd3baccfb4dd98a068c1486dc8c53ce5c');

  const snapshotResponse = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/snapshot`);
  expect(snapshotResponse.ok(), await snapshotResponse.text()).toBeTruthy();
  const snapshot = await snapshotResponse.json();
  const snapshotText = JSON.stringify(snapshot);
  expect(snapshotText).toContain('openocean.demo.oob');
  expect(snapshotText).toContain('openocean.demo.oob_artifact_adapter');
  expect(snapshotText).toContain('openocean.official.file_export');
  expect(snapshotText).not.toContain('bellhop2d');

  const report = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/report`);
  expect(report.ok(), await report.text()).toBeTruthy();
});

async function installArchive(page: Page, archive: string, identity: string) {
  await page.getByRole('textbox', { name: '.apkg path', exact: true }).fill(archive);
  await page.getByRole('button', { name: 'Install', exact: true }).click();
  await page.getByRole('button', { name: 'Output' }).click();
  await expect(page.getByRole('region', { name: 'Output' }).getByText(`installed ${identity}`, { exact: false })).toBeVisible();
}

async function dragTemplate(page: Page, name: string, nodeId: string, position: { x: number; y: number }) {
  const source = page.getByRole('button', { name: new RegExp(`^${name}`) });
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
  const row = node.locator('.field-row').filter({ hasText: field });
  const select = row.locator('select');
  if (await select.count()) {
    await select.selectOption(value);
  } else {
    const input = row.locator('input');
    await input.fill(value);
    await input.press('Tab');
  }
  await page.getByRole('button', { name: 'Output' }).click();
  await expect(page.getByRole('region', { name: 'Output' })
    .getByText(`field updated ${nodeId}.${field}`, { exact: false })).toBeVisible();
}

async function connect(page: Page, source: Locator, target: Locator) {
  await expect(source).toBeVisible();
  await expect(target).toBeVisible();
  await source.dragTo(target, { force: true });
}

async function waitForTerminalRun(page: Page, sessionId: string) {
  await expect.poll(async () => {
    const response = await page.request.get('/api/ops/runs');
    if (!response.ok()) return '';
    const payload = await response.json();
    return payload.runs?.find((item: { session_id: string }) => item.session_id === sessionId)?.lifecycle ?? '';
  }, { timeout: 30_000 }).toMatch(/completed|failed|canceled|cancelled/);
  const response = await page.request.get('/api/ops/runs');
  const payload = await response.json();
  return payload.runs.find((item: { session_id: string }) => item.session_id === sessionId) as {
    run_id: string;
    lifecycle: string;
  };
}
