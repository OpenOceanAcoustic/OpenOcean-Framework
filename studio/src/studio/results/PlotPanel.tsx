import { useEffect, useMemo, useRef, useState } from 'react';
import { ChartNoAxesCombined } from 'lucide-react';

import { getOutputPreview } from '../../api/client';
import { PanelEmptyState } from '../panels/PanelEmptyState';
import type { SnapshotSummary } from '../scratch/scratchModel';
import { cellBoundaries, parseScalarGrid, sampleIndices, type ScalarGrid } from './scalarGrid';

export function PlotPanel({ runId, outputs }: { runId: string; outputs: SnapshotSummary['outputs'] }) {
  const available = outputs.filter(output => output.preview);
  const [selected, setSelected] = useState('');
  const output = available.find(item => item.id === selected) ?? available[0];
  const requestKey = `${runId}:${output?.id}:${output?.digest}`;
  const [loaded, setLoaded] = useState<{ key: string; grid?: ScalarGrid; error?: string }>();
  useEffect(() => {
    if (!output || !runId) return;
    const controller = new AbortController();
    let current = true;
    void getOutputPreview(runId, output.id, controller.signal).then(response => {
      const grid = parseScalarGrid(response.data);
      if (current) setLoaded({ key: requestKey, grid });
    }).catch(error => { if (current) setLoaded({ key: requestKey, error: error instanceof Error ? error.message : String(error) }); });
    return () => { current = false; controller.abort(); };
  }, [runId, output?.id, output?.digest, requestKey]);
  if (!runId) {
    return <PanelEmptyState icon={<ChartNoAxesCombined size={18} />} title="尚无可绘制的运行" detail="运行工作流后，可展示的结果会在此独立绘制。" />;
  }
  if (!output) {
    return <PanelEmptyState icon={<ChartNoAxesCombined size={18} />} title="当前运行没有可绘制结果" detail="只有声明 openocean.scalar-grid.v1 展示格式的输出会出现在绘图控件中。" />;
  }
  const current = loaded?.key === requestKey ? loaded : undefined;
  return <section className="plot-panel" aria-label="绘图控件">
    <div className="plot-panel-toolbar">
      <label>数据输出 <select value={output.id} onChange={event => setSelected(event.target.value)}>
        {available.map(item => <option key={item.id} value={item.id}>{item.id}</option>)}
      </select></label>
      <span>{available.length} 个可绘制输出</span>
    </div>
    <div className="plot-panel-content">
      {current?.error ? <p role="alert">{current.error}</p> : current?.grid ? <GridCanvas key={requestKey} grid={current.grid} /> : <p>正在读取已保存的结果…</p>}
    </div>
  </section>;
}
function GridCanvas({ grid }: { grid: ScalarGrid }) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const [hover, setHover] = useState('');
  const presentation = useMemo(() => {
    const columns = sampleIndices(grid.x.values.length);
    const rows = sampleIndices(grid.y.values.length);
    const x = cellBoundaries(columns.map(i => grid.x.values[i]));
    const y = cellBoundaries(rows.map(i => grid.y.values[i]));
    let min = Infinity, max = -Infinity, invalid = 0;
    grid.values.forEach((v, i) => { if (grid.valid[i]) { min = Math.min(min, v); max = Math.max(max, v); } else invalid++; });
    return { columns, rows, x, y, min, max, invalid };
  }, [grid]);
  useEffect(() => {
    const context = canvas.current?.getContext('2d');
    if (!context) return;
    context.clearRect(0, 0, 640, 320);
    presentation.rows.forEach((row, y) => presentation.columns.forEach((column, x) => {
      const index = row * grid.x.values.length + column;
      const span = presentation.max - presentation.min;
      const fraction = presentation.max === presentation.min ? 0.5 : Number.isFinite(span)
        ? (grid.values[index] - presentation.min) / span
        : (grid.values[index] / 2 - presentation.min / 2) / (presentation.max / 2 - presentation.min / 2);
      context.fillStyle = grid.valid[index] ? `hsl(${240 * (1 - fraction)} 75% 48%)` : '#888888';
      context.fillRect(presentation.x[x] * 640, presentation.y[y] * 320,
        (presentation.x[x + 1] - presentation.x[x]) * 640 + 0.5,
        (presentation.y[y + 1] - presentation.y[y]) * 320 + 0.5);
    }));
  }, [grid, presentation]);
  const axis = (a: ScalarGrid['x']) => `${a.label} [${a.unit || '无量纲'}]：${a.values[0]} → ${a.values.at(-1)}`;
  const sampled = presentation.columns.length !== grid.x.values.length || presentation.rows.length !== grid.y.values.length;
  return <figure className="plot-grid">
    <figcaption>{grid.title ?? grid.value.label}</figcaption>
    <div>{axis(grid.y)}（上 → 下）</div>
    <canvas ref={canvas} width={640} height={320} role="img" aria-label={`${grid.value.label} 网格；灰色为无效数据`}
      onMouseMove={event => {
        const bounds = event.currentTarget.getBoundingClientRect();
        const x = Math.max(0, presentation.x.findIndex(v => v > Math.max(0, Math.min(1 - Number.EPSILON, (event.clientX - bounds.left) / bounds.width))) - 1);
        const y = Math.max(0, presentation.y.findIndex(v => v > Math.max(0, Math.min(1 - Number.EPSILON, (event.clientY - bounds.top) / bounds.height))) - 1);
        const column = presentation.columns[x], row = presentation.rows[y], i = row * grid.x.values.length + column;
        setHover(`${grid.x.label}=${grid.x.values[column]} ${grid.x.unit}; ${grid.y.label}=${grid.y.values[row]} ${grid.y.unit}; ${grid.valid[i] ? `${grid.values[i]} ${grid.value.unit}` : '无效数据'}`);
      }} onMouseLeave={() => setHover('')} />
    <div>{axis(grid.x)}（左 → 右）</div>
    <div>{grid.value.label} [{grid.value.unit || '无量纲'}]：{Number.isFinite(presentation.min) ? `${presentation.min}（蓝） → ${presentation.max}（红）` : '没有有效数据'}；灰色无效点 {presentation.invalid}</div>
    <div>参考：{grid.value.reference || '未指定'}</div>
    <div>{grid.x.values.length} × {grid.y.values.length} 个数据点{sampled ? `；抽样预览 ${presentation.columns.length} × ${presentation.rows.length}，未插值` : '；完整采样'}</div>
    <output>{hover || '移动指针查看采样值'}</output>
  </figure>;
}
