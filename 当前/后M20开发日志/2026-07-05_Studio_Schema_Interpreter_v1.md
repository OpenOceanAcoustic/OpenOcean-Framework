# Studio Schema Interpreter v1

Status: Implemented, awaiting full regression verification

## Purpose

This slice starts the third completeness goal: Studio Schema Interpreter
Module. The UI should not scatter plugin schema parsing, editor YAML handling,
default payload construction, socket handle parsing, and control/sink inference
inside `App.tsx`.

## Code Facts

- New Studio interpreter:
  - `ui/src/blueprint/schemaInterpreter.ts`
- Updated graph conversion:
  - `ui/src/blueprint/toReactFlow.ts`
- Updated Studio orchestration:
  - `ui/src/App.tsx`
- Test fixture:
  - `ui/src/tests/schemaInterpreter.test.ts`

## Design Boundary

The interpreter consumes plugin inspect metadata, editor YAML, canonical schema,
React Flow field handles, and current node data. It returns UI-ready field
views, payload drafts, backend socket mutation hints, and path/value helpers.

It does not call FastAPI, does not mutate React state, does not run the graph,
and does not define any water-acoustic physical payload. Plugin payload fields
remain owned by plugin schema/editor metadata.

## Interpreter Responsibilities

- Prefer editor YAML fields when present.
- Fall back to editor JSON fields, then canonical interface fields.
- Sort fields by importance and display order.
- Build default payload drafts from declared field defaults.
- Normalize user input for number, bool, JSON, array, and object widgets.
- Infer value-control kind and sink kind for backend socket APIs.
- Parse field handles using the same `<pin>::<field_path>` convention as the
  backend socket contract.

## Acceptance

Executed verification:

```powershell
npm run test:schema
npm run build
```

Observed result:

- Schema interpreter behavior test passes.
- Studio TypeScript/Vite build passes.
- Vite reports the existing large chunk warning; no functional build failure.

## Follow-ups

- Add a first-class npm test script for Studio pure tests.
- Move remaining graph node authoring helpers, such as plugin node creation, out
  of `App.tsx` if they grow.
- Let Studio consume `/contract.app_host_commands` before enabling advanced
  backend commands.
