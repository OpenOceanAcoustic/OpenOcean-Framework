import type { CompositeLocation } from './project/CompositeExplorer';
import type { StudioCallFrame, StudioProblem } from './studioState';

export function diagnosticProblems(result: Record<string, unknown> | null | undefined, source: string): StudioProblem[] {
  if (!Array.isArray(result?.diagnostics)) return [];
  return result.diagnostics.flatMap((value, index) => {
    if (!value || typeof value !== 'object') return [];
    const diagnostic = value as Record<string, unknown>;
    const text = (field: string) => typeof diagnostic[field] === 'string' ? diagnostic[field] as string : undefined;
    if (!text('message')) return [];
    const severity = text('severity');
    return [{
      id: `${source}.${text('code') ?? 'diagnostic'}.${index}`,
      severity: severity === 'warning' ? 'warning' : severity === 'info' ? 'info' : 'error',
      source, message: text('message')!, nodeId: text('node_id'), assetId: text('asset_id'),
      pinId: text('pin_id'), fieldPath: text('field_path'), callSite: text('call_site_path'),
      suggestion: text('suggestion'),
    }];
  });
}

export function frameSourceLocation(frame: StudioCallFrame): CompositeLocation {
  const prefix = `${frame.id}::`;
  const nodeId = frame.nodeId ?? '';
  return { assetId: frame.assetId, callSite: frame.callSite,
    nodeId: nodeId.startsWith(prefix) ? nodeId.slice(prefix.length) : nodeId };
}
