"use client";
import { useEffect, useRef, useState } from "react";
import { deviceError, saveLog, type LogLine } from "../lib/device";
import DiagnosticsScreen from "./DiagnosticsScreen";
import type { Connection, KeyedLogLine } from "../lib/hooks";
import { t } from "../i18n";

const asText = (lines: LogLine[]) => lines.map((l) => `${l.time} ${l.line}`);

export default function LogScreen({ lines, onClear, conn }: { lines: KeyedLogLine[]; onClear: () => void; conn: Connection }) {
  const box = useRef<HTMLDivElement>(null);
  const stick = useRef(true);
  const [note, setNote] = useState<string | null>(null);

  // Follow the newest line unless the reader has scrolled up.
  useEffect(() => {
    const el = box.current;
    if (el && stick.current) el.scrollTop = el.scrollHeight;
  }, [lines]);

  const onScroll = () => {
    const el = box.current;
    if (el) stick.current = el.scrollHeight - el.scrollTop - el.clientHeight < 24;
  };

  const save = async () => {
    try {
      const path = await saveLog(asText(lines));
      setNote(path ? t("log.saved", { path }) : t("log.saveCancelled"));
    } catch (e) {
      setNote(t("log.saveFailed", { reason: deviceError(e) }));
    }
  };

  // The lines were masked before they reached the screen, so copying them copies no pairing code.
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(asText(lines).join("\n"));
      setNote(t("log.copied", { n: lines.length }));
    } catch {
      setNote(t("log.copyFailed"));
    }
  };

  return (
    <div>
      <DiagnosticsScreen conn={conn} />
      <section className="section" aria-labelledby="log-heading">
        <div className="toolbar wrap">
          <h2 id="log-heading">{t("log.heading")}</h2>
          <span className="muted">{t("log.count", { n: lines.length })}</span>
          <span className="spacer" />
          <button type="button" onClick={() => void save()} disabled={lines.length === 0}>
            {t("log.save")}
          </button>
          <button type="button" onClick={() => void copy()} disabled={lines.length === 0}>
            {t("log.copy")}
          </button>
          <button type="button" onClick={onClear} disabled={lines.length === 0}>
            {t("log.clear")}
          </button>
        </div>
        <div className="logbox" ref={box} onScroll={onScroll} tabIndex={0} role="log" aria-live="off">
          {lines.length === 0 ? (
            <p className="empty">{t("log.empty")}</p>
          ) : (
            lines.map((l) => (
              <div className="logline" key={l.id}>
                <span className="logtime">{l.time}</span> <span>{l.line}</span>
              </div>
            ))
          )}
        </div>
        <p className="muted small">{t("log.note")}</p>
        {note && (
          <p className="small" role="status">
            {note}
          </p>
        )}
      </section>
    </div>
  );
}
