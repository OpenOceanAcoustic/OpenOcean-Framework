import { expect, test } from '@playwright/test';

const workspace = process.env.PBE08_E2E_WORKSPACE;
if (!workspace) throw new Error('PBE08_E2E_WORKSPACE is required');

test('creates durable assets and replays transaction history through the real service', async ({ page }, testInfo) => {
  const projectRoot = `${workspace}/projects/StudioReal`;
  await page.goto('/');
  await expect(page.getByText('OpenOcean Studio')).toBeVisible();
  await expect(page.getByText('Engine ready')).toBeVisible();

  await page.getByLabel('Project directory').fill(projectRoot);
  await page.getByLabel('Project name').fill('StudioReal');
  await page.getByRole('button', { name: 'Create', exact: true }).click();
  await expect(page.getByLabel('Studio command bar').getByText('StudioReal', { exact: true })).toBeVisible();

  await createAsset(page, 'MainWorkflow', 'Workflow');
  await createAsset(page, 'ComputeFunction', 'Function');
  await createAsset(page, 'SimulationInterface', 'Interface');

  const tree = page.getByRole('tree', { name: 'Blueprint assets' });
  await expect(tree.getByRole('treeitem')).toHaveCount(3);
  await tree.getByRole('treeitem', { name: /MainWorkflow/ }).click();
  const mainTab = page.getByRole('tab', { name: 'MainWorkflow' });
  await expect(mainTab).toBeVisible();
  await tree.getByRole('treeitem', { name: /ComputeFunction/ }).click();
  await expect(page.getByRole('tab', { name: 'ComputeFunction' })).toBeVisible();
  await tree.getByRole('treeitem', { name: /SimulationInterface/ }).click();
  await expect(page.getByRole('tab', { name: 'SimulationInterface' })).toBeVisible();

  await expect(page.getByRole('button', { name: 'Undo' })).toBeEnabled();
  await page.getByRole('button', { name: 'Undo' }).click();
  await expect(tree.getByRole('treeitem')).toHaveCount(2);
  await expect(page.getByRole('button', { name: 'Redo' })).toBeEnabled();
  await page.getByRole('button', { name: 'Redo' }).click();
  await expect(tree.getByRole('treeitem')).toHaveCount(3);

  await mainTab.click();
  const sessionId = await mainTab.getAttribute('data-session-id');
  expect(sessionId).toBeTruthy();
  if (!sessionId) throw new Error('MainWorkflow tab is missing its Engine session id');
  const patched = await page.request.patch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`, {
    data: { expected_revision: 0, operations: builtinControlSinkPatch() },
  });
  expect(patched.ok(), await patched.text()).toBeTruthy();

  await activateAssetTab(page, page.getByRole('tab', { name: 'ComputeFunction' }));
  await activateAssetTab(page, mainTab);
  await expect(page.getByTestId('rf__node-freq_control').getByText('Number', { exact: true })).toBeVisible();
  await expect(page.getByTestId('rf__node-save_json').getByText('Save JSON', { exact: true })).toBeVisible();

  await page.getByRole('button', { name: 'Validate' }).click();
  await page.getByRole('button', { name: 'Output' }).click();
  await expect(page.getByText(/validate ok/)).toBeVisible();
  await page.getByRole('button', { name: 'Run', exact: true }).click();
  await expect(page.getByText(/run started/)).toBeVisible();

  const run = await waitForTerminalRun(page);
  expect(run.lifecycle).toBe('completed');
  const snapshot = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/snapshot`);
  expect(snapshot.ok(), await snapshot.text()).toBeTruthy();
  const report = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/report`);
  expect(report.ok(), await report.text()).toBeTruthy();
  const trace = await page.request.get(`/api/runs/${encodeURIComponent(run.run_id)}/trace?after_sequence=0&limit=1000`);
  expect(trace.ok(), await trace.text()).toBeTruthy();
  const tracePayload = await trace.json();
  expect(tracePayload.events.length).toBeGreaterThan(0);

  await page.getByTestId('rf__node-save_json').click();
  await page.getByRole('button', { name: 'Breakpoints' }).click();
  await page.getByRole('button', { name: 'Before node' }).click();
  await expect(page.getByRole('complementary', { name: 'Breakpoints' }).getByText('before node', { exact: true })).toBeVisible();
  await page.getByRole('button', { name: 'Watch' }).click();
  await page.getByRole('button', { name: 'Watch selected input' }).click();
  await expect(page.getByRole('complementary', { name: 'Watch' }).locator('strong').filter({ hasText: 'save_json.data' })).toBeVisible();

  await page.getByRole('button', { name: 'Debug', exact: true }).click();
  const debugRun = await waitForSessionRun(page, sessionId, run.run_id);
  const debugId = `debug.${debugRun.run_id}`;
  await expect.poll(() => debugState(page, debugId), { timeout: 20_000 }).toBe('paused');
  await expect(page.getByRole('button', { name: 'Debug Continue' })).toBeEnabled();

  const watches = await page.request.get(`/api/debug/${encodeURIComponent(debugId)}/watch-values`);
  expect(watches.ok(), await watches.text()).toBeTruthy();
  const watchPayload = await watches.json();
  expect(watchPayload.debug.values.length).toBeGreaterThan(0);
  const stack = await page.request.get(`/api/debug/${encodeURIComponent(debugId)}/call-stack`);
  expect(stack.ok(), await stack.text()).toBeTruthy();

  const stepResponse = page.waitForResponse((response) =>
    response.url().includes(`/api/debug/${encodeURIComponent(debugId)}/step-over`) && response.request().method() === 'POST');
  await page.getByRole('button', { name: 'Step Over' }).click();
  await stepResponse;
  await expect.poll(() => debugState(page, debugId), { timeout: 20_000 }).toBe('paused');

  const continueResponse = page.waitForResponse((response) =>
    response.url().includes(`/api/debug/${encodeURIComponent(debugId)}/continue`) && response.request().method() === 'POST');
  await page.getByRole('button', { name: 'Debug Continue' }).click();
  await continueResponse;
  const completedDebugRun = await waitForRun(page, debugRun.run_id);
  expect(completedDebugRun.lifecycle).toBe('completed');

  const largeGraphStarted = Date.now();
  const currentDocumentResponse = await page.request.get(`/api/sessions/${encodeURIComponent(sessionId)}/blueprint`);
  expect(currentDocumentResponse.ok(), await currentDocumentResponse.text()).toBeTruthy();
  const currentDocument = await currentDocumentResponse.json();
  const largeGraphResponse = await page.request.patch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`, {
    data: {
      expected_revision: currentDocument.graph_revision,
      operations: largeAuthoringPatch(),
    },
  });
  expect(largeGraphResponse.ok(), await largeGraphResponse.text()).toBeTruthy();
  await activateAssetTab(page, page.getByRole('tab', { name: 'ComputeFunction' }));
  await activateAssetTab(page, mainTab);
  await expect(page.locator('.react-flow__node')).toHaveCount(500, { timeout: 30_000 });
  await expect(page.locator('.react-flow__edge')).toHaveCount(1000, { timeout: 30_000 });
  const largeGraphLoadMs = Date.now() - largeGraphStarted;
  const browserMetrics = await page.evaluate(() => ({
    documentWidth: document.documentElement.scrollWidth,
    viewportWidth: window.innerWidth,
    heapBytes: 'memory' in performance
      ? Number((performance as Performance & { memory?: { usedJSHeapSize?: number } }).memory?.usedJSHeapSize ?? 0)
      : 0,
  }));
  expect(browserMetrics.documentWidth - browserMetrics.viewportWidth).toBeLessThanOrEqual(1);
  await testInfo.attach('large-graph-metrics.json', {
    body: JSON.stringify({ nodes: 500, edges: 1000, load_ms: largeGraphLoadMs, ...browserMetrics }, null, 2),
    contentType: 'application/json',
  });

  const resources = await page.request.get('/api/ops/resources');
  expect(resources.ok()).toBeTruthy();
  const payload = await resources.json();
  expect(payload.ok).toBe(true);
});

