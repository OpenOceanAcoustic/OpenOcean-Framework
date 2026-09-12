import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import App from './App';
import { loadStudioRuntimeConfig } from './api/runtime';

async function bootstrap(): Promise<void> {
  await loadStudioRuntimeConfig();
  createRoot(document.getElementById('root')!).render(
    <StrictMode>
      <App />
    </StrictMode>,
  );
}

void bootstrap();
