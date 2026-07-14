import { render, screen } from '@testing-library/react';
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

describe('ScratchNodeLibrary', () => {
  it('renders package and node names supplied by APKG templates for every declared role', () => {
    const noop = vi.fn();
    render(<ScratchNodeLibrary
      apkgPath=""
      sessionId="scratch"
      plugins={[plugin]}
      templates={[template, languageTemplate]}
      selectedPluginKey={`${plugin.plugin_id}@${plugin.plugin_version}`}
      busy={false}
      graphEditDisabled={false}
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
    />);

    expect(screen.getAllByText('第三方 OOB 工具包').length).toBeGreaterThan(0);
    expect(screen.getByText('OOB 数据源')).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: '数据源' })).toBeInTheDocument();
    expect(screen.queryByText('Entry')).not.toBeInTheDocument();
  });
});
