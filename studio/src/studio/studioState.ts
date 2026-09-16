export type WorkspaceMode = 'scratch' | 'project';
export type LeftPanelId = 'project' | 'library';
export type RightPanelId = 'inspector' | 'breakpoints' | 'watch' | 'call-stack';
export type BottomPanelId = 'problems' | 'output' | 'plot' | 'history' | 'trace' | 'simulation';
export type ServiceHealth = 'connecting' | 'ready' | 'degraded';
export type PanelAvailability = 'loading' | 'ready' | 'empty' | 'degraded';

export interface StudioAssetTab {
  assetId: string;
  name: string;
  assetType: 'workflow_blueprint' | 'function_blueprint' | 'blueprint_interface' | 'scratch';
  sessionId: string;
  revision: number;
  digest: string;
  dirty?: boolean;
}

export interface StudioBreakpoint {
  id: string;
  nodeId: string;
  boundary: 'before_node' | 'after_node' | 'event';
  enabled: boolean;
  assetId?: string;
}

export interface StudioWatch {
  id: string;
  label: string;
  path: string;
  status: 'pending' | 'committed' | 'unavailable';
  preview?: string;
  digest?: string;
  bytes?: number;
  truncated?: boolean;
  nodeId?: string;
  pinId?: string;
  fieldPath?: string;
}

export interface StudioCallFrame {
  id: string;
  assetId: string;
  callableName: string;
  nodeId?: string;
  callSite?: string;
}

export interface StudioTraceEvent {
  sequence: number;
  channel: string;
  name: string;
  nodeId?: string;
  relativeTimeNs?: number;
  attributes?: Record<string, unknown>;
}

export interface StudioSimulationStatus {
  simulationTimeNs: number;
  processedEvents: number;
  emittedEvents: number;
  pendingEvents: number;
  inputClosed: boolean;
}

export interface StudioProblem {
  id: string;
  severity: 'error' | 'warning' | 'info';
  message: string;
  source?: string;
  nodeId?: string;
  assetId?: string;
  pinId?: string;
  fieldPath?: string;
  callSite?: string;
  suggestion?: string;
}

export interface StudioState {
  workspaceMode: WorkspaceMode;
  leftPanel: LeftPanelId;
  rightPanel: RightPanelId;
  bottomPanel: BottomPanelId;
  bottomDockOpen: boolean;
  openAssets: StudioAssetTab[];
  activeAssetId: string;
  selectedNodeId: string;
  serviceHealth: ServiceHealth;
  breakpoints: StudioBreakpoint[];
  watches: StudioWatch[];
  callStack: StudioCallFrame[];
  traceEvents: StudioTraceEvent[];
  traceAvailability: PanelAvailability;
  simulationStatus: StudioSimulationStatus | null;
  simulationAvailability: PanelAvailability;
  problems: StudioProblem[];
}

export type StudioAction =
  | { type: 'workspace/set-mode'; mode: WorkspaceMode }
  | { type: 'panel/set-left'; panel: LeftPanelId }
  | { type: 'panel/set-right'; panel: RightPanelId }
  | { type: 'panel/set-bottom'; panel: BottomPanelId }
  | { type: 'panel/set-bottom-open'; open: boolean }
  | { type: 'asset/open'; asset: StudioAssetTab }
  | { type: 'asset/activate'; assetId: string }
  | { type: 'asset/close'; assetId: string }
  | { type: 'node/select'; nodeId: string }
  | { type: 'service/set-health'; health: ServiceHealth }
  | { type: 'breakpoint/add'; breakpoint: StudioBreakpoint }
  | { type: 'breakpoint/remove'; breakpointId: string }
  | { type: 'watch/add'; watch: StudioWatch }
  | { type: 'watch/remove'; watchId: string }
  | { type: 'call-stack/set'; frames: StudioCallFrame[] }
  | { type: 'trace/set'; events: StudioTraceEvent[]; availability?: PanelAvailability }
  | { type: 'simulation/set'; status: StudioSimulationStatus | null; availability?: PanelAvailability }
  | { type: 'problems/set'; problems: StudioProblem[] };

