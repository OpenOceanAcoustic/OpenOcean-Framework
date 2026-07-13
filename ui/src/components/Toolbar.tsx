import { Bug, CirclePause, CirclePlay, FileCheck2, Redo2, RotateCcw, SkipForward, Square, StepForward, Undo2 } from 'lucide-react';

interface ToolbarProps {
  onValidate: () => void;
  onRun: () => void;
  onPause?: () => void;
  onCancel?: () => void;
  onResume?: () => void;
  onUndo?: () => void;
  onRedo?: () => void;
  onDebug?: () => void;
  onDebugContinue?: () => void;
  onStepInto?: () => void;
  onStepOver?: () => void;
  onStepEvent?: () => void;
  validateDisabled?: boolean;
  runDisabled?: boolean;
  pauseDisabled?: boolean;
  cancelDisabled?: boolean;
  resumeDisabled?: boolean;
  undoDisabled?: boolean;
  redoDisabled?: boolean;
  debugDisabled?: boolean;
  debugControlDisabled?: boolean;
  workspaceLabel?: string;
}

export function Toolbar({
  onValidate,
  onRun,
  onPause,
  onCancel,
  onResume,
  onUndo,
  onRedo,
  onDebug,
  onDebugContinue,
  onStepInto,
  onStepOver,
  onStepEvent,
  validateDisabled,
  runDisabled,
  pauseDisabled = true,
  cancelDisabled = true,
  resumeDisabled = true,
  undoDisabled = true,
  redoDisabled = true,
  debugDisabled = true,
  debugControlDisabled = true,
  workspaceLabel = 'Scratch Workspace',
}: ToolbarProps) {
  return (
    <div className="toolbar">
      <div className="brand">
        <span className="brand-mark">OO</span>
        <span>OpenOcean Studio</span>
        <span className="workspace-label">{workspaceLabel}</span>
      </div>
      <div className="toolbar-actions">
        <button type="button" title="Undo" aria-label="Undo" onClick={onUndo} disabled={undoDisabled}><Undo2 size={16} /></button>
        <button type="button" title="Redo" aria-label="Redo" onClick={onRedo} disabled={redoDisabled}><Redo2 size={16} /></button>
        <button type="button" title="Validate" onClick={onValidate} disabled={validateDisabled}>
          <FileCheck2 size={17} />
          <span>Validate</span>
        </button>
        <button className="primary" type="button" title="Run" onClick={onRun} disabled={runDisabled}>
          <CirclePlay size={17} />
          <span>Run</span>
        </button>
        <button type="button" title="Pause" aria-label="Pause" onClick={onPause} disabled={pauseDisabled}>
          <CirclePause size={17} />
        </button>
        <button type="button" title="Start Debug Run" onClick={onDebug} disabled={debugDisabled}><Bug size={16} /><span>Debug</span></button>
        <button type="button" title="Continue" aria-label="Debug Continue" onClick={onDebugContinue} disabled={debugControlDisabled}><CirclePlay size={15} /></button>
        <button type="button" title="Step Into" aria-label="Step Into" onClick={onStepInto} disabled={debugControlDisabled}><StepForward size={15} /></button>
        <button type="button" title="Step Over" aria-label="Step Over" onClick={onStepOver} disabled={debugControlDisabled}><SkipForward size={15} /></button>
        <button type="button" title="Step Event" aria-label="Step Event" onClick={onStepEvent} disabled={debugControlDisabled}><RotateCcw size={15} /></button>
        <button type="button" title="Cancel" aria-label="Cancel" onClick={onCancel} disabled={cancelDisabled}>
          <Square size={15} />
        </button>
        <button type="button" title="Resume" aria-label="Resume" onClick={onResume} disabled={resumeDisabled}>
          <RotateCcw size={16} />
        </button>
      </div>
    </div>
  );
}
