import { Activity, FileJson, PlugZap } from 'lucide-react';
import type { ServiceContract } from '../api/client';

interface InspectorPanelProps {
  contract?: ServiceContract;
  isLoading: boolean;
  error?: Error | null;
}

export function InspectorPanel({ contract, isLoading, error }: InspectorPanelProps) {
  return (
    <aside className="inspector">
      <section className="panel-section">
        <div className="section-title">
          <Activity size={16} />
          <span>Service</span>
        </div>
        <dl className="facts">
          <dt>Status</dt>
          <dd>{isLoading ? 'loading' : error ? 'offline' : 'ready'}</dd>
          <dt>Contract</dt>
          <dd>{contract?.contract_version ?? 'unknown'}</dd>
          <dt>Endpoints</dt>
          <dd>{contract?.endpoints.length ?? 0}</dd>
        </dl>
      </section>

      <section className="panel-section">
        <div className="section-title">
          <PlugZap size={16} />
          <span>Controls</span>
        </div>
        <div className="tag-list">
          {(contract?.run_controls ?? ['validate', 'run', 'pause', 'cancel']).map((item) => (
            <span className="tag" key={item}>
              {item}
            </span>
          ))}
        </div>
      </section>

      <section className="panel-section">
        <div className="section-title">
          <FileJson size={16} />
          <span>Graph</span>
        </div>
        <dl className="facts">
          <dt>Mode</dt>
          <dd>Blueprint</dd>
          <dt>Transport</dt>
          <dd>FastAPI</dd>
          <dt>Runtime</dt>
          <dd>Runner</dd>
        </dl>
      </section>
    </aside>
  );
}