async function createAsset(page: import('@playwright/test').Page, name: string, type: string) {
  await page.getByLabel('New asset').fill(name);
  await page.getByLabel('Asset type').selectOption({ label: type });
  await page.getByRole('button', { name: 'Create asset' }).click();
  await expect(page.getByRole('treeitem', { name: new RegExp(name) })).toBeVisible();
}

async function activateAssetTab(
  page: import('@playwright/test').Page,
  tab: import('@playwright/test').Locator,
) {
  const sessionId = await tab.getAttribute('data-session-id');
  if (!sessionId) throw new Error('asset tab is missing its Engine session id');
  const encodedSession = encodeURIComponent(sessionId);
  const loaded = page.waitForResponse((response) =>
    response.url().includes(`/api/sessions/${encodedSession}/blueprint`) && response.request().method() === 'GET');
  await tab.click();
  await loaded;
}

async function waitForTerminalRun(page: import('@playwright/test').Page) {
  await expect.poll(async () => {
    const response = await page.request.get('/api/ops/runs');
    if (!response.ok()) return '';
    const payload = await response.json();
    return payload.runs?.at(-1)?.lifecycle ?? '';
  }, { timeout: 20_000 }).toMatch(/completed|failed|canceled|cancelled/);
  const response = await page.request.get('/api/ops/runs');
  const payload = await response.json();
  return payload.runs.at(-1) as { run_id: string; lifecycle: string };
}

