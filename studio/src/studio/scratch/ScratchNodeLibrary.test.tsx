import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';

import type { BlueprintNodeTemplate, PluginEntry } from '../../api/client';
import { ScratchNodeLibrary } from './ScratchNodeLibrary';

const plugin: PluginEntry = {
  plugin_id: 'vendor.oob.compute',
  plugin_version: '2.3.0',
  abi_version: 'openocean-stable-abi-v1',
  package_digest: 'sha256:package',
  install_root: 'plugins/vendor.oob.compute/2.3.0',
  generation: 7,
};

const template: BlueprintNodeTemplate = {
  node_template_id: 'vendor.oob.compute@2.3.0:OOB.Source',
  manifest_node_id: 'OOB.Source',
  display_name: 'OOB 数据源',
  plugin_display_name: '第三方 OOB 工具包',
  plugin_id: plugin.plugin_id,
  plugin_version: plugin.plugin_version,
  category: 'source',
  node_role: 'source',
  adapter_source_schema_id: '',
  adapter_target_schema_id: '',
  adapter_lossless: false,
  adapter_deterministic: true,
  adapter_stateful: false,
  adapter_streaming: false,
  sockets: [],
};

const languageTemplate: BlueprintNodeTemplate = {
  ...template,
  node_template_id: 'openocean.language@1::Language.Entry',
  manifest_node_id: 'Language.Entry',
  display_name: 'Entry',
  plugin_display_name: 'OpenOcean Blueprint Language',
  plugin_id: 'openocean.language',
  plugin_version: '1',
  category: 'language',
  node_role: 'algorithm',
};

const flowTemplate: BlueprintNodeTemplate = {
  ...template,
  node_template_id: 'openocean.flow@1:Flow.Entry',
  manifest_node_id: 'Flow.Entry',
  display_name: '入口',
  plugin_display_name: 'OpenOcean 流程',
  plugin_id: 'openocean.flow',
  plugin_version: '1',
  category: 'flow',
  node_role: 'flow',
  activation_mode: 'exec_action',
  flow_node_kind: 'entry',
};

const remainingFlowTemplates: BlueprintNodeTemplate[] = [
  ['Flow.Branch', 'Branch', 'branch'],
  ['Flow.Sequence', 'Sequence', 'sequence'],
  ['Flow.ForEach', 'For Each', 'for_each'],
  ['Flow.While', 'While', 'while'],
  ['Flow.Continue', 'Continue', 'continue'],
  ['Flow.Break', 'Break', 'break'],
  ['Flow.Phi', 'Phi', 'phi'],
  ['Flow.Return', 'Return', 'return'],
].map(([manifestNodeId, displayName, flowNodeKind]) => ({
  ...flowTemplate,
  node_template_id: `openocean.flow@1:${manifestNodeId}`,
  manifest_node_id: manifestNodeId,
  display_name: displayName,
  flow_node_kind: flowNodeKind,
}));

describe('ScratchNodeLibrary', () => {
  it('renders package facts and exposes an explicit Blueprint refresh action', async () => {
    const user = userEvent.setup();
    const noop = vi.fn();
    const onReload = vi.fn();
    render(<ScratchNodeLibrary
      apkgPath=""
      sessionId="scratch"
      plugins={[plugin]}
      templates={[template, languageTemplate, flowTemplate, ...remainingFlowTemplates]}
      selectedPluginKey={`${plugin.plugin_id}@${plugin.plugin_version}`}
      busy={false}
      graphEditDisabled={false}
      executionModel="dataflow"
      onApkgPathChange={noop}
      onSessionIdChange={noop}
      onPluginSelect={noop}
      onUpload={noop}
      onInstall={noop}
      onCreateSession={noop}
      onLoadSample={noop}
      onTemplateAdd={noop}
      onValidate={noop}
      onRunAll={noop}
      onReload={onReload}
      onExecutionModelChange={noop}
    />);

    expect(screen.getByRole('option', { name: /第三方 OOB 工具包/ })).toBeInTheDocument();
    expect(screen.getByText('OOB 数据源')).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: '数据源' })).toBeInTheDocument();
    expect(screen.queryByText('Entry')).not.toBeInTheDocument();
    expect(screen.getByRole('heading', { name: '流程' })).toBeInTheDocument();
    expect(screen.getByText('入口')).toBeInTheDocument();
    for (const name of ['Branch', 'Sequence', 'For Each', 'While', 'Continue', 'Break', 'Phi', 'Return']) {
      expect(screen.getByText(name)).toBeInTheDocument();
    }
    await user.click(screen.getByRole('button', { name: '刷新蓝图' }));
    expect(onReload).toHaveBeenCalledTimes(1);
  });
});
