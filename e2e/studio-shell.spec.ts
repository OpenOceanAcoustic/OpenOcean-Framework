import { expect, test } from '@playwright/test';

const contract = {
  service_name: 'OpenOcean FastAPI UI Control Plane',
  contract_version: 'pbe1-studio-v1',
  endpoints: [], lifecycle_states: [], run_controls: [],
};

test.beforeEach(async ({ page }) => {
  await page.route('**/api/contract', (route) => route.fulfill({ json: contract }));
  await page.route('**/api/plugins', (route) => route.fulfill({
    json: { ok: true, packages: [], package_count: 0 },
  }));
});

test('renders the fixed Studio regions and debugger controls', async ({ page }) => {
  await page.goto('/');
  await expect(page.getByText('OpenOcean 蓝图工作台')).toBeVisible();
  await expect(page.getByRole('main', { name: '蓝图工作区' })).toBeVisible();
  await expect(page.getByRole('complementary', { name: '项目资源' })).toBeVisible();
  await page.getByRole('button', { name: '断点' }).click();
  await expect(page.getByText('尚未配置断点')).toBeVisible();
  await page.getByRole('button', { name: '运行追踪' }).click();
  await expect(page.getByText('暂无追踪事件')).toBeVisible();
});

for (const viewport of [
  { name: 'wide', width: 1440, height: 900 },
  { name: 'desktop', width: 1280, height: 720 },
  { name: 'narrow', width: 430, height: 820 },
]) {
  test(`keeps the Studio shell bounded at ${viewport.name} viewport`, async ({ page }) => {
    await page.setViewportSize({ width: viewport.width, height: viewport.height });
    await page.goto('/');
    await expect(page.locator('.studio-shell')).toBeVisible();
    const overflow = await page.evaluate(() =>
      document.documentElement.scrollWidth - window.innerWidth,
    );
    expect(overflow).toBeLessThanOrEqual(1);
    if (viewport.name === 'narrow') {
      await expect(page.getByRole('complementary', { name: '项目资源' })).toBeHidden();
      await page.getByRole('button', { name: '打开项目抽屉' }).click();
      const mobileDrawer = page.getByRole('complementary', { name: '移动项目抽屉' });
      await expect(mobileDrawer).toBeVisible();
      await page.getByRole('button', { name: '节点库' }).last().click();
      await expect(mobileDrawer.getByText('本地蓝图插件链路校验。')).toBeVisible();
      await page.getByRole('button', { name: '关闭工作区抽屉' }).last().click();
      await expect(page.getByRole('complementary', { name: '移动项目抽屉' })).toBeHidden();
    }
    await page.screenshot({ path: `test-results/studio-${viewport.name}.png`, fullPage: true });
  });
}
