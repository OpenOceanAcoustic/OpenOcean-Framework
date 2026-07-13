import { QueryClient, QueryClientProvider } from '@tanstack/react-query';

import { ScratchStudio } from './studio/ScratchStudio';
import { StudioProvider } from './studio/StudioContext';
import './styles.css';

const queryClient = new QueryClient();

export default function App() {
  return (
    <QueryClientProvider client={queryClient}>
      <StudioProvider>
        <ScratchStudio />
      </StudioProvider>
    </QueryClientProvider>
  );
}
