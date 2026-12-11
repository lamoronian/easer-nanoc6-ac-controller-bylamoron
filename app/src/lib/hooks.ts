"use client";
import { useCallback, useEffect, useRef, useState, type Dispatch, type SetStateAction } from "react";
import { connect, connectionState, deviceError, disconnect, onConnection, onLog, type ConnectionState, type LogLine } from "./device";

/** A log line with an id that never changes, so that a list can key its rows by it. */
export type KeyedLogLine = LogLine & { id: number };

const LOG_LIMIT = 2000;
const CONNECT_GIVE_UP_MS = 15000;

export type Connection = {
  state: ConnectionState;
  connecting: boolean;
  connect: (port: string) => Promise<void>;
  disconnect: () => Promise<void>;
  /** An error from the command itself (not from the device). */
  commandError: string | null;
  /** The link went down after it had been working (a cable pulled, the board restarted), not a failed first try. */
  lost: boolean;
  /** The port chosen in the connection bar ("" when there is none). The flash screen writes to this port. */
  selected: string;
  setSelected: Dispatch<SetStateAction<string>>;
};

export function useConnection(): Connection {
  const [state, setState] = useState<ConnectionState>({ connected: false, port: null, reason: null, kind: null, version: null });
  const [connecting, setConnecting] = useState(false);
  const [commandError, setCommandError] = useState<string | null>(null);
  const [lost, setLost] = useState(false);
  const [selected, setSelected] = useState("");
  const wasConnected = useRef(false);
  const heard = useRef(false);
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);

  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onConnection((c) => {
      heard.current = true;
      if (timer.current) clearTimeout(timer.current);
      setConnecting(false);
      setLost(wasConnected.current && !c.connected && c.reason !== null);
      wasConnected.current = c.connected;
      setState(c);
    }).then((u) => (cancelled ? u() : (off = u)));
    // A page that loads (or reloads) while the worker already holds a port must not claim "not connected".
    connectionState()
      .then((c) => {
        if (cancelled || heard.current) return;
        wasConnected.current = c.connected;
        setState(c);
      })
      .catch(() => {});
    return () => {
      cancelled = true;
      off?.();
      if (timer.current) clearTimeout(timer.current);
    };
  }, []);

  const doConnect = useCallback(async (port: string) => {
    setCommandError(null);
    setConnecting(true);
    // The worker reports the outcome as an event; this is only a guard against an event that never comes.
    if (timer.current) clearTimeout(timer.current);
    timer.current = setTimeout(() => setConnecting(false), CONNECT_GIVE_UP_MS);
    try {
      await connect(port);
    } catch (e) {
      setConnecting(false);
      setCommandError(deviceError(e));
    }
  }, []);

  const doDisconnect = useCallback(async () => {
    setCommandError(null);
    try {
      await disconnect();
    } catch (e) {
      setCommandError(deviceError(e));
    }
  }, []);

  return { state, connecting, connect: doConnect, disconnect: doDisconnect, commandError, lost, selected, setSelected };
}

/** The device log, kept above the screens so that it survives switching tabs. */
export function useLogLines(): { lines: KeyedLogLine[]; clear: () => void } {
  const [lines, setLines] = useState<KeyedLogLine[]>([]);
  const nextId = useRef(0);
  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onLog((l) => {
      const keyed = { ...l, id: nextId.current++ };
      setLines((prev) => (prev.length >= LOG_LIMIT ? [...prev.slice(prev.length - LOG_LIMIT + 1), keyed] : [...prev, keyed]));
    }).then((u) => (cancelled ? u() : (off = u)));
    return () => {
      cancelled = true;
      off?.();
    };
  }, []);
  return { lines, clear: useCallback(() => setLines([]), []) };
}
