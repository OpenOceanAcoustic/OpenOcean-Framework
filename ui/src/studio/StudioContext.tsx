import { createContext, type ReactNode, useContext, useMemo, useReducer } from 'react';

import {
  initialStudioState,
  studioReducer,
  type StudioAction,
  type StudioState,
} from './studioState';

interface StudioContextValue {
  state: StudioState;
  dispatch: React.Dispatch<StudioAction>;
}

const StudioContext = createContext<StudioContextValue | null>(null);

export function StudioProvider({
  children,
  initialState,
}: {
  children: ReactNode;
  initialState?: Partial<StudioState>;
}) {
  const [state, dispatch] = useReducer(studioReducer, {
    ...initialStudioState,
    ...initialState,
  });
  const value = useMemo(() => ({ state, dispatch }), [state]);
  return <StudioContext.Provider value={value}>{children}</StudioContext.Provider>;
}

export function useStudio(): StudioContextValue {
  const value = useContext(StudioContext);
  if (!value) throw new Error('useStudio must be used within StudioProvider');
  return value;
}
