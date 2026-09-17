import { defineConfig } from '@playwright/test';

const port = Number(process.env.OPENOCEAN_STUDIO_E2E_PORT ?? 5173);
if (!Number.isInteger(port) || port < 1024 || port > 65535) throw new Error('Invalid Studio E2E port');

export default defineConfig({
  testDir: './e2e',
  testIgnore: ['real/**'],
  fullyParallel: false,
  retries: 0,
  reporter: [['list'], ['html', { open: 'never' }]],
  use: {
    baseURL: `http://127.0.0.1:${port}`,
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
  webServer: {
    command: `npm run dev -- --host 127.0.0.1 --port ${port} --strictPort`,
    url: `http://127.0.0.1:${port}`,
    reuseExistingServer: !process.env.OPENOCEAN_STUDIO_E2E_PORT && !process.env.CI,
    timeout: 120_000,
    env: {
      VITE_OPENOCEAN_STARTUP_PROJECT: '',
      VITE_OPENOCEAN_STARTUP_PROJECT_ID: '',
      VITE_OPENOCEAN_STARTUP_ASSET: '',
    },
  },
});
