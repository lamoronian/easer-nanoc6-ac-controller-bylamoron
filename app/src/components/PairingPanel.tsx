"use client";
import { useCallback, useEffect, useRef, useState } from "react";
import { deviceError, matterStatus, pairingCode, type PairingCode } from "../lib/device";
import { t } from "../i18n";

const yesNo = (v: unknown) => (v === true ? t("pair.yes") : v === false ? t("pair.no") : t("pair.unknown"));

/**
 * The Matter registration status and, only when the user presses the button, the pairing code.
 * The code lives in this component's state alone: it is dropped when the button is pressed again, when the
 * link goes down, when the window is hidden and when the tab is left (the component unmounts). It is never
 * logged, stored or copied from here.
 */
export default function PairingPanel({ connected }: { connected: boolean }) {
  const [status, setStatus] = useState<Record<string, unknown> | null>(null);
  const [statusError, setStatusError] = useState<string | null>(null);
  const [code, setCode] = useState<PairingCode | null>(null);
  const [codeError, setCodeError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  /** Counts the reasons to drop the code (hidden, link down, hide pressed, unmounted), so that a reply that
   * arrives after one of them is not shown. */
  const epoch = useRef(0);
  const forget = useCallback(() => {
    epoch.current++;
    setCode(null);
  }, []);

  const refresh = useCallback(async () => {
    setStatusError(null);
    try {
      setStatus(await matterStatus());
    } catch (e) {
      setStatus(null);
      setStatusError(deviceError(e));
    }
  }, []);

  // Read the status when the link comes up; forget everything when it goes down.
  useEffect(() => {
    if (connected) void refresh();
    else {
      setStatus(null);
      setStatusError(null);
      forget();
      setCodeError(null);
    }
  }, [connected, refresh, forget]);

  // The code must not stay on a window nobody is looking at.
  useEffect(() => {
    const hide = () => {
      if (document.visibilityState === "hidden") forget();
    };
    document.addEventListener("visibilitychange", hide);
    return () => {
      document.removeEventListener("visibilitychange", hide);
      epoch.current++; // the panel is gone: a reply still on its way is dropped
    };
  }, [forget]);

  const show = async () => {
    setBusy(true);
    setCodeError(null);
    const asked = epoch.current;
    try {
      const reply = await pairingCode();
      // A reply that comes after the window was hidden (or the panel left, the link lost) is not shown.
      if (asked === epoch.current && document.visibilityState === "visible") setCode(reply);
    } catch (e) {
      setCode(null);
      setCodeError(deviceError(e));
    } finally {
      setBusy(false);
    }
  };

  const subs = status && typeof status.subs === "object" && status.subs ? (status.subs as Record<string, unknown>) : null;

  return (
    <section className="section" aria-labelledby="pair-heading">
      <h2 id="pair-heading">{t("pair.heading")}</h2>
      {!connected && <p className="muted">{t("pair.needConnection")}</p>}
      {connected && (
        <>
          <div className="toolbar">
            <button type="button" onClick={() => void refresh()}>
              {t("pair.refresh")}
            </button>
          </div>
          {statusError && (
            <p className="status-line">
              <span className="status-dot bad" aria-hidden="true" />
              <span>{t("pair.statusFailed", { reason: statusError })}</span>
            </p>
          )}
          {status && (
            <dl className="facts">
              <dt>{t("pair.commissioned")}</dt>
              <dd>{yesNo(status.commissioned)}</dd>
              <dt>{t("pair.connected")}</dt>
              <dd>{yesNo(status.connected)}</dd>
              <dt>{t("pair.thread")}</dt>
              <dd>
                {yesNo(status.thread)}
                {typeof status.role === "string" && status.role ? t("pair.role", { role: status.role }) : ""}
              </dd>
              {subs && (
                <>
                  <dt>{t("pair.subs")}</dt>
                  <dd>{String(subs.active ?? t("pair.unknown"))}</dd>
                </>
              )}
            </dl>
          )}
          <div className="toolbar">
            {code ? (
              <button type="button" onClick={forget}>
                {t("pair.hide")}
              </button>
            ) : (
              <button type="button" onClick={() => void show()} disabled={busy}>
                {t("pair.show")}
              </button>
            )}
          </div>
          {codeError && (
            <p className="status-line">
              <span className="status-dot bad" aria-hidden="true" />
              <span>{t("pair.codeFailed", { reason: codeError })}</span>
            </p>
          )}
          {code && (
            <div className="paircode">
              {/* The SVG is drawn by the app itself; it is shown as an image, not inserted as markup. */}
              {/* eslint-disable-next-line @next/next/no-img-element */}
              <img alt={t("pair.qrAlt")} width={220} height={220} src={`data:image/svg+xml;utf8,${encodeURIComponent(code.qr_svg)}`} />
              <div>
                <div className="paircode-label">{t("pair.manual")}</div>
                <div className="manualcode" data-testid="manual-code">
                  {code.manual}
                </div>
                <p className="paircode-note">{t("pair.codeNote")}</p>
              </div>
            </div>
          )}
        </>
      )}
      <ul className="small muted notes">
        <li>{t("pair.note.temp")}</li>
        <li>{t("pair.note.uncertified")}</li>
      </ul>
    </section>
  );
}
