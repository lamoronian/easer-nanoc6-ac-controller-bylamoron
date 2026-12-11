"use client";
import { useState } from "react";
import ConfirmDialog from "../components/ConfirmDialog";
import { acGet, deviceAction, deviceError, errorText, maskCodes, matterStatus, roomCall, rpcCall, type DeviceActionKind } from "../lib/device";
import type { Connection } from "../lib/hooks";
import DeviceModel3D from "../components/DeviceModel3D";
import { t } from "../i18n";

const ACTIONS: DeviceActionKind[] = ["reboot", "ac_reset", "decommission", "erase_all"];

/** What "try a room temperature by hand" accepts (the board refuses anything outside this range too). */
const ROOM_MIN = -20;
const ROOM_MAX = 60;

/** `error` is the masked error text of a failed read; it is turned into a sentence when drawn, so a language switch applies to it. */
type Section = { key: string; text: string; error: string | null };

/** Shows a reply as indented JSON (masked once more before it reaches the screen). */
const pretty = (v: unknown) => maskCodes(JSON.stringify(v, null, 2));

export default function DiagnosticsScreen({ conn }: { conn: Connection }) {
  const connected = conn.state.connected;
  const [sections, setSections] = useState<Section[]>([]);
  const [busy, setBusy] = useState(false);
  const [asking, setAsking] = useState<DeviceActionKind | null>(null);
  const [note, setNote] = useState<{ text: string; bad: boolean } | null>(null);
  const [roomValue, setRoomValue] = useState("");

  const read = async (key: string, job: () => Promise<unknown>): Promise<Section> => {
    try {
      return { key, text: pretty(await job()), error: null };
    } catch (e) {
      return { key, text: "", error: maskCodes(errorText(e)) };
    }
  };

  const run = async () => {
    setBusy(true);
    try {
      const info = await read("info", () => rpcCall("system.info"));
      const matter = await read("matter", () => matterStatus());
      // `ac.get` carries the counters ("stats"); it answers "no_model" while the board waits for a definition.
      // The ac_get command maps that reply to the "no_model" token; the generic call would show the raw firmware text.
      const stats = await read("stats", async () => (await acGet()).stats ?? null);
      setSections([info, matter, stats]);
    } finally {
      setBusy(false);
    }
  };

  const confirmed = async (kind: DeviceActionKind) => {
    setAsking(null);
    setBusy(true);
    setNote(null);
    try {
      await deviceAction(kind, true);
      setNote({ text: t("act.done", { name: t(`act.${kind}`) }), bad: false });
    } catch (e) {
      setNote({ text: t("act.failed", { reason: deviceError(e) }), bad: true });
    } finally {
      setBusy(false);
    }
  };

  const sendRoom = async () => {
    const text = roomValue.trim();
    const value = /^-?\d+(\.\d+)?$/.test(text) ? Number(text) : NaN;
    if (!Number.isFinite(value) || value < ROOM_MIN || value > ROOM_MAX) {
      setNote({ text: t("diag.room.invalid", { min: ROOM_MIN, max: ROOM_MAX }), bad: true });
      return;
    }
    setBusy(true);
    setNote(null);
    try {
      await roomCall({ kind: "set", celsius: value });
      setNote({ text: t("diag.room.done", { value }), bad: false });
    } catch (e) {
      setNote({ text: t("diag.room.failed", { reason: deviceError(e) }), bad: true });
    } finally {
      setBusy(false);
    }
  };

  return (
    <section className="section" aria-labelledby="diag-heading">
      <h2 id="diag-heading">{t("diag.heading")}</h2>
      {!connected && <p className="muted">{t("diag.needConnection")}</p>}
      <div className="toolbar wrap">
        <button type="button" onClick={() => void run()} disabled={!connected || busy}>
          {t("diag.run")}
        </button>
        <span className="spacer" />
        {ACTIONS.map((kind) => (
          <button key={kind} type="button" className={kind === "reboot" ? undefined : "danger"} onClick={() => setAsking(kind)} disabled={!connected || busy}>
            {t(`act.${kind}`)}
          </button>
        ))}
      </div>
      {note && (
        <p className={note.bad ? "status bad" : "status ok"} role="status">
          <span className={note.bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
          {note.text}
        </p>
      )}
      {conn.state.kind === "ir_ac" && (
        <div className="section">
          <h3>{t("diag.room.heading")}</h3>
          <p className="muted">{t("diag.room.body", { min: ROOM_MIN, max: ROOM_MAX })}</p>
          <div className="toolbar wrap">
            <input
              type="text"
              inputMode="decimal"
              aria-label={t("diag.room.label")}
              value={roomValue}
              onChange={(e) => setRoomValue(e.target.value)}
              disabled={!connected || busy}
            />
            <button type="button" onClick={() => void sendRoom()} disabled={!connected || busy || roomValue.trim() === ""}>
              {t("diag.room.send")}
            </button>
          </div>
        </div>
      )}
      {sections.map((s) => (
        <div key={s.key}>
          <h3>{t(`diag.${s.key}`)}</h3>
          <pre className={s.error !== null ? "diagout bad-text" : "diagout"}>{s.error !== null ? t("diag.readFailed", { reason: deviceError(s.error) }) : s.text}</pre>
        </div>
      ))}
      {asking && (
        <ConfirmDialog
          title={t("act.confirmTitle", { name: t(`act.${asking}`) })}
          body={t(`act.${asking}.body`)}
          confirmLabel={t("act.confirm", { name: t(`act.${asking}`) })}
          onConfirm={() => void confirmed(asking)}
          onCancel={() => setAsking(null)}
        />
      )}
      <div className="section">
        <h3>{t("model3d.reset.heading")}</h3>
        <p className="muted">{t("model3d.reset.body")}</p>
        <DeviceModel3D highlight="button" />
      </div>
    </section>
  );
}
