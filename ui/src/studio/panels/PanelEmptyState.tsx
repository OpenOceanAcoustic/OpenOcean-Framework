import type { ReactNode } from 'react';

export function PanelEmptyState({ title, detail, icon }: { title: string; detail: string; icon?: ReactNode }) {
  return (
    <div className="studio-empty-state" role="status">
      {icon ? <span className="studio-empty-icon">{icon}</span> : null}
      <strong>{title}</strong>
      <span>{detail}</span>
    </div>
  );
}
