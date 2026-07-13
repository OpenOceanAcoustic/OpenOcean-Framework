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
  await expect(page.getByText('OpenOcean Studio')).toBeVisible();
  await expect(page.getByRole('main', { name: 'Blueprint workspace' })).toBeVisible();
  await expect(page.getByRole('complementary', { name: 'Project Explorer' })).toBeVisible();
  await page.getByRole('button', { name: 'Breakpoints' }).click();
  await expect(page.getByText('No breakpoints configured')).toBeVisible();
  await page.getByRole('button', { name: 'Trace' }).click();
  await expect(page.getByText('No trace events')).toBeVisible();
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
      await expect(page.getByRole('complementary', { name: 'Project Explorer' })).toBeHidden();
      await page.getByRole('button', { name: 'Open project drawer' }).click();
      const mobileDrawer = page.getByRole('complementary', { name: 'Mobile project drawer' });
      await expect(mobileDrawer).toBeVisible();
      await page.getByRole('button', { name: 'Node Library' }).last().click();
      await expect(mobileDrawer.getByText('Direct local plugin-chain validation.')).toBeVisible();
      await page.getByRole('button', { name: 'Close workspace drawer' }).last().click();
      await expect(page.getByRole('complementary', { name: 'Mobile project drawer' })).toBeHidden();
    }
    await page.screenshot({ path: `test-results/studio-${viewport.name}.png`, fullPage: true });
  });
}
