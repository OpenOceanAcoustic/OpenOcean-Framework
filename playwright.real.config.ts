import { defineConfig } from '@playwright/test';

const baseURL = process.env.PBE08_E2E_BASE_URL;
if (!baseURL) throw new Error('PBE08_E2E_BASE_URL is required');

export default defineConfig({
  testDir: './e2e/real',
  fullyParallel: false,
  workers: 1,
  retries: 0,
  reporter: [['list'], ['html', { outputFolder: 'playwright-report-real', open: 'never' }]],
  outputDir: 'test-results-real',
  timeout: 60_000,
  expect: { timeout: 10_000 },
  use: {
    baseURL,
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
});
