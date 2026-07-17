import react from '@vitejs/plugin-react';
import { defineConfig } from 'vitest/config';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';

const productVersion = readFileSync(resolve(__dirname, '..', 'VERSION'), 'utf8').trim();

export default defineConfig({
  plugins: [react()],
  define: {
    __OPENOCEAN_PRODUCT_VERSION__: JSON.stringify(productVersion),
  },
  test: {
    environment: 'jsdom',
    globals: true,
    setupFiles: ['./src/tests/setup.ts'],
    css: true,
    exclude: ['src/tests/schemaInterpreter.test.ts', 'node_modules', 'dist'],
  },
});
