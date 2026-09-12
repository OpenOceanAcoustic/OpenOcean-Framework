import { expect, test, type Locator, type Page } from '@playwright/test';

test.setTimeout(120_000);

test('Studio visibly authors the complete Core Flow palette and runs Sequence', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('引擎已就绪')).toBeVisible();
  await page.getByRole('button', { name: '节点库' }).click();

  const sessionId = `ui.flow.palette.${Date.now()}`;
  await page.getByLabel('会话').fill(sessionId);
  await page.getByRole('button', { name: '创建会话' }).click();
  await page.getByLabel('执行模式').selectOption('hybrid_token');

  const palette: Array<{ name: string; nodeId: string; handles: string[] }> = [
    { name: 'Entry', nodeId: 'Flow.Entry', handles: ['out'] },
    { name: 'Branch', nodeId: 'Flow.Branch', handles: ['in', 'condition::value', 'then', 'else'] },
    { name: 'Sequence', nodeId: 'Flow.Sequence', handles: ['in', '01', '02', '03'] },
    { name: 'For Each', nodeId: 'Flow.ForEach', handles: ['in', 'continue', 'break', 'items::value', 'body', 'completed', 'item::value', 'index::value'] },
    { name: 'While', nodeId: 'Flow.While', handles: ['in', 'continue', 'break', 'condition::value', 'body', 'completed'] },
    { name: 'Continue', nodeId: 'Flow.Continue', handles: ['in', 'out'] },
    { name: 'Break', nodeId: 'Flow.Break', handles: ['in', 'out'] },
    { name: 'Phi', nodeId: 'Flow.Phi', handles: ['then_exec', 'else_exec', 'then_value::value', 'else_value::value', 'out', 'value::value'] },
    { name: 'Return', nodeId: 'Flow.Return', handles: ['in'] },
  ];

  for (const item of palette) {
    await dragTemplate(page, item.name, item.nodeId, { x: 0.45, y: 0.30 });
    const node = page.getByTestId(`rf__node-${item.nodeId}`);
    for (const handle of item.handles) {
      await expect(socket(node, handle)).toBeVisible();
    }
    page.once('dialog', (dialog) => dialog.accept());
    await node.getByRole('button', { name: `删除节点 ${item.name}` }).click();
    await expect(node).toHaveCount(0);
  }

  await dragTemplate(page, 'Entry', 'Flow.Entry', { x: 0.05, y: 0.18 });
  await dragTemplate(page, 'Sequence', 'Flow.Sequence', { x: 0.36, y: 0.18 });
  await dragTemplate(page, 'Return', 'Flow.Return', { x: 0.72, y: 0.06 });
  await dragTemplate(page, 'Return', 'Flow.Return-2', { x: 0.72, y: 0.31 });
  await dragTemplate(page, 'Return', 'Flow.Return-3', { x: 0.72, y: 0.56 });

  const entry = page.getByTestId('rf__node-Flow.Entry');
  const sequence = page.getByTestId('rf__node-Flow.Sequence');
  await connect(page, socket(entry, 'out'), socket(sequence, 'in'));
  await expect(page.locator('.react-flow__edge')).toHaveCount(1);

  await page.locator('.react-flow__edge').first().click({ button: 'right', force: true });
  await page.getByRole('menuitem', { name: '删除连接' }).click();
  await expect(page.locator('.react-flow__edge')).toHaveCount(0);
  await connectAndExpectEdgeCount(page, socket(entry, 'out'), socket(sequence, 'in'), 1);

  await connectAndExpectEdgeCount(page, socket(sequence, '01'), socket(page.getByTestId('rf__node-Flow.Return'), 'in'), 2);
  await connectAndExpectEdgeCount(page, socket(sequence, '02'), socket(page.getByTestId('rf__node-Flow.Return-2'), 'in'), 3);
  await connectAndExpectEdgeCount(page, socket(sequence, '03'), socket(page.getByTestId('rf__node-Flow.Return-3'), 'in'), 4);

  await page.getByRole('button', { name: '校验', exact: true }).first().click();
  await page.getByRole('button', { name: '输出' }).click();
  await expect(page.getByRole('region', { name: '输出' }).getByText('validate ok', { exact: false })).toBeVisible();
  await page.getByRole('button', { name: '运行', exact: true }).click();
  await expect.poll(async () => latestLifecycle(page, sessionId), { timeout: 30_000 }).toBe('completed');
});

function socket(node: Locator, id: string) {
  return node.locator(`[data-handleid="${id}"]`);
}

async function dragTemplate(
  page: Page,
  name: string,
  nodeId: string,
  position: { x: number; y: number },
) {
  const escapedName = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  const source = page.getByRole('button', { name: new RegExp(`^${escapedName}(?:\\s|$)`) }).first();
  const canvas = page.locator('.react-flow').first();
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

async function latestLifecycle(page: Page, sessionId: string) {
  const response = await page.request.get('/api/ops/runs');
  if (!response.ok()) return '';
  const payload = await response.json();
  return (payload.runs as Array<{ session_id: string; lifecycle: string }>)
    .find((item) => item.session_id === sessionId)?.lifecycle ?? '';
}
