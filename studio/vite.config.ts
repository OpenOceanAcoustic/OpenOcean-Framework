import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';

const apiTarget = process.env.OPENOCEAN_API_TARGET ?? 'http://127.0.0.1:8765';
const studioVersion = readFileSync(resolve(__dirname, 'VERSION'), 'utf8').trim();

export default defineConfig({
  plugins: [react()],
  define: {
    __OPENOCEAN_STUDIO_VERSION__: JSON.stringify(studioVersion),
  },
  server: {
    host: '127.0.0.1',
    port: 5173,
    proxy: {
      '/api': {
        target: apiTarget,
        changeOrigin: true,
        rewrite: (path) => path.replace(/^\/api/, ''),
      },
    },
  },
});
