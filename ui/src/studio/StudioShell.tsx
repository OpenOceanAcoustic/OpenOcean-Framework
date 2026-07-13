import { useState, type ReactNode } from 'react';
import {
  Activity,
  Braces,
  Boxes,
  Bug,
  ChevronDown,
  CircleAlert,
  Clock3,
  Eye,
  FileClock,
  FolderTree,
  ListTree,
  PanelBottomClose,
  PanelBottomOpen,
  ScrollText,
  TerminalSquare,
  X,
} from 'lucide-react';
import { Panel, PanelGroup, PanelResizeHandle } from 'react-resizable-panels';

import { useStudio } from './StudioContext';
import type { BottomPanelId, LeftPanelId, RightPanelId } from './studioState';

interface StudioShellProps {
  commandBar: ReactNode;
  projectExplorer: ReactNode;
  nodeLibrary: ReactNode;
  editor: ReactNode;
  inspector: ReactNode;
  breakpoints: ReactNode;
  watch: ReactNode;
  callStack: ReactNode;
  problems: ReactNode;
  output: ReactNode;
  history: ReactNode;
  trace: ReactNode;
  simulation: ReactNode;
}

const leftTabs: Array<{ id: LeftPanelId; label: string; icon: typeof FolderTree }> = [
  { id: 'project', label: 'Project Explorer', icon: FolderTree },
  { id: 'library', label: 'Node Library', icon: Boxes },
];

const rightTabs: Array<{ id: RightPanelId; label: string; icon: typeof Braces }> = [
  { id: 'inspector', label: 'Inspector', icon: Braces },
  { id: 'breakpoints', label: 'Breakpoints', icon: Bug },
  { id: 'watch', label: 'Watch', icon: Eye },
  { id: 'call-stack', label: 'Call Stack', icon: ListTree },
];

const bottomTabs: Array<{ id: BottomPanelId; label: string; icon: typeof CircleAlert }> = [
  { id: 'problems', label: 'Problems', icon: CircleAlert },
  { id: 'output', label: 'Output', icon: TerminalSquare },
  { id: 'history', label: 'History', icon: FileClock },
  { id: 'trace', label: 'Trace', icon: Activity },
  { id: 'simulation', label: 'Simulation', icon: Clock3 },
];

