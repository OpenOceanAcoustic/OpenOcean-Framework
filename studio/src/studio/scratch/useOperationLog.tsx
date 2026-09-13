import { useState } from 'react';
interface Dependencies {
}
export function useOperationLog({}: Dependencies) {
    const [operationLog, setOperationLog] = useState<string[]>([]);
    function appendLog(message: string) {
        setOperationLog((current) => [`${new Date().toLocaleTimeString()} ${message}`, ...current].slice(0, 100));
    }
    function appendError(error: unknown) {
        appendLog(error instanceof Error ? `error: ${error.message}` : 'error: unknown failure');
    }
    return { operationLog, setOperationLog, appendLog, appendError };
}
