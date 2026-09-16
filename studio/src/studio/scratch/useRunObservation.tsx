import { isConfirmedTerminal, observationPollInterval } from "./runObservationState";
import { RequestScope } from "./requestScope";
import { useEffect, useRef, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { cancelRun, getEvents, getReport, getRun, getSimulationStatus, getSnapshot, getTraceEvents, pauseRun, resumeRun, type EventsResponse, type FileContentResponse, type StructuredContentResponse, type RunResponse } from '../../api/client';
import { runConsoleMessages, shortPath } from '../scratch/scratchModel';
import type { Dispatch } from 'react';
import type { StudioAction } from '../studioState';
interface Dependencies {
    appendLog: (message: string) => void;
    dispatch: Dispatch<StudioAction>;
    appendError: (error: unknown) => void;
}
export function useRunObservation({ appendLog, dispatch, appendError }: Dependencies) {
    const [activeRunId, updateActiveRunId] = useState('');
    const requests = useRef(new RequestScope()).current;
    const currentRun = useRef(activeRunId);
    useEffect(() => () => requests.invalidate(), [requests]);
    function setActiveRunId(runId: string) {
        if (currentRun.current !== runId)
            requests.invalidate();
        currentRun.current = runId;
        updateActiveRunId(runId);
    }
    const [eventSequence, setEventSequence] = useState(0);
    const [events, setEvents] = useState<Array<Record<string, unknown>>>([]);
    const [snapshot, setSnapshot] = useState<StructuredContentResponse | null>(null);
    const [report, setReport] = useState<FileContentResponse | null>(null);
    const [previewMode, setPreviewMode] = useState<'log' | 'snapshot' | 'report'>('log');
    const [autoLoadedRunId, setAutoLoadedRunId] = useState('');
    const [consoleLoadedRunId, setConsoleLoadedRunId] = useState('');
    const runQuery = useQuery({
        queryKey: ['run', activeRunId],
        queryFn: ({ signal }) => getRun(activeRunId, signal),
        enabled: Boolean(activeRunId),
        refetchInterval: (query) => observationPollInterval(query.state.data as RunResponse | undefined),
    });
    const eventsQuery = useQuery({
        queryKey: ['events', activeRunId, eventSequence, runQuery.data?.lifecycle],
        queryFn: ({ signal }) => getEvents(activeRunId, eventSequence, 500, signal),
        enabled: Boolean(activeRunId),
        refetchInterval: activeRunId && runQuery.data?.lifecycle === 'running' ? 1200 : false,
    });
    const simulationQuery = useQuery({
        queryKey: ['simulation', activeRunId],
        queryFn: ({ signal }) => getSimulationStatus(activeRunId, signal),
        enabled: Boolean(activeRunId),
        retry: false,
        refetchInterval: runQuery.data?.lifecycle === 'running' ? 1200 : false,
    });
    const traceQuery = useQuery({
        queryKey: ['trace', activeRunId],
        queryFn: ({ signal }) => getTraceEvents(activeRunId, 0, 500, signal),
        enabled: Boolean(activeRunId) && isConfirmedTerminal(runQuery.data),
        retry: false,
    });
    useEffect(() => {
        const data = eventsQuery.data as EventsResponse | undefined;
        if (!data || data.run_id !== currentRun.current)
            return;
        const incoming = data.events.filter(event => typeof event.sequence === 'number' && event.sequence > eventSequence);
        if (incoming.length > 0)
            setEvents((current) => [...current, ...incoming].slice(-200));
        if (data.next_sequence > eventSequence)
            setEventSequence(data.next_sequence);
    }, [eventSequence, eventsQuery.data]);
    useEffect(() => {
        if (!activeRunId || consoleLoadedRunId === activeRunId)
            return;
        if (!isConfirmedTerminal(runQuery.data))
            return;
        setConsoleLoadedRunId(activeRunId);
        appendLog(`run ${runQuery.data?.lifecycle ?? 'finished'} ${activeRunId}`);
        for (const message of runConsoleMessages(runQuery.data))
            appendLog(`console ${message}`);
        if (runQuery.data?.lifecycle === 'failed') {
            setPreviewMode('log');
            dispatch({ type: 'panel/set-bottom', panel: 'output' });
        }
    }, [activeRunId, consoleLoadedRunId, dispatch, runQuery.data]);
    useEffect(() => {
        if (!activeRunId || !isConfirmedTerminal(runQuery.data) || runQuery.data?.lifecycle !== 'completed' || autoLoadedRunId === activeRunId)
            return;
        setAutoLoadedRunId(activeRunId);
        const isCurrent = requests.capture();
        void (async () => {
            try {
                const [snapshotContent, reportContent] = await Promise.all([getSnapshot(activeRunId), getReport(activeRunId)]);
                if (!isCurrent())
                    return;
                setSnapshot(snapshotContent);
                setReport(reportContent);
                setPreviewMode('log');
                appendLog(`result loaded ${shortPath(snapshotContent.path)}`);
            }
            catch (error) {
                if (isCurrent())
                    appendError(error);
            }
        })();
    }, [activeRunId, autoLoadedRunId, runQuery.data?.lifecycle]);
    const pauseMutation = useMutation({
        mutationFn: () => pauseRun(activeRunId, 'Paused from OpenOcean Studio'),
        onSuccess: (status) => { appendLog(`pause requested ${status.run_id}`); void runQuery.refetch(); },
        onError: appendError,
    });
    const cancelMutation = useMutation({
        mutationFn: () => cancelRun(activeRunId),
        onSuccess: (status) => { appendLog(`cancel requested ${status.run_id}`); void runQuery.refetch(); },
        onError: appendError,
    });
    const resumeMutation = useMutation({
        mutationFn: async () => { const isCurrent = requests.capture(); return { run: await resumeRun(activeRunId, `ui-resume-${Date.now()}`), isCurrent }; },
        onSuccess: ({ run, isCurrent }) => {
            if (isCurrent())
                beginRun(run);
        },
        onError: appendError,
    });
    const snapshotMutation = useMutation({
        mutationFn: async () => { const isCurrent = requests.capture(); return { content: await getSnapshot(activeRunId), isCurrent }; },
        onSuccess: ({ content, isCurrent }) => {
            if (!isCurrent())
                return;
            setSnapshot(content);
            setPreviewMode('snapshot');
            appendLog(`snapshot loaded ${shortPath(content.path)}`);
        },
        onError: appendError,
    });
    const reportMutation = useMutation({
        mutationFn: async () => { const isCurrent = requests.capture(); return { content: await getReport(activeRunId), isCurrent }; },
        onSuccess: ({ content, isCurrent }) => {
            if (!isCurrent())
                return;
            setReport(content);
            setPreviewMode('report');
            appendLog(`report loaded ${shortPath(content.path)}`);
        },
        onError: appendError,
    });
    function beginRun(started: RunResponse) {
        setActiveRunId(started.run_id);
        setEventSequence(0);
        setEvents([]);
        setSnapshot(null);
        setReport(null);
        setPreviewMode('log');
        setAutoLoadedRunId('');
        dispatch({ type: 'panel/set-bottom', panel: 'output' });
        appendLog(`run started ${started.run_id}`);
    }
    return { activeRunId, setActiveRunId, eventSequence, setEventSequence, events, setEvents, snapshot, setSnapshot, report, setReport, previewMode, setPreviewMode, autoLoadedRunId, setAutoLoadedRunId, consoleLoadedRunId, setConsoleLoadedRunId, runQuery, eventsQuery, simulationQuery, traceQuery, pauseMutation, cancelMutation, resumeMutation, snapshotMutation, reportMutation, beginRun };
}
