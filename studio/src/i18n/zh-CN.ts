const text = {
  validate: '校验',
  run: '运行',
  debug: '调试',
  pause: '暂停',
  cancel: '取消',
  resume: '恢复',
  undo: '撤销',
  redo: '重做',
} as const;

export function uiText(key: keyof typeof text): string {
  return text[key];
}

const runtimeStates: Record<string, string> = {
  idle: '空闲', running: '运行中', succeeded: '成功', failed: '失败',
  paused: '已暂停', canceled: '已取消', 'cache-hit': '缓存命中', skipped: '已跳过',
  'failed-recovered': '已失败，已恢复',
};

export function runtimeStateLabel(value: string): string {
  return runtimeStates[value] ?? value;
}

const fields: Record<string, string> = {
  pressure_field: '复声压场', vertical_velocity_field: '垂向振速场',
  horizontal_velocity_field: '水平振速场', frequency_values: '频率轴',
  theta_values: '角度轴', source_x_values: '声源 X 坐标', source_y_values: '声源 Y 坐标',
  source_depths: '声源深度', receiver_depths: '接收深度', receiver_ranges: '接收距离',
  field: '复声场', field_kind: '场类型', title: '文件标题', plot_type: '绘图类型',
  attenuation: '衰减', relative_path: '相对输出路径', output_path: '绝对输出路径', overwrite: '覆盖已有文件',
  summary: '结果摘要', artifacts: '结果数据', export_record: '导出记录',
  NumThreads: '线程数', freq: '计算频率', Title: '任务标题', RunType: '运行类型',
};

export function fieldLabel(id: string): string {
  return fields[id] ?? id;
}

export function groupLabel(value: string): string {
  const groups: Record<string, string> = {
    Inputs: '输入', Outputs: '输出', General: '常规', Execution: '执行', Geometry: '几何',
    Environment: '环境', Model: '模型', 'Computed Fields': '计算场', Diagnostics: '诊断',
    'Complex Field': '复声场', 'SHD Header': 'SHD 格式', Axes: '坐标轴', Output: '输出',
  };
  return groups[value] ?? value;
}
