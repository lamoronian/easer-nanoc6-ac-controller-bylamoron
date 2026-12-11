"use client";
import { useCallback, useEffect, useState } from "react";
import CheckTable from "../components/CheckTable";
import PairingPanel from "../components/PairingPanel";
import {
  addModelFolder,
  checkAll,
  checkFolder,
  deviceError,
  errorText,
  getSettings,
  listModels,
  onProgress,
  pickFolder,
  removeModelFolder,
  sendModel,
  type CheckView,
  type ModelEntry,
} from "../lib/device";
import type { Connection } from "../lib/hooks";
import DeviceModel3D from "../components/DeviceModel3D";
import { t } from "../i18n";

/** A coloured dot and a short sentence for how something went. */
function StatusLine({ text, bad = false, role }: { text: string; bad?: boolean; role?: "status" }) {
  return (
    <p className="status-line" role={role}>
      <span className={bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
      <span>{text}</span>
    </p>
  );
}

export default function ModelScreen({ conn }: { conn: Connection }) {
  const connected = conn.state.connected;
  const [models, setModels] = useState<ModelEntry[]>([]);
  const [folders, setFolders] = useState<string[]>([]);
  const [listError, setListError] = useState<string | null>(null);
  const [sending, setSending] = useState<string | null>(null);
  const [percent, setPercent] = useState(0);
  const [sendNote, setSendNote] = useState<{ text: string; bad: boolean } | null>(null);
  const [checking, setChecking] = useState(false);
  const [views, setViews] = useState<CheckView[] | null>(null);
  const [checkError, setCheckError] = useState<string | null>(null);

  const reload = useCallback(async () => {
    try {
      const [list, settings] = await Promise.all([listModels(), getSettings()]);
      setModels(list);
      setFolders(settings.model_folders);
      setListError(null);
    } catch (e) {
      setListError(deviceError(e));
    }
  }, []);

  useEffect(() => {
    void reload();
  }, [reload]);

  // Progress of the model being sent.
  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onProgress((p) => setPercent(p.total > 0 ? Math.round((p.done / p.total) * 100) : 0)).then((u) => (cancelled ? u() : (off = u)));
    return () => {
      cancelled = true;
      off?.();
    };
  }, []);

  const send = async (m: ModelEntry) => {
    setSending(m.path);
    setPercent(0);
    setSendNote(null);
    try {
      await sendModel(m.path);
      setSendNote({ text: t("model.sent", { model: m.model }), bad: false });
    } catch (e) {
      const reason = errorText(e);
      setSendNote({
        text: reason === "reconnect_failed" ? t("model.reconnectFailed") : t("model.sendFailed", { reason: deviceError(e) }),
        bad: true,
      });
    } finally {
      setSending(null);
    }
  };

  const changeFolders = async (action: () => Promise<void>) => {
    try {
      await action();
      await reload();
    } catch (e) {
      setListError(t("model.folders.failed", { reason: deviceError(e) }));
    }
  };

  const addFolder = () =>
    changeFolders(async () => {
      const dir = await pickFolder();
      if (dir) await addModelFolder(dir);
    });

  const runCheck = async (job: () => Promise<CheckView[] | null>) => {
    setChecking(true);
    setCheckError(null);
    try {
      const result = await job();
      if (result) setViews(result); // null: the folder dialog was cancelled, keep what is shown
    } catch (e) {
      setViews(null);
      setCheckError(t("check.failedToRun", { reason: deviceError(e) }));
    } finally {
      setChecking(false);
    }
  };

  const checkPicked = () =>
    runCheck(async () => {
      const dir = await pickFolder();
      return dir ? [await checkFolder(dir)] : null;
    });

  return (
    <div>
      <section className="section" aria-labelledby="models-heading">
        <h2 id="models-heading">{t("model.heading")}</h2>
        <p className="muted">{t("model.intro")}</p>
        {!connected && <p className="muted">{t("model.needConnection")}</p>}
        {listError && <StatusLine bad text={listError} />}
        {models.length === 0 ? (
          <p className="empty">{t("model.none")}</p>
        ) : (
          <div className="table-wrap">
            <table className="grid">
              <thead>
                <tr>
                  <th>{t("model.col.model")}</th>
                  <th>{t("model.col.maker")}</th>
                  <th>{t("model.col.remote")}</th>
                  <th>{t("model.col.ac")}</th>
                  <th>{t("model.col.source")}</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {models.map((m) => (
                  <tr key={m.path}>
                    <th scope="row" title={m.path}>
                      {m.model}
                    </th>
                    {m.error ? (
                      <td colSpan={3} className="bad-text">
                        {t("model.unreadable", { reason: m.error })}
                      </td>
                    ) : (
                      <>
                        <td>{m.maker}</td>
                        <td>{m.remote}</td>
                        <td>{m.ac.join(", ")}</td>
                      </>
                    )}
                    <td>{m.bundled ? t("model.bundled") : t("model.mine")}</td>
                    <td className="actions">
                      <div className="row-actions">
                        <button type="button" onClick={() => void send(m)} disabled={!connected || sending !== null || m.error !== null}>
                          {t("model.send")}
                        </button>
                        <button type="button" onClick={() => void runCheck(async () => [await checkFolder(m.path)])} disabled={checking}>
                          {t("model.check")}
                        </button>
                      </div>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
        {sending && (
          <p role="status">
            {t("model.sending", { percent })} <progress max={100} value={percent} />
          </p>
        )}
        {sendNote && <StatusLine bad={sendNote.bad} text={sendNote.text} role="status" />}
      </section>

      <section className="section" aria-labelledby="folders-heading">
        <h2 id="folders-heading">{t("model.folders.heading")}</h2>
        {folders.length === 0 ? (
          <p className="empty">{t("model.folders.none")}</p>
        ) : (
          <ul className="rows">
            {folders.map((f) => (
              <li key={f} className="row">
                <code className="code-path">{f}</code>
                <button type="button" onClick={() => void changeFolders(() => removeModelFolder(f))}>
                  {t("model.folders.remove")}
                </button>
              </li>
            ))}
          </ul>
        )}
        <div className="toolbar">
          <button type="button" onClick={() => void addFolder()}>
            {t("model.folders.add")}
          </button>
        </div>
      </section>

      <section className="section" aria-labelledby="check-heading">
        <h2 id="check-heading">{t("check.heading")}</h2>
        <p className="muted">{t("check.intro")}</p>
        <div className="toolbar wrap">
          <button type="button" onClick={() => void checkPicked()} disabled={checking}>
            {t("check.pickFolder")}
          </button>
          <button type="button" onClick={() => void runCheck(checkAll)} disabled={checking}>
            {t("check.bundledAll")}
          </button>
          {checking && <span className="muted">{t("check.running")}</span>}
        </div>
        {checkError && <StatusLine bad text={checkError} />}
        {views && <CheckTable views={views} />}
      </section>

      <PairingPanel connected={connected} />
      <section className="section" aria-labelledby="reset-3d-heading">
        <h2 id="reset-3d-heading">{t("model3d.reset.heading")}</h2>
        <p className="muted">{t("model3d.reset.body")}</p>
        <DeviceModel3D highlight="button" />
      </section>
    </div>
  );
}
