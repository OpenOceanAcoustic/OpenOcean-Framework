import { X } from 'lucide-react';

export interface NodeDeleteAction {
  onDelete?: (nodeId: string) => void;
  deleteDisabled?: boolean;
}

export function NodeDeleteButton({
  nodeId,
  label,
  action,
}: {
  nodeId: string;
  label: string;
  action: NodeDeleteAction;
}) {
  return (
    <button
      type="button"
      className="node-delete-button nodrag nopan"
      aria-label={`删除节点 ${label}`}
      title="删除节点"
      disabled={action.deleteDisabled || !action.onDelete}
      onClick={(event) => {
        event.stopPropagation();
        action.onDelete?.(nodeId);
      }}
    >
      <X size={13} aria-hidden="true" />
    </button>
  );
}
