import { useEffect, useState } from 'react';
import { Plus, Save, Trash2 } from 'lucide-react';

import {
  getProjectAsset,
  updateBlueprintLanguage,
  type BlueprintLanguageContract,
  type FunctionParameter,
  type ProjectAssetEntry,
} from '../../api/client';

function parameterId(): string {
  return globalThis.crypto?.randomUUID?.() ?? `parameter-${Date.now()}-${Math.random().toString(16).slice(2)}`;
}

function emptyContract(asset: ProjectAssetEntry): BlueprintLanguageContract {
  return {
    callable: { kind: 'procedure', signature_id: asset.asset_id, version: 1, parameters: [] },
    state_cells: [], interface_methods: [], interface_bindings: [],
  };
}

function defaultText(parameter: FunctionParameter): string {
  if (parameter.default_value === undefined) return '';
  return JSON.stringify(parameter.default_value);
}

function parseDefault(text: string): unknown {
  if (!text.trim()) return undefined;
  try { return JSON.parse(text); } catch { return text; }
}

export function FunctionContractEditor({ projectId, asset, disabled, onUpdated }: {
  projectId: string;
  asset: ProjectAssetEntry;
  disabled: boolean;
  onUpdated: () => Promise<void> | void;
}) {
  const [language, setLanguage] = useState<BlueprintLanguageContract>(() => emptyContract(asset));
  const [loading, setLoading] = useState(true);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');

  useEffect(() => {
    const controller = new AbortController();
    setLoading(true);
    setError('');
    void getProjectAsset(projectId, asset.asset_id).then((response) => {
      if (!controller.signal.aborted) setLanguage(response.asset.language);
    }).catch((cause: unknown) => {
      if (!controller.signal.aborted) setError(cause instanceof Error ? cause.message : String(cause));
    }).finally(() => {
      if (!controller.signal.aborted) setLoading(false);
    });
    return () => controller.abort();
  }, [asset.asset_id, projectId]);

  const updateParameter = (id: string, patch: Partial<FunctionParameter>) => {
    setLanguage((current) => ({ ...current, callable: { ...current.callable,
      parameters: current.callable.parameters.map((parameter) => parameter.id === id
        ? { ...parameter, ...patch } : parameter),
    } }));
  };
  const addParameter = () => {
    const id = parameterId();
    setLanguage((current) => ({ ...current, callable: { ...current.callable,
      parameters: [...current.callable.parameters, {
        id, direction: 'input', schema_id: 'openocean.json', type_id: 'json', required: false,
      }],
    } }));
  };
  const save = async () => {
    setSaving(true);
    setError('');
    try {
      const next: BlueprintLanguageContract = {
        ...language,
        callable: { ...language.callable, version: language.callable.version + 1 },
        state_cells: language.callable.kind === 'pure_function' ? [] : language.state_cells,
      };
      await updateBlueprintLanguage(projectId, asset.asset_id, next, asset.revision);
      setLanguage(next);
      await onUpdated();
    } catch (cause) {
      setError(cause instanceof Error ? cause.message : String(cause));
    } finally {
      setSaving(false);
    }
  };

  return <section className="function-contract-editor" aria-label="函数接口编辑器">
    <header><strong>函数接口</strong><span>签名 v{language.callable.version}</span></header>
    {loading ? <div className="studio-inline-empty">正在读取函数契约…</div> : <>
      <label><span>调用类型</span><select aria-label="调用类型" disabled={disabled || saving}
        value={language.callable.kind} onChange={(event) => setLanguage((current) => ({
          ...current, callable: { ...current.callable,
            kind: event.target.value as 'pure_function' | 'procedure',
          },
        }))}>
        <option value="pure_function">纯函数</option>
        <option value="procedure">过程</option>
      </select></label>
      <label><span>签名 ID</span><input aria-label="签名 ID" disabled={disabled || saving}
        value={language.callable.signature_id} onChange={(event) => setLanguage((current) => ({
          ...current, callable: { ...current.callable, signature_id: event.target.value },
        }))} /></label>
      <div className="function-parameter-list">
        {language.callable.parameters.map((parameter) => <div className="function-parameter-row" key={parameter.id}>
          <input aria-label="参数 ID" title="稳定参数 ID" disabled={disabled || saving}
            value={parameter.id} onChange={(event) => updateParameter(parameter.id, { id: event.target.value })} />
          <select aria-label={`${parameter.id} 方向`} disabled={disabled || saving} value={parameter.direction}
            onChange={(event) => updateParameter(parameter.id, { direction: event.target.value as 'input' | 'output' })}>
            <option value="input">输入</option><option value="output">输出</option>
          </select>
          <input aria-label={`${parameter.id} schema`} placeholder="schema" disabled={disabled || saving}
            value={parameter.schema_id} onChange={(event) => updateParameter(parameter.id, { schema_id: event.target.value })} />
          <input aria-label={`${parameter.id} type`} placeholder="type" disabled={disabled || saving}
            value={parameter.type_id} onChange={(event) => updateParameter(parameter.id, { type_id: event.target.value })} />
          {parameter.direction === 'input' ? <input aria-label={`${parameter.id} 默认值`} placeholder="默认值（JSON）"
            disabled={disabled || saving} defaultValue={defaultText(parameter)}
            onBlur={(event) => updateParameter(parameter.id, { default_value: parseDefault(event.target.value) })} /> : null}
          <label className="function-parameter-required"><input type="checkbox" disabled={disabled || saving}
            checked={parameter.required} onChange={(event) => updateParameter(parameter.id, { required: event.target.checked })} />必填</label>
          <button type="button" aria-label={`删除参数 ${parameter.id}`} disabled={disabled || saving}
            onClick={() => setLanguage((current) => ({ ...current, callable: { ...current.callable,
              parameters: current.callable.parameters.filter((item) => item.id !== parameter.id),
            } }))}><Trash2 size={13} /></button>
        </div>)}
      </div>
      <div className="function-contract-actions">
        <button type="button" disabled={disabled || saving} onClick={addParameter}><Plus size={13} />添加参数</button>
        <button type="button" disabled={disabled || saving || !language.callable.signature_id}
          onClick={() => void save()}><Save size={13} />保存接口</button>
      </div>
    </>}
    {error ? <div className="studio-error" role="alert">{error}</div> : null}
  </section>;
}
