import type { Edge, Node } from '@xyflow/react';

export const initialNodes: Node[] = [
  {
    id: 'source',
    type: 'input',
    position: { x: 40, y: 120 },
    data: { label: 'Payload Source' },
  },
  {
    id: 'adapter',
    position: { x: 320, y: 80 },
    data: { label: 'Field Mapping' },
  },
  {
    id: 'executor',
    position: { x: 610, y: 120 },
    data: { label: 'Process Worker' },
  },
  {
    id: 'snapshot',
    type: 'output',
    position: { x: 900, y: 120 },
    data: { label: 'RunSnapshot' },
  },
];

export const initialEdges: Edge[] = [
  {
    id: 'source-adapter',
    source: 'source',
    target: 'adapter',
    label: 'payload',
    animated: true,
  },
  {
    id: 'adapter-executor',
    source: 'adapter',
    target: 'executor',
    label: 'stable ABI',
  },
  {
    id: 'executor-snapshot',
    source: 'executor',
    target: 'snapshot',
    label: 'artifact facts',
  },
];