export const initialStudioState: StudioState = {
  workspaceMode: 'scratch',
  leftPanel: 'project',
  rightPanel: 'inspector',
  bottomPanel: 'problems',
  bottomDockOpen: true,
  openAssets: [],
  activeAssetId: '',
  selectedNodeId: '',
  serviceHealth: 'connecting',
  breakpoints: [],
  watches: [],
  callStack: [],
  traceEvents: [],
  traceAvailability: 'empty',
  simulationStatus: null,
  simulationAvailability: 'empty',
  problems: [],
};

export function studioReducer(state: StudioState, action: StudioAction): StudioState {
  switch (action.type) {
    case 'workspace/set-mode':
      return { ...state, workspaceMode: action.mode };
    case 'panel/set-left':
      return { ...state, leftPanel: action.panel };
    case 'panel/set-right':
      return { ...state, rightPanel: action.panel };
    case 'panel/set-bottom':
      return { ...state, bottomPanel: action.panel, bottomDockOpen: true };
    case 'panel/set-bottom-open':
      return { ...state, bottomDockOpen: action.open };
    case 'asset/open': {
      const existing = state.openAssets.find((asset) => asset.assetId === action.asset.assetId);
      return {
        ...state,
        workspaceMode: action.asset.assetType === 'scratch' ? 'scratch' : 'project',
        openAssets: existing
          ? state.openAssets.map((asset) => (asset.assetId === action.asset.assetId ? action.asset : asset))
          : [...state.openAssets, action.asset],
        activeAssetId: action.asset.assetId,
      };
    }
    case 'asset/activate':
      return state.openAssets.some((asset) => asset.assetId === action.assetId)
        ? { ...state, activeAssetId: action.assetId }
        : state;
    case 'asset/close': {
      const closingIndex = state.openAssets.findIndex((asset) => asset.assetId === action.assetId);
      if (closingIndex < 0) return state;
      const openAssets = state.openAssets.filter((asset) => asset.assetId !== action.assetId);
      if (state.activeAssetId !== action.assetId) return { ...state, openAssets };
      const nextActive = openAssets[Math.min(closingIndex, openAssets.length - 1)];
      return { ...state, openAssets, activeAssetId: nextActive?.assetId ?? '' };
    }
    case 'node/select':
      return { ...state, selectedNodeId: action.nodeId };
    case 'service/set-health':
      return { ...state, serviceHealth: action.health };
    case 'breakpoint/add':
      return {
        ...state,
        breakpoints: upsertById(state.breakpoints, action.breakpoint),
      };
    case 'breakpoint/remove':
      return {
        ...state,
        breakpoints: state.breakpoints.filter((item) => item.id !== action.breakpointId),
      };
    case 'watch/add':
      return { ...state, watches: upsertById(state.watches, action.watch) };
    case 'watch/remove':
      return { ...state, watches: state.watches.filter((item) => item.id !== action.watchId) };
    case 'call-stack/set':
      return { ...state, callStack: action.frames };
    case 'trace/set':
      return {
        ...state,
        traceEvents: action.events,
        traceAvailability: action.availability ?? (action.events.length > 0 ? 'ready' : 'empty'),
      };
    case 'simulation/set':
      return {
        ...state,
        simulationStatus: action.status,
        simulationAvailability: action.availability ?? (action.status ? 'ready' : 'empty'),
      };
    case 'problems/set':
      return { ...state, problems: action.problems };
    default:
      return state;
  }
}

function upsertById<T extends { id: string }>(items: T[], item: T): T[] {
  const index = items.findIndex((candidate) => candidate.id === item.id);
  if (index < 0) return [...items, item];
  return items.map((candidate) => (candidate.id === item.id ? item : candidate));
}