async function waitForSessionRun(
  page: import('@playwright/test').Page,
  sessionId: string,
  previousRunId: string,
) {
  await expect.poll(async () => {
    const response = await page.request.get('/api/sessions');
    if (!response.ok()) return '';
    const payload = await response.json();
    const session = payload.sessions?.find((item: { session_id: string }) => item.session_id === sessionId);
    const activeRunId = session?.active_run_id ?? '';
    return activeRunId && activeRunId !== previousRunId ? activeRunId : previousRunId;
  }, { timeout: 20_000 }).not.toBe(previousRunId);
  const response = await page.request.get('/api/sessions');
  const payload = await response.json();
  const session = payload.sessions.find((item: { session_id: string }) => item.session_id === sessionId);
  return { run_id: session.active_run_id as string, lifecycle: session.lifecycle as string };
}

async function waitForRun(page: import('@playwright/test').Page, runId: string) {
  await expect.poll(async () => {
    const response = await page.request.get(`/api/runs/${encodeURIComponent(runId)}`);
    if (!response.ok()) return '';
    const payload = await response.json();
    return payload.lifecycle ?? '';
  }, { timeout: 20_000 }).toMatch(/completed|failed|canceled|cancelled/);
  const response = await page.request.get(`/api/runs/${encodeURIComponent(runId)}`);
  return response.json() as Promise<{ run_id: string; lifecycle: string }>;
}

async function debugState(page: import('@playwright/test').Page, debugId: string): Promise<string> {
  const response = await page.request.get(`/api/debug/${encodeURIComponent(debugId)}`);
  if (!response.ok()) return '';
  const payload = await response.json();
  return payload.debug?.state ?? '';
}

