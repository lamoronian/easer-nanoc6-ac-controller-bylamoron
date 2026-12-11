"use client";
import { useCallback, useEffect, useState } from "react";
import ConfirmDialog from "../components/ConfirmDialog";
import {
  bundledFirmware,
  deviceError,
  errorText,
  flashFirmware,
  maskCodes,
  onFlashProgress,
  rpcCall,
  type FlashMode,
  type FlashProgress,
} from "../lib/device";
import type { Connection } from "../lib/hooks";
import DeviceModel3D from "../components/DeviceModel3D";
import { t } from "../i18n";

/** `system.info`'s `name` of this firmware (`FW_NAME` in firmware/ir_ac/build_config.h). */
const FW_NAME = "ir-ac-remote";

/** The error tokens `flash_firmware` starts its messages with; each has its own text. */
const ERRORS = ["firmware_failed", "connect_failed", "erase_failed", "write_failed", "not_verified", "no_port", "busy"];

/** The codes after "firmware_failed:" (the bundled firmware's own problems) and the sentence of each. */
const FIRMWARE_KEYS: Record<string, string> = {
  no_firmware: "flash.fw.no_firmware",
  bad_manifest: "flash.fw.bad_manifest",
  no_version: "flash.fw.no_version",
  no_app_bin: "flash.fw.no_app_bin",
  bad_name: "flash.fw.bad_name",
  bad_offset: "flash.fw.bad_offset",
  duplicate: "flash.fw.duplicate",
  unreadable: "flash.fw.unreadable",
  empty_image: "flash.fw.empty_image",
  missing_image: "flash.fw.missing_image",
};

/** A firmware reason ("<code>" or "<code>: <detail>") in the screen's words; anything else as is. */
function firmwareReason(reason: string): string {
  const m = /^([a-z_]+)(?::\s*([\s\S]*))?$/.exec(reason);
  return m && Object.hasOwn(FIRMWARE_KEYS, m[1]) ? t(FIRMWARE_KEYS[m[1]], { detail: (m[2] ?? "").trim() }) : reason;
}

/** What the device answered to `system.info`, or why it could not be read. */
type DeviceInfo = { name: string; version: string } | { error: string } | null;

function errorMessage(e: unknown): string {
  const text = maskCodes(errorText(e));
  const token = ERRORS.find((k) => text === k || text.startsWith(`${k}:`));
  if (!token) return t("flash.err.other", { reason: deviceError(text) });
  const reason = text.slice(token.length).replace(/^:\s*/, "");
  // For "not_verified" the detail is the number of seconds the app waited for the written board.
  return t(`flash.err.${token}`, { reason: token === "firmware_failed" ? firmwareReason(reason) : reason, seconds: reason });
}

