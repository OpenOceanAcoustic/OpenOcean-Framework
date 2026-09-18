import { fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import type { ComponentProps } from 'react';
import type { CompositePackageInspection } from '../../api/client';
import { getCompositeDependencyGraph, inspectCompositePackage, inspectPlugin } from '../../api/client';
import { CompositeExplorer, type CompositeView } from './CompositeExplorer';

vi.mock('../../api/client', async (original) => ({
  ...await original<typeof import('../../api/client')>(),
  getCompositeDependencyGraph: vi.fn(), inspectCompositePackage: vi.fn(), inspectPlugin: vi.fn(),
}));
vi.mock('../blueprint/BlueprintCanvas', () => ({
  BlueprintCanvas: (props: ComponentProps<typeof import('../blueprint/BlueprintCanvas').BlueprintCanvas>) =>
    <div aria-label="测试内部画布" data-read-only={props.readOnly}>
      {props.nodes.map((node) => <button key={node.id} aria-pressed={node.selected}
        onDoubleClick={() => props.onNodeDoubleClick?.(node.id)}>{node.id}</button>)}
    </div>,
}));

function view(id: string, children: string[] = []): CompositeView {
  const assetId = `asset-${id}`;
  return {
    inspection: { plugin_id: id, plugin_version: '1.0.0', package_digest: `digest-${id}`,
      root_asset_id: assetId, root_content_digest: 'content', root_execution_digest: 'execution',
      max_call_depth: 64, dependencies: [], public_bindings: [],
      assets: [{ asset_id: assetId, asset_path: `${id}.oobp.json`, asset_type: 'workflow_blueprint',
        content_digest: 'content', execution_digest: 'execution' }],
      asset_documents: { [assetId]: { asset_id: assetId, document: {
        format: 'openocean.blueprint_document', format_version: 1, revision: 1,
        content_digest: 'content', node_payloads: {}, parameters: {},
        graph: { id, nodes: children.map((child) => ({ id: `call-${child}`, plugin_id: child, plugin_version: '1.0.0' })), edges: [] },
      } } },
    },
    dependencyGraph: { root: `${id}@1.0.0`, nodes: [id, ...children].map((plugin) => ({
      plugin_id: plugin, plugin_version: '1.0.0', package_digest: `digest-${plugin}`,
      interface_hash: '', composite: true, dependencies: plugin === id ? children.map((child) => `${child}@1.0.0`) : [],
    })) },
  };
}
const chain = { a: view('a', ['b']), b: view('b', ['c']), c: view('c') };
const baseProps = { nodeTypes: {}, nodeTemplates: [], pluginMetadata: {}, projectAvailable: true, busy: false,
  onClose: vi.fn(), onDerive: vi.fn(), onBuild: vi.fn() };

beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(inspectPlugin).mockImplementation(async (id, version) => ({
    ok: true, plugin_id: id, plugin_version: version, install_root: "",
    package_json: {}, manifest_json: {}, interfaces: [],
  }));
  vi.mocked(inspectCompositePackage).mockImplementation(async (id) => ({ ok: true, inspection: chain[id as keyof typeof chain].inspection }));
  vi.mocked(getCompositeDependencyGraph).mockImplementation(async (id) => ({ ok: true, dependency_graph: chain[id as keyof typeof chain].dependencyGraph }));
});