export function StudioShell(props: StudioShellProps) {
  const { state, dispatch } = useStudio();
  const [mobileDrawer, setMobileDrawer] = useState<'left' | 'right' | null>(null);
  const leftLabel = leftTabs.find((tab) => tab.id === state.leftPanel)?.label ?? 'Project Explorer';
  const rightLabel = rightTabs.find((tab) => tab.id === state.rightPanel)?.label ?? 'Inspector';
  const bottomLabel = bottomTabs.find((tab) => tab.id === state.bottomPanel)?.label ?? 'Problems';

  return (
    <div className="studio-shell">
      <header className="studio-command-bar" aria-label="Studio command bar">
        {props.commandBar}
        <nav className="studio-mobile-actions" aria-label="Mobile workspace panels">
          <button
            type="button"
            aria-label="Open project drawer"
            title="Project and node library"
            onClick={() => setMobileDrawer((current) => current === 'left' ? null : 'left')}
          >
            <FolderTree size={17} />
          </button>
          <button
            type="button"
            aria-label="Open details drawer"
            title="Inspector and debug panels"
            onClick={() => setMobileDrawer((current) => current === 'right' ? null : 'right')}
          >
            <Braces size={17} />
          </button>
        </nav>
      </header>
      {mobileDrawer ? (
        <>
          <button
            className="studio-mobile-scrim"
            type="button"
            aria-label="Close workspace drawer"
            onClick={() => setMobileDrawer(null)}
          />
          <aside
            className={`studio-mobile-drawer studio-mobile-drawer-${mobileDrawer}`}
            aria-label={mobileDrawer === 'left' ? 'Mobile project drawer' : 'Mobile details drawer'}
          >
            <div className="studio-mobile-drawer-heading">
              <strong>{mobileDrawer === 'left' ? leftLabel : rightLabel}</strong>
              <button type="button" aria-label="Close workspace drawer" onClick={() => setMobileDrawer(null)}>
                <X size={16} />
              </button>
            </div>
            {mobileDrawer === 'left' ? (
              <>
                <nav className="studio-mobile-drawer-tabs" aria-label="Mobile workspace views">
                  {leftTabs.map((tab) => (
                    <button
                      key={tab.id}
                      type="button"
                      className={state.leftPanel === tab.id ? 'active' : ''}
                      onClick={() => dispatch({ type: 'panel/set-left', panel: tab.id })}
                    >
                      <tab.icon size={15} />
                      <span>{tab.label}</span>
                    </button>
                  ))}
                </nav>
                <div className="studio-mobile-drawer-content">
                  {state.leftPanel === 'project' ? props.projectExplorer : props.nodeLibrary}
                </div>
              </>
            ) : (
              <>
                <nav className="studio-mobile-drawer-tabs" aria-label="Mobile detail views">
                  {rightTabs.map((tab) => (
                    <button
                      key={tab.id}
                      type="button"
                      className={state.rightPanel === tab.id ? 'active' : ''}
                      onClick={() => dispatch({ type: 'panel/set-right', panel: tab.id })}
                    >
                      <tab.icon size={15} />
                      <span>{tab.label}</span>
                    </button>
                  ))}
                </nav>
                <div className="studio-mobile-drawer-content">{rightContent(state.rightPanel, props)}</div>
              </>
            )}
          </aside>
        </>
      ) : null}
      <PanelGroup className="studio-workspace" direction="vertical" autoSaveId="openocean-studio-vertical">
        <Panel defaultSize={74} minSize={45}>
          <PanelGroup direction="horizontal" autoSaveId="openocean-studio-horizontal">
            <Panel defaultSize={18} minSize={12} maxSize={32} collapsible>
              <aside className="studio-sidebar studio-sidebar-left" aria-label={leftLabel}>
                <nav className="studio-activity-bar" aria-label="Workspace views">
                  {leftTabs.map((tab) => (
                    <IconTab
                      key={tab.id}
                      active={state.leftPanel === tab.id}
                      label={tab.label}
                      icon={tab.icon}
                      onClick={() => dispatch({ type: 'panel/set-left', panel: tab.id })}
                    />
                  ))}
                </nav>
                <section className="studio-sidebar-content">
                  <PanelHeading icon={state.leftPanel === 'project' ? FolderTree : Boxes} title={leftLabel} />
                  {state.leftPanel === 'project' ? props.projectExplorer : props.nodeLibrary}
                </section>
              </aside>
            </Panel>
            <ResizeHandle orientation="vertical" />
            <Panel defaultSize={60} minSize={38}>
              <main className="studio-editor" aria-label="Blueprint workspace">
                <AssetTabs />
                <div className="studio-editor-content">{props.editor}</div>
              </main>
            </Panel>
            <ResizeHandle orientation="vertical" />
            <Panel defaultSize={22} minSize={16} maxSize={36} collapsible>
              <aside className="studio-sidebar studio-sidebar-right" aria-label={rightLabel}>
                <nav className="studio-panel-tabs studio-panel-tabs-compact" aria-label="Detail views">
                  {rightTabs.map((tab) => {
                    const Icon = tab.icon;
                    return (
                      <button
                        key={tab.id}
                        type="button"
                        aria-label={tab.label}
                        title={tab.label}
                        className={state.rightPanel === tab.id ? 'active' : ''}
                        onClick={() => dispatch({ type: 'panel/set-right', panel: tab.id })}
                      >
                        <Icon size={15} />
                      </button>
                    );
                  })}
                </nav>
                <PanelHeading icon={rightTabs.find((tab) => tab.id === state.rightPanel)?.icon ?? Braces} title={rightLabel} />
                <div className="studio-sidebar-scroll">{rightContent(state.rightPanel, props)}</div>
              </aside>
            </Panel>
          </PanelGroup>
        </Panel>
        {state.bottomDockOpen ? <ResizeHandle orientation="horizontal" /> : null}
        <Panel
          defaultSize={state.bottomDockOpen ? 26 : 4}
          minSize={state.bottomDockOpen ? 14 : 4}
          maxSize={45}
          collapsible
          collapsedSize={4}
        >
          <section className="studio-bottom-dock" aria-label={bottomLabel}>
            <div className="studio-bottom-tabs">
              <nav className="studio-panel-tabs" aria-label="Bottom panels">
                {bottomTabs.map((tab) => {
                  const Icon = tab.icon;
                  return (
                    <button
                      key={tab.id}
                      type="button"
                      aria-label={tab.label}
                      className={state.bottomPanel === tab.id ? 'active' : ''}
                      onClick={() => dispatch({ type: 'panel/set-bottom', panel: tab.id })}
                    >
                      <Icon size={14} />
                      <span>{tab.label}</span>
                    </button>
                  );
                })}
              </nav>
              <button
                className="studio-icon-button"
                type="button"
                aria-label={state.bottomDockOpen ? 'Collapse bottom panel' : 'Expand bottom panel'}
                title={state.bottomDockOpen ? 'Collapse bottom panel' : 'Expand bottom panel'}
                onClick={() => dispatch({ type: 'panel/set-bottom-open', open: !state.bottomDockOpen })}
              >
                {state.bottomDockOpen ? <PanelBottomClose size={15} /> : <PanelBottomOpen size={15} />}
              </button>
            </div>
            {state.bottomDockOpen ? (
              <div className="studio-bottom-content">{bottomContent(state.bottomPanel, props)}</div>
            ) : null}
          </section>
        </Panel>
      </PanelGroup>
    </div>
  );
}