export default function FlashScreen({ conn, onBusy }: { conn: Connection; onBusy: (busy: boolean) => void }) {
  const connected = conn.state.connected;
  // The port the app is connected to, otherwise the one chosen in the connection bar.
  const port = connected ? (conn.state.port ?? "") : conn.selected;
  const [bundled, setBundled] = useState<string | null>(null);
  const [bundledError, setBundledError] = useState<string | null>(null);
  const [device, setDevice] = useState<DeviceInfo>(null);
  const [running, setRunning] = useState<FlashMode | null>(null);
  const [progress, setProgress] = useState<FlashProgress | null>(null);
  /** 1 and 2: the two questions before "first"; 3: the question before "update" on a board not known to run this firmware. */
  const [asking, setAsking] = useState<0 | 1 | 2 | 3>(0);
  const [note, setNote] = useState<{ text: string; bad: boolean } | null>(null);

  useEffect(() => {
    bundledFirmware()
      .then((f) => setBundled(f.version))
      .catch((e) => setBundledError(errorMessage(e)));
  }, []);

  const readDevice = useCallback(async () => {
    try {
      const info = (await rpcCall("system.info")) as { name?: unknown; version?: unknown };
      setDevice({ name: String(info.name ?? ""), version: String(info.version ?? "") });
    } catch (e) {
      setDevice({ error: deviceError(e) });
    }
  }, []);

  // The device's version, read again whenever the link comes up (also after a write).
  useEffect(() => {
    if (connected && !running) void readDevice();
    if (!connected) setDevice(null);
  }, [connected, running, readDevice]);

  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onFlashProgress(setProgress).then((u) => (cancelled ? u() : (off = u)));
    return () => {
      cancelled = true;
      off?.();
    };
  }, []);

  const run = async (mode: FlashMode) => {
    setAsking(0);
    setNote(null);
    setProgress(null);
    setRunning(mode);
    onBusy(true);
    try {
      await flashFirmware(mode, port);
      setNote({ text: t(mode === "first" ? "flash.doneFirst" : "flash.doneUpdate", { version: bundled ?? "" }), bad: false });
    } catch (e) {
      setNote({ text: errorMessage(e), bad: true });
    } finally {
      setRunning(null);
      setProgress(null);
      onBusy(false);
    }
  };

  const ours = device !== null && "name" in device && device.name === FW_NAME;
  const ready = bundled !== null && port !== "" && running === null;
  const percent = progress && progress.total > 0 ? Math.round((progress.done / progress.total) * 100) : null;

  let deviceText: string;
  if (!connected) deviceText = t("flash.device.notConnected");
  else if (device === null) deviceText = t("flash.reading");
  else if ("error" in device) deviceText = t("flash.device.unreadable", { reason: device.error });
  else if (device.name !== FW_NAME) deviceText = t("flash.device.other", { name: device.name, version: device.version });
  else deviceText = device.version;

  return (
    <section className="section" aria-label={t("flash.heading")}>
      <p className="muted">{t("flash.intro")}</p>
      <DeviceModel3D highlight="usb" />
      <dl className="facts">
        <dt>{t("flash.bundled")}</dt>
        <dd>{bundled ?? bundledError ?? t("flash.reading")}</dd>
        <dt>{t("flash.device")}</dt>
        <dd>{deviceText}</dd>
        <dt>{t("flash.port")}</dt>
        <dd>{port || t("flash.noPort")}</dd>
      </dl>
      <p className="status-line">
        <span className={ours ? "status-dot ok" : "status-dot"} aria-hidden="true" />
        <span>{ours ? t("flash.recommendUpdate") : t("flash.recommendFirst")}</span>
      </p>

      <div className="rows">
        <div className="row">
          <div className="row-body">
            <span className="what">
              <span className="muted">{t("flash.update.body")}</span>
            </span>
            {/* Update keeps the board's own partition table and bootloader, so it only suits a board that runs this firmware. */}
            <div className="row-actions">
              <button type="button" className={ours ? "primary" : ""} disabled={!ready} onClick={() => (ours ? void run("update") : setAsking(3))}>
                {t("flash.update")}
              </button>
            </div>
          </div>
        </div>
        <div className="row">
          <div className="row-body">
            <span className="what">
              <span className="muted">{t("flash.first.body")}</span>
            </span>
            <div className="row-actions">
              <button type="button" className="danger" disabled={!ready} onClick={() => setAsking(1)}>
                {t("flash.first")}
              </button>
            </div>
          </div>
        </div>
      </div>

      {running && (
        <div role="status">
          <p>{t(`flash.stage.${progress?.stage ?? "connect"}`)}</p>
          {percent !== null ? <progress max={100} value={percent} /> : <progress />}
          {percent !== null && <span className="muted small"> {t("flash.percent", { n: percent })}</span>}
          <p className="muted small">{t("flash.keepPlugged")}</p>
        </div>
      )}
      {note && (
        <p className="status-line">
          <span className={note.bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
          <span>{note.text}</span>
        </p>
      )}

      {asking === 1 && (
        <ConfirmDialog
          title={t("flash.confirm1.title")}
          body={t("flash.confirm1.body")}
          confirmLabel={t("flash.confirm1.ok")}
          onConfirm={() => setAsking(2)}
          onCancel={() => setAsking(0)}
        />
      )}
      {asking === 3 && (
        <ConfirmDialog
          title={t("flash.confirmUpdate.title")}
          body={t("flash.confirmUpdate.body")}
          confirmLabel={t("flash.confirmUpdate.ok")}
          onConfirm={() => void run("update")}
          onCancel={() => setAsking(0)}
        />
      )}
      {asking === 2 && (
        <ConfirmDialog
          title={t("flash.confirm2.title")}
          body={t("flash.confirm2.body", { port })}
          confirmLabel={t("flash.confirm2.ok")}
          onConfirm={() => void run("first")}
          onCancel={() => setAsking(0)}
        />
      )}
    </section>
  );
}