describe('CompositeExplorer', () => {
  it('navigates actual nested assets, returns through breadcrumbs and derives the displayed package', async () => {
    const user = userEvent.setup();
    render(<CompositeExplorer {...baseProps} initial={chain.a} />);
    expect(screen.getByLabelText('测试内部画布')).toHaveAttribute('data-read-only', 'true');
    await user.dblClick(screen.getByRole('button', { name: 'call-b' }));
    await user.dblClick(await screen.findByRole('button', { name: 'call-c' }));
    await waitFor(() => expect(within(screen.getByRole('navigation')).getAllByRole('button')).toHaveLength(4));
    await user.click(screen.getByRole('button', { name: '派生到当前项目' }));
    expect(baseProps.onDerive).toHaveBeenCalledWith(chain.c.inspection);
    await user.click(screen.getByRole('button', { name: 'b@1.0.0 / asset-b' }));
    expect(screen.getByRole('button', { name: 'call-c' })).toBeVisible();
    await user.click(screen.getByRole('button', { name: 'a@1.0.0 / asset-a' }));
    expect(screen.getByRole('button', { name: 'call-b' })).toBeVisible();
    expect(inspectCompositePackage).toHaveBeenCalledTimes(2);
  });

  it('refuses dependency identity drift and never displays an unlocked graph', async () => {
    vi.mocked(inspectCompositePackage).mockResolvedValue({ ok: true, inspection: { ...chain.b.inspection, package_digest: 'changed' } });
    render(<CompositeExplorer {...baseProps} initial={chain.a} />);
    fireEvent.doubleClick(screen.getByRole('button', { name: 'call-b' }));
    expect(await screen.findByRole('alert')).toHaveTextContent('精确依赖锁不符');
    expect(screen.getByRole('button', { name: 'call-b' })).toBeVisible();
    expect(screen.queryByRole('button', { name: 'call-c' })).not.toBeInTheDocument();
  });

  it('does not manufacture graph contents when old servers return metadata only', () => {
    const inspection: CompositePackageInspection = { ...chain.a.inspection, asset_documents: undefined };
    render(<CompositeExplorer {...baseProps} initial={{ ...chain.a, inspection }} />);
    expect(screen.getByRole('status')).toHaveTextContent('没有返回此资产的内部图');
    expect(screen.queryByLabelText('测试内部画布')).not.toBeInTheDocument();
  });

  it('opens a declared same-package asset and locates a public binding node', async () => {
    const user = userEvent.setup();
    const local = view('a');
    local.inspection.assets.push({ ...local.inspection.assets[0], asset_id: 'asset-function', asset_path: 'function.oobp.json' });
    local.inspection.asset_documents!['asset-function'] = {
      ...local.inspection.asset_documents!['asset-a'], asset_id: 'asset-function',
      document: { ...local.inspection.asset_documents!['asset-a'].document,
        graph: { id: 'function', nodes: [{ id: 'output' }], edges: [] } },
    };
    local.inspection.public_bindings = [{ public_pin_id: 'value', direction: 'output', kind: 'data',
      internal_asset_id: 'asset-function', internal_node_id: 'output', internal_pin_id: 'value' }];
    render(<CompositeExplorer {...baseProps} initial={local} />);
    await user.click(screen.getByRole('button', { name: 'output.value' }));
    expect(screen.getByRole('button', { name: /^output$/ })).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getByRole('button', { name: 'a@1.0.0 / asset-function' })).toBeVisible();
  });

  it('aborts in-flight navigation when returning to an ancestor', async () => {
    let finish!: (value: { ok: boolean; inspection: CompositePackageInspection }) => void;
    vi.mocked(inspectCompositePackage).mockImplementation(() => new Promise((resolve) => { finish = resolve; }));
    render(<CompositeExplorer {...baseProps} initial={chain.a} />);
    fireEvent.doubleClick(screen.getByRole('button', { name: 'call-b' }));
    const signal = vi.mocked(inspectCompositePackage).mock.calls[0][2];
    fireEvent.click(screen.getByRole('button', { name: 'a@1.0.0 / asset-a' }));
    expect(signal?.aborted).toBe(true);
    finish({ ok: true, inspection: chain.b.inspection });
    await waitFor(() => expect(screen.queryByText('正在读取锁定的内部蓝图…')).not.toBeInTheDocument());
    expect(screen.getByRole('button', { name: 'call-b' })).toBeVisible();
  });

  it('locates diagnostics in an already visited nested frame without reloading a mutable authoring graph', async () => {
    const { rerender } = render(<CompositeExplorer {...baseProps} initial={chain.a} />);
    fireEvent.doubleClick(screen.getByRole('button', { name: 'call-b' }));
    await screen.findByRole('button', { name: 'call-c' });
    rerender(<CompositeExplorer {...baseProps} initial={chain.a}
      location={{ assetId: 'asset-b', nodeId: 'call-c', callSite: 'root/call-b' }} />);
    expect(screen.getByRole('button', { name: 'call-c' })).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getAllByTitle('root/call-b')[0]).toBeVisible();
  });
});