function builtinControlSinkPatch(): Array<Record<string, unknown>> {
  const output = {
    id: 'value', display_name: 'Value', direction: 'output', kind: 'data',
    schema_id: 'BuiltinValue', contract_version: 1, type_id: 'builtin.value',
  };
  const input = {
    id: 'data', display_name: 'Data', direction: 'input', kind: 'data',
    schema_id: 'BuiltinValue', contract_version: 1, type_id: 'builtin.value',
  };
  const summary = {
    id: 'summary', display_name: 'Summary', direction: 'output', kind: 'data',
    schema_id: 'BuiltinSinkSummary', contract_version: 1, type_id: 'builtin.sink_summary',
  };
  return [
    { kind: 'add_node', node: {
      id: 'freq_control', manifest_node_id: 'Builtin.Value.Number', display_name: 'Number',
      plugin_id: 'openocean.builtin', plugin_version: '0.7.0', abi_version: 'm07', contract_version: 1,
      inputs: [], outputs: [output], metadata: { position_x: 120, position_y: 140, comment: '', ui: {} },
    } },
    { kind: 'add_node', node: {
      id: 'save_json', manifest_node_id: 'Builtin.Sink.SaveJson', display_name: 'Save JSON',
      plugin_id: 'openocean.builtin', plugin_version: '0.7.0', abi_version: 'm07', contract_version: 1,
      inputs: [input], outputs: [summary], metadata: { position_x: 480, position_y: 140, comment: '', ui: {} },
    } },
    { kind: 'add_edge', edge: {
      id: 'edge_control_to_sink', from_node_id: 'freq_control', from_pin_id: 'value',
      to_node_id: 'save_json', to_pin_id: 'data', kind: 'data', field_bindings: [],
    } },
    { kind: 'set_node_payload_json', node_id: 'freq_control', payload_json: JSON.stringify({ value: 50 }) },
    { kind: 'set_node_payload_json', node_id: 'save_json', payload_json: JSON.stringify({ path: 'result.json' }) },
  ];
}

function largeAuthoringPatch(): Array<Record<string, unknown>> {
  const valueOutput = {
    id: 'value', display_name: 'Value', direction: 'output', kind: 'data',
    schema_id: 'BuiltinValue', contract_version: 1, type_id: 'builtin.value',
  };
  const sinkInput = {
    id: 'data', display_name: 'Data', direction: 'input', kind: 'data',
    schema_id: 'BuiltinValue', contract_version: 1, type_id: 'builtin.value',
  };
  const sinkOutput = {
    id: 'summary', display_name: 'Summary', direction: 'output', kind: 'data',
    schema_id: 'BuiltinSinkSummary', contract_version: 1, type_id: 'builtin.sink_summary',
  };
  const controls = Array.from({ length: 250 }, (_, index) => ({
    id: `fixture_control_${index}`,
    manifest_node_id: 'Builtin.Value.Number', display_name: `Control ${index}`,
    plugin_id: 'openocean.builtin', plugin_version: '0.7.0', abi_version: 'm07', contract_version: 1,
    inputs: [], outputs: [valueOutput],
    metadata: { position_x: 80 + (index % 25) * 260, position_y: 80 + Math.floor(index / 25) * 180, comment: '', ui: {} },
  }));
  const sinks = Array.from({ length: 250 }, (_, index) => ({
    id: `fixture_sink_${index}`,
    manifest_node_id: 'Builtin.Sink.SaveJson', display_name: `Sink ${index}`,
    plugin_id: 'openocean.builtin', plugin_version: '0.7.0', abi_version: 'm07', contract_version: 1,
    inputs: [sinkInput], outputs: [sinkOutput],
    metadata: { position_x: 140 + (index % 25) * 260, position_y: 1880 + Math.floor(index / 25) * 180, comment: '', ui: {} },
  }));
  const nodes = [...controls, ...sinks];
  const edges = controls.flatMap((_, source) => Array.from({ length: 4 }, (_, offset) => {
    const target = (source + offset) % sinks.length;
    return {
      id: `fixture_edge_${source}_${offset}`,
      from_node_id: `fixture_control_${source}`,
      from_pin_id: 'value',
      to_node_id: `fixture_sink_${target}`,
      to_pin_id: 'data',
      kind: 'data',
      field_bindings: [{
        target_field: 'value',
        source: { type: 'upstream_field', node_id: `fixture_control_${source}`, field_path: 'value', value: '', parameter_name: '' },
        mapping: [],
      }],
    };
  }));
  return [
    { kind: 'remove_edge', edge_id: 'edge_control_to_sink' },
    { kind: 'remove_node', node_id: 'save_json' },
    { kind: 'remove_node', node_id: 'freq_control' },
    { kind: 'set_graph_metadata', metadata: {
      name: 'PBE-08 500 node fixture', version: 1, description: '', ui: {},
    } },
    ...nodes.map((node) => ({ kind: 'add_node', node })),
    ...edges.map((edge) => ({ kind: 'add_edge', edge })),
  ];
}
