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
const fixture = process.env.OPENOCEAN_E2E_FIXTURE ?? 'oob';
if (!['oob', 'raymode', 'core-chain'].includes(fixture)) throw new Error(`unknown real E2E fixture: ${fixture}`);
const suffix = process.platform === 'win32' ? '.exe' : '';
const builder = process.env.OPENOCEAN_PLUGIN_BUILDER
  ?? resolve(repoRoot, `bin/gcc-debug/builder/openocean_plugin_builder${suffix}`);
const mockWorker = process.env.OPENOCEAN_MOCK_WORKER
  ?? resolve(repoRoot, `build/gcc-debug/cpp/oo_process_pool_mock_worker${suffix}`);
const coreChainApkg = resolve(workspace, 'fixtures/core-chain.apkg');
const oobPluginDist = process.env.OPENOCEAN_RAYMODE_PLUGIN_DIST ?? process.env.OPENOCEAN_OOB_PLUGIN_DIST
  ?? resolve(repoRoot, '../OpenOcean-Framework-Plugin-Bellhop/dist');

// Validate external inputs before resetting an owned test workspace.
await access(appHost);
await access(builder);
if (fixture !== 'core-chain') await access(oobPluginDist);
else await access(mockWorker);
assertTestWorkspace(workspace);
await rm(workspace, { recursive: true, force: true });
await mkdir(workspace, { recursive: true });
if (fixture === 'core-chain') {
  await mkdir(resolve(workspace, 'fixtures'), { recursive: true });
  const result = spawnSync(builder, ['core-chain', '--output', coreChainApkg, '--worker', mockWorker],
    { encoding: 'utf8', timeout: 30_000 });
  if (result.status !== 0) throw new Error(`real CoreChain fixture build failed: ${result.stderr}`);
}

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
  OPENOCEAN_PLUGIN_BUILDER: builder,
  OPENOCEAN_CORE_CHAIN_APKG: coreChainApkg,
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

  const playwrightCommand = [process.execPath, [
    resolve(distributionRoot, 'node_modules/@playwright/test/cli.js'), 'test',
    process.env.OPENOCEAN_E2E_SPEC ?? (fixture === 'core-chain'
      ? 'nested-core-chain.spec.ts' : fixture === 'raymode' ? 'raymode-visual-closure.spec.ts' : '(?:oob|flow-palette-authoring).*\\.spec\\.ts'),
    ...(process.env.OPENOCEAN_E2E_GREP ? ['--grep', process.env.OPENOCEAN_E2E_GREP] : []),
    '--config', 'playwright.real.config.ts',
  ]];
  exitCode = await new Promise((resolveExit, reject) => {
    const child = spawn(playwrightCommand[0], playwrightCommand[1], {
      cwd: distributionRoot,
      env: {
        ...env,
        PBE08_E2E_BASE_URL: uiBase,
        PBE08_E2E_WORKSPACE: workspace.replaceAll('\\', '/'),
        OPENOCEAN_OOB_PLUGIN_DIST: oobPluginDist.replaceAll('\\', '/'),
        OPENOCEAN_RAYMODE_PLUGIN_DIST: oobPluginDist.replaceAll('\\', '/'),
      },
      stdio: 'inherit',
    });
    child.once('error', reject);
    child.once('exit', (code) => resolveExit(code ?? 1));
  });
} finally {
  for (const service of services.reverse()) {
    // Give FastAPI's lifespan hook time to close AppHost and drain its workers
    // before terminating any residual descendants in the owned process group.
    if (process.platform === 'win32') stopTree(service.process.pid);
    else { try { service.process.kill('SIGTERM'); } catch { /* already exited */ } }
    await Promise.race([
      new Promise((done) => service.process.exitCode !== null ? done() : service.process.once('exit', done)),
      new Promise((done) => setTimeout(done, 5000)),
    ]);
    stopTree(service.process.pid, 'SIGKILL');
  }
  for (const service of services) {
    if (service.overflowed()) {
      process.stderr.write(`service output exceeded ${outputLimit} bytes\n`);
      exitCode = 1;
    }
    if (exitCode !== 0) process.stderr.write(service.tail());
  }
  if (exitCode === 0 && process.env.OPENOCEAN_E2E_KEEP_WORKSPACE !== '1') await rm(workspace, { recursive: true, force: true });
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
  const child = spawn(command, args, { ...options, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true, detached: process.platform !== 'win32' });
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

function stopTree(pid, signal = 'SIGTERM') {
  if (!pid) return;
  if (process.platform === 'win32') {
    spawnSync('taskkill', ['/PID', String(pid), '/T', '/F'], { stdio: 'ignore', windowsHide: true });
    return;
  }
  try { process.kill(-pid, signal); } catch { /* already exited */ }
}
