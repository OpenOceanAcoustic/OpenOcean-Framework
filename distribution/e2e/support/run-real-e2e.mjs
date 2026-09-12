import { spawn, spawnSync } from 'node:child_process';
import { createServer } from 'node:net';
import { access, mkdir, rm } from 'node:fs/promises';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const scriptDir = dirname(fileURLToPath(import.meta.url));
const distributionRoot = resolve(scriptDir, '../..');
const repoRoot = resolve(distributionRoot, '..');
const uiRoot = resolve(repoRoot, 'studio');
const serviceRoot = resolve(repoRoot, 'service');
const workspace = resolve(repoRoot, 'build/pbe08-real-e2e');
const appHost = process.env.OPENOCEAN_APP_HOST
  ?? resolve(repoRoot, `bin/gcc-debug/core/openocean_app_host${process.platform === 'win32' ? '.exe' : ''}`);
const python = process.env.OPENOCEAN_E2E_PYTHON
  ?? (process.platform === 'win32' ? 'python' : 'python3');
const outputLimit = 256 * 1024;
const oobPluginDist = process.env.OPENOCEAN_OOB_PLUGIN_DIST
  ?? resolve(repoRoot, '../OpenOcean-Framework-Plugin-Bellhop/dist');

// Validate external inputs before resetting an owned test workspace.
await access(appHost);
await access(oobPluginDist);
assertTestWorkspace(workspace);
await rm(workspace, { recursive: true, force: true });
await mkdir(workspace, { recursive: true });

const [apiPort, uiPort] = await Promise.all([freePort(), freePort()]);
const apiBase = `http://127.0.0.1:${apiPort}`;
const uiBase = `http://127.0.0.1:${uiPort}`;
const env = {
  ...process.env,
  OPENOCEAN_E2E: '1',
  OPENOCEAN_REPO_ROOT: repoRoot,
  OPENOCEAN_SERVICE_WORKSPACE: workspace,
  OPENOCEAN_PLUGIN_STORE: resolve(workspace, 'plugin_store'),
  OPENOCEAN_APP_HOST: appHost,
  PYTHONPATH: serviceRoot,
};

const services = [];
let exitCode = 1;
try {
  services.push(startBounded(
    python,
    ['-m', 'uvicorn', 'openocean_service.main:app', '--app-dir', serviceRoot, '--host', '127.0.0.1', '--port', String(apiPort)],
    { cwd: repoRoot, env },
  ));
  await waitFor(`${apiBase}/ops/health`, 30_000);

  const viteCommand = process.platform === 'win32'
    ? [process.env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `npm run dev -- --host 127.0.0.1 --port ${uiPort} --strictPort`]]
    : ['npm', ['run', 'dev', '--', '--host', '127.0.0.1', '--port', String(uiPort), '--strictPort']];
  services.push(startBounded(viteCommand[0], viteCommand[1], {
    cwd: uiRoot,
    env: { ...env, OPENOCEAN_API_TARGET: apiBase },
  }));
  await waitFor(uiBase, 30_000);

  const playwrightCommand = process.platform === 'win32'
    ? [process.env.ComSpec ?? 'cmd.exe', ['/d', '/s', '/c', `npx playwright test ${process.env.OPENOCEAN_E2E_SPEC ?? ''} --config playwright.real.config.ts`]]
    : ['npx', ['playwright', 'test', ...(process.env.OPENOCEAN_E2E_SPEC ? [process.env.OPENOCEAN_E2E_SPEC] : []), '--config', 'playwright.real.config.ts']];
  const result = spawnSync(
    playwrightCommand[0],
    playwrightCommand[1],
    {
      cwd: distributionRoot,
      env: {
        ...env,
        PBE08_E2E_BASE_URL: uiBase,
        PBE08_E2E_WORKSPACE: workspace.replaceAll('\\', '/'),
        OPENOCEAN_OOB_PLUGIN_DIST: oobPluginDist.replaceAll('\\', '/'),
      },
      stdio: 'inherit',
    },
  );
  exitCode = result.status ?? 1;
} finally {
  for (const service of services.reverse()) stopTree(service.process.pid);
  for (const service of services) {
    if (service.overflowed()) {
      process.stderr.write(`service output exceeded ${outputLimit} bytes\n`);
      exitCode = 1;
    }
    if (exitCode !== 0) process.stderr.write(service.tail());
  }
  if (exitCode === 0) await rm(workspace, { recursive: true, force: true });
}

process.exit(exitCode);

function assertTestWorkspace(path) {
  const normalized = path.replaceAll('\\', '/').toLowerCase();
  const root = repoRoot.replaceAll('\\', '/').toLowerCase();
  if (!normalized.startsWith(`${root}/build/`) || !normalized.endsWith('/pbe08-real-e2e')) {
    throw new Error(`unsafe E2E workspace: ${path}`);
  }
}

function freePort() {
  return new Promise((resolvePort, reject) => {
    const server = createServer();
    server.unref();
    server.on('error', reject);
    server.listen(0, '127.0.0.1', () => {
      const address = server.address();
      const port = typeof address === 'object' && address ? address.port : 0;
      server.close((error) => error ? reject(error) : resolvePort(port));
    });
  });
}

function startBounded(command, args, options) {
  const child = spawn(command, args, { ...options, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
  let text = '';
  let overflow = false;
  const capture = (chunk) => {
    text += chunk.toString();
    if (Buffer.byteLength(text) > outputLimit) {
      overflow = true;
      text = text.slice(-outputLimit);
      stopTree(child.pid);
    }
  };
  child.stdout.on('data', capture);
  child.stderr.on('data', capture);
  return { process: child, overflowed: () => overflow, tail: () => text.slice(-8192) };
}

async function waitFor(url, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  let lastError = '';
  while (Date.now() < deadline) {
    try {
      const response = await fetch(url);
      if (response.ok) return;
      lastError = `HTTP ${response.status}`;
    } catch (error) {
      lastError = String(error);
    }
    await new Promise((resolveWait) => setTimeout(resolveWait, 200));
  }
  throw new Error(`service readiness timed out for ${url}: ${lastError}`);
}

function stopTree(pid) {
  if (!pid) return;
  if (process.platform === 'win32') {
    spawnSync('taskkill', ['/PID', String(pid), '/T', '/F'], { stdio: 'ignore', windowsHide: true });
    return;
  }
  try { process.kill(pid, 'SIGTERM'); } catch { /* already exited */ }
}
