"use client";
import { useCallback, useEffect, useState } from "react";
import { deviceError, listPorts } from "../lib/device";
import type { Connection } from "../lib/hooks";
import { t } from "../i18n";

/** `locked` disables every control (while the firmware is written, the port belongs to the flasher). */
export default function ConnectionBar({ conn, locked = false }: { conn: Connection; locked?: boolean }) {
  const [ports, setPorts] = useState<string[]>([]);
  const [listError, setListError] = useState<string | null>(null);
  const { state, connecting, selected, setSelected } = conn;

  const refresh = useCallback(async () => {
    try {
      const found = await listPorts();
      setPorts(found);
      setListError(null);
      setSelected((cur) => (found.includes(cur) ? cur : (found[0] ?? "")));
    } catch (e) {
      setListError(deviceError(e));
    }
  }, [setSelected]);

  useEffect(() => {
    void refresh();
  }, [refresh]);

  let status: string;
  let tone: "ok" | "bad" | "plain" = "plain";
  let dot: "ok" | "bad" | "wait" | "" = "";
  if (connecting) {
    status = t("conn.connecting");
    dot = "wait";
  } else if (state.connected) {
    status = t("conn.connected", { port: state.port ?? "" });
    tone = "ok";
    dot = "ok";
  } else if (state.reason) {
    // A link that was working and then went down is "lost"; a first try that did not work is "failed".
    status = t(conn.lost ? "conn.lost" : "conn.failed", { reason: deviceError(state.reason) });
    tone = "bad";
    dot = "bad";
  } else status = t("conn.disconnected");

  const error = conn.commandError ?? (listError ? t("conn.listFailed", { reason: listError }) : null);

  return (
    <section className="connbar" aria-label={t("conn.heading")}>
      <label htmlFor="port">{t("conn.port")}</label>
      <select id="port" value={selected} onChange={(e) => setSelected(e.target.value)} disabled={state.connected || connecting || locked}>
        {ports.length === 0 && <option value="">{t("conn.noPort")}</option>}
        {ports.map((p) => (
          <option key={p} value={p}>
            {p}
          </option>
        ))}
      </select>
      <button type="button" onClick={() => void refresh()} disabled={state.connected || connecting || locked}>
        {t("conn.refresh")}
      </button>
      {state.connected ? (
        <button type="button" onClick={() => void conn.disconnect()} disabled={locked}>
          {t("conn.disconnect")}
        </button>
      ) : (
        <button type="button" className="primary" onClick={() => void conn.connect(selected)} disabled={!selected || connecting || locked}>
          {t("conn.connect")}
        </button>
      )}
      <span className={`status ${tone}`} role="status">
        <span className={`status-dot ${dot}`.trim()} aria-hidden="true" />
        {status}
      </span>
      {error && <span className="status bad">{error}</span>}
    </section>
  );
}
