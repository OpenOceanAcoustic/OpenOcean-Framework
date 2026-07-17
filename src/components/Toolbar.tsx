import { Bug, CirclePause, CirclePlay, FileCheck2, Redo2, RotateCcw, SkipForward, Square, StepForward, Undo2 } from 'lucide-react';
import { PRODUCT_VERSION } from '../productVersion';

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
  workspaceLabel = '临时工作区',
}: ToolbarProps) {
  return (
    <div className="toolbar">
      <div className="brand">
        <span className="brand-mark">OO</span>
        <span>OpenOcean 蓝图工作台</span>
        <span className="workspace-label">{workspaceLabel}</span>
        <span className="product-version">v{PRODUCT_VERSION}</span>
      </div>
      <div className="toolbar-actions">
        <button type="button" title="撤销" aria-label="撤销" onClick={onUndo} disabled={undoDisabled}><Undo2 size={16} /></button>
        <button type="button" title="重做" aria-label="重做" onClick={onRedo} disabled={redoDisabled}><Redo2 size={16} /></button>
        <button type="button" title="校验" onClick={onValidate} disabled={validateDisabled}>
          <FileCheck2 size={17} />
          <span>校验</span>
        </button>
        <button className="primary" type="button" title="运行" onClick={onRun} disabled={runDisabled}>
          <CirclePlay size={17} />
          <span>运行</span>
        </button>
        <button type="button" title="暂停" aria-label="暂停" onClick={onPause} disabled={pauseDisabled}>
          <CirclePause size={17} />
        </button>
        <button type="button" title="启动调试运行" onClick={onDebug} disabled={debugDisabled}><Bug size={16} /><span>调试</span></button>
        <button type="button" title="继续" aria-label="调试继续" onClick={onDebugContinue} disabled={debugControlDisabled}><CirclePlay size={15} /></button>
        <button type="button" title="单步进入" aria-label="单步进入" onClick={onStepInto} disabled={debugControlDisabled}><StepForward size={15} /></button>
        <button type="button" title="单步跳过" aria-label="单步跳过" onClick={onStepOver} disabled={debugControlDisabled}><SkipForward size={15} /></button>
        <button type="button" title="单步事件" aria-label="单步事件" onClick={onStepEvent} disabled={debugControlDisabled}><RotateCcw size={15} /></button>
        <button type="button" title="取消" aria-label="取消" onClick={onCancel} disabled={cancelDisabled}>
          <Square size={15} />
        </button>
        <button type="button" title="恢复" aria-label="恢复" onClick={onResume} disabled={resumeDisabled}>
          <RotateCcw size={16} />
        </button>
      </div>
    </div>
  );
}
