import { CirclePause, CirclePlay, FileCheck2, RotateCcw, Square } from 'lucide-react';

interface ToolbarProps {
  onValidate: () => void;
  onRun: () => void;
  validateDisabled?: boolean;
  runDisabled?: boolean;
}

export function Toolbar({ onValidate, onRun, validateDisabled, runDisabled }: ToolbarProps) {
  return (
    <header className="toolbar">
      <div className="brand">
        <span className="brand-mark">OO</span>
        <span>OpenOcean Studio</span>
      </div>
      <div className="toolbar-actions">
        <button type="button" title="Validate" onClick={onValidate} disabled={validateDisabled}>
          <FileCheck2 size={17} />
          <span>Validate</span>
        </button>
        <button className="primary" type="button" title="Run" onClick={onRun} disabled={runDisabled}>
          <CirclePlay size={17} />
          <span>Run</span>
        </button>
        <button type="button" title="Pause" disabled>
          <CirclePause size={17} />
        </button>
        <button type="button" title="Cancel" disabled>
          <Square size={15} />
        </button>
        <button type="button" title="Resume" disabled>
          <RotateCcw size={16} />
        </button>
      </div>
    </header>
  );
}
