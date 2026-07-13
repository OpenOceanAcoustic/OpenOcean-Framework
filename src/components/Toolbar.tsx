import { CirclePause, CirclePlay, FileCheck2, Redo2, RotateCcw, Square, Undo2 } from 'lucide-react';

interface ToolbarProps {
  onValidate: () => void;
  onRun: () => void;
  onPause?: () => void;
  onCancel?: () => void;
  onResume?: () => void;
  validateDisabled?: boolean;
  runDisabled?: boolean;
  pauseDisabled?: boolean;
  cancelDisabled?: boolean;
  resumeDisabled?: boolean;
  workspaceLabel?: string;
}

export function Toolbar({
  onValidate,
  onRun,
  onPause,
  onCancel,
  onResume,
  validateDisabled,
  runDisabled,
  pauseDisabled = true,
  cancelDisabled = true,
  resumeDisabled = true,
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
        <button type="button" title="Undo" aria-label="Undo" disabled><Undo2 size={16} /></button>
        <button type="button" title="Redo" aria-label="Redo" disabled><Redo2 size={16} /></button>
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