function AssetTabs() {
  const { state, dispatch } = useStudio();
  return (
    <div className="studio-asset-tabs" role="tablist" aria-label="Open blueprint assets">
      {state.openAssets.length === 0 ? (
        <div className="studio-tab-placeholder">
          <ScrollText size={14} />
          <span>No asset open</span>
        </div>
      ) : (
        state.openAssets.map((asset) => (
          <div className={state.activeAssetId === asset.assetId ? 'studio-asset-tab active' : 'studio-asset-tab'} key={asset.assetId}>
            <button
              type="button"
              role="tab"
              data-session-id={asset.sessionId}
              aria-label={asset.name}
              aria-selected={state.activeAssetId === asset.assetId}
              onClick={() => dispatch({ type: 'asset/activate', assetId: asset.assetId })}
            >
              <span className="asset-type-mark">{asset.assetType === 'function_blueprint' ? 'F' : asset.assetType === 'blueprint_interface' ? 'I' : 'W'}</span>
              <span>{asset.name}</span>
              {asset.dirty ? <span className="dirty-mark">*</span> : null}
            </button>
            {asset.assetType !== 'scratch' ? (
              <button
                className="studio-tab-close"
                type="button"
                aria-label={`Close ${asset.name}`}
                title={`Close ${asset.name}`}
                onClick={() => dispatch({ type: 'asset/close', assetId: asset.assetId })}
              >
                <X size={13} />
              </button>
            ) : null}
          </div>
        ))
      )}
      <span className={`studio-health studio-health-${state.serviceHealth}`}>
        {state.serviceHealth === 'ready' ? 'Engine ready' : state.serviceHealth === 'degraded' ? 'Engine degraded' : 'Connecting'}
      </span>
    </div>
  );
}

function IconTab({
  active,
  label,
  icon: Icon,
  onClick,
}: {
  active: boolean;
  label: string;
  icon: typeof FolderTree;
  onClick: () => void;
}) {
  return (
    <button type="button" className={active ? 'active' : ''} aria-label={label} title={label} onClick={onClick}>
      <Icon size={18} />
    </button>
  );
}

function PanelHeading({ icon: Icon, title }: { icon: typeof FolderTree; title: string }) {
  return (
    <div className="studio-panel-heading">
      <Icon size={15} />
      <strong>{title}</strong>
    </div>
  );
}

function ResizeHandle({ orientation }: { orientation: 'vertical' | 'horizontal' }) {
  return <PanelResizeHandle className={`studio-resize-handle studio-resize-${orientation}`} />;
}

function rightContent(panel: RightPanelId, props: StudioShellProps): ReactNode {
  if (panel === 'breakpoints') return props.breakpoints;
  if (panel === 'watch') return props.watch;
  if (panel === 'call-stack') return props.callStack;
  return props.inspector;
}

function bottomContent(panel: BottomPanelId, props: StudioShellProps): ReactNode {
  if (panel === 'output') return props.output;
  if (panel === 'history') return props.history;
  if (panel === 'trace') return props.trace;
  if (panel === 'simulation') return props.simulation;
  return props.problems;
}
