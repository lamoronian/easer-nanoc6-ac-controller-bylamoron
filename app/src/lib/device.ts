// Typed wrappers around the app's Tauri commands and events. The screens never talk to the device directly.
import { invoke } from "@tauri-apps/api/core";
import { listen, type UnlistenFn } from "@tauri-apps/api/event";
import { t } from "../i18n";
import { maskCodes } from "./mask";

/** `device://log`: one line the device printed, pairing codes already masked. `time` is local `HH:MM:SS.mmm`. */
export type LogLine = { time: string; line: string };
/** `device://connection` */
export type DeviceKind = "ir_ac" | "unknown";
export type ConnectionState = {
  connected: boolean;
  port: string | null;
  reason: string | null;
  kind: DeviceKind | null;
  version: string | null;
};
/** `device://notify`: a notification object from the device, such as `ir.captured`. */
export type DeviceNotify = { method: string; params: unknown };
export type Settings = { model_folders: string[]; language: string | null };

/** `device://progress`: bytes of the model definition sent so far. */
export type SendProgress = { done: number; total: number };
/** One model folder in the list. `error` is set when its definition cannot be read. */
export type ModelEntry = {
  path: string;
  model: string;
  maker: string;
  remote: string;
  ac: string[];
  bundled: boolean;
  error: string | null;
};
export type CheckCell = { status: "ok" | "fail" | "skip"; message: string | null };
export type CheckRow = { name: string; wave: CheckCell; rebuild: CheckCell; rewave: CheckCell; expect: CheckCell };
export type CheckView = {
  folder: string;
  model: string;
  captures: number;
  expect: number;
  passed: boolean;
  failures: number;
  rows: CheckRow[];
  problems: string[];
};
/** The pairing code as the page gets it. Keep it in component state only, and drop it when the tab is left. */
export type PairingCode = { manual: string; qr_svg: string };
export type DeviceActionKind = "reboot" | "ac_reset" | "decommission" | "erase_all";

/** The display names a definition carries; either may be missing. */
export type Labels = { ja: string | null; en: string | null };
export type FieldKind = "bool" | { int: { min: number; max: number; per_mode: [string, number, number][] } } | { enum: string[] };
export type FieldInfo = {
  name: string;
  kind: FieldKind;
  labels: Labels;
  required: boolean;
  when: [string, unknown[]][] | null;
  /** The model's own names for enum values (`[value, labels]`); values without one are not listed. */
  value_labels: [string, Labels][];
};
/** The fields and commands of the model stored on the device. `commands` are `[name, labels]` pairs. */
export type ModelSchema = { fields: FieldInfo[]; commands: [string, Labels][] };
/** `ac.get`: `state` holds the fields that apply to the current mode. */
export type AcState = { state: Record<string, unknown>; stats?: unknown };

export const listPorts = () => invoke<string[]>("list_ports");
/** Queues the connection; the result arrives as a `device://connection` event. */
export const connect = (port: string) => invoke<void>("connect", { port });
export const disconnect = () => invoke<void>("disconnect");
/** One JSON-RPC call. Refused here with "generic_refused: <name>" (nothing is sent): `matter.code`, `room.commission`,
 * `room.pase`, `ir.raw.*` and `model.*` on every board (they have their own commands; the room calls carry the
 * thermometer's code), and any name with a character outside `[A-Za-z0-9._]`. */
export const rpcCall = (method: string, params: unknown = {}, timeoutMs = 5000) =>
  invoke<unknown>("rpc_call", { method, params, timeoutMs });
/** A thermometer / room-temperature call. The thermometer's code goes to the board and nowhere else. */
export type RoomCall =
  | { kind: "get" }
  | { kind: "sensor_status" }
  | { kind: "discover"; seconds: number }
  | { kind: "discovered" }
  | { kind: "commission"; code: string; index: number }
  | { kind: "commission_status" }
  | { kind: "set"; celsius: number }
  /** Removes the registered thermometer (no reboot). Ask the user first. */
  | { kind: "forget" };
export const roomCall = (call: RoomCall) => invoke<Record<string, unknown>>("room_call", { call });
export const getSettings = () => invoke<Settings>("get_settings");
export const setSettings = (settings: Settings) => invoke<void>("set_settings", { settings });
/** Asks for a file name in a save dialog and writes the lines (masked again) there. Returns the path, or null when cancelled. */
export const saveLog = (lines: string[]) => invoke<string | null>("save_log", { lines });

/** The connection as the worker holds it now (a page that reloads asks this). */
export const connectionState = () => invoke<ConnectionState>("connection_state");
/** A folder dialog. Returns the folder, or null when cancelled. */
export const pickFolder = () => invoke<string | null>("pick_folder");
export const listModels = () => invoke<ModelEntry[]>("list_models");
export const addModelFolder = (path: string) => invoke<void>("add_model_folder", { path });
export const removeModelFolder = (path: string) => invoke<void>("remove_model_folder", { path });
/** Sends the folder's definition, then waits for the board to restart. Rejects with "reconnect_failed" when it does not come back. */
export const sendModel = (path: string) => invoke<void>("send_model", { path });
/** Asks the device for the pairing code. Call it only when the user pressed the button. */
export const pairingCode = () => invoke<PairingCode>("pairing_code");
export const matterStatus = () => invoke<Record<string, unknown>>("matter_status");
/** Runs the action. `confirm` is true only after the user agreed in this screen's own dialog. */
export const deviceAction = (kind: DeviceActionKind, confirm: boolean) => invoke<unknown>("device_action", { kind, confirm });
export const checkFolder = (path: string) => invoke<CheckView>("check_folder", { path });
export const checkAll = () => invoke<CheckView[]>("check_all");
/** The fields and commands of the model on the device. Rejects with a message when the device holds no model. */
export const controlSchema = () => invoke<ModelSchema>("control_schema");
export const acGet = () => invoke<AcState>("ac_get");
/** Sends only the fields in `change`; the device applies its rules and sends the signal. */
export const acSet = (change: Record<string, unknown>) => invoke<AcState>("ac_set", { change });
/** Sends the current state again. */
export const acSend = () => invoke<unknown>("ac_send");
export const acCommand = (name: string) => invoke<unknown>("ac_command", { name });

/** "first" erases the whole flash and writes everything; "update" writes the app only. */
export type FlashMode = "first" | "update";
/** `flash://progress`. While writing, `done`/`total` are bytes; in the other stages both are 0. */
export type FlashProgress = { stage: "connect" | "erase" | "write" | "reconnect"; done: number; total: number };
/** The version of the firmware that ships with the app. Rejects ("firmware_failed: ...") when there is none. */
export const bundledFirmware = () => invoke<{ version: string }>("bundled_firmware");
/** Writes the bundled firmware to the board on `port`, then reconnects if the app was connected. Rejects with
 * "<stage>_failed: ...", "reconnect_failed", "no_port: ..." or "busy: ...". */
export const flashFirmware = (mode: FlashMode, port: string) => invoke<void>("flash_firmware", { mode, port });

export const onLog = (cb: (l: LogLine) => void): Promise<UnlistenFn> => listen<LogLine>("device://log", (e) => cb(e.payload));
export const onConnection = (cb: (c: ConnectionState) => void): Promise<UnlistenFn> =>
  listen<ConnectionState>("device://connection", (e) => cb(e.payload));
export const onNotify = (cb: (n: DeviceNotify) => void): Promise<UnlistenFn> =>
  listen<DeviceNotify>("device://notify", (e) => cb(e.payload));
export const onProgress = (cb: (p: SendProgress) => void): Promise<UnlistenFn> =>
  listen<SendProgress>("device://progress", (e) => cb(e.payload));
export const onFlashProgress = (cb: (p: FlashProgress) => void): Promise<UnlistenFn> =>
  listen<FlashProgress>("flash://progress", (e) => cb(e.payload));

export function errorText(e: unknown): string {
  return typeof e === "string" ? e : e instanceof Error ? e.message : String(e);
}

/** Re-exported so existing imports keep working (the helper lives in mask.ts for node tests). */
export { maskCodes };

/** Error tokens the app side sends as "token" or "token: detail", and the dictionary key of the sentence for each. */
const ERROR_KEYS: Record<string, string> = {
  worker_stopped: "err.worker_stopped",
  not_connected: "err.not_connected",
  generic_refused: "err.generic_refused",
  timeout: "err.timeout",
  serial_io: "err.serial_io",
  handshake_timeout: "err.handshake_timeout",
  confirm_required: "err.confirm_required",
  unknown_action: "err.unknown_action",
  needs_object: "err.needs_object",
  invalid_definition: "err.invalid_definition",
  stored_not_json: "err.stored_not_json",
  qr_failed: "err.qr_failed",
  unknown_mode: "err.unknown_mode",
  reconnect_failed: "err.reconnect_failed",
  unsupported: "err.unsupported",
  room_unsupported: "err.room_unsupported",
  NO_MATTER: "err.no_matter",
  room_registered: "err.room_registered",
  room_busy: "err.room_busy",
  bad_code: "err.bad_code",
  bad_value: "err.bad_value",
  exclusive: "err.exclusive",
  out_of_range: "err.out_of_range",
  bad_type: "err.bad_type",
  no_model: "control.noModel",
};

/** The screen's sentence for a known error token (the text after ":" is the {detail}), or null for any other text. */
export function knownError(text: string): string | null {
  const m = /^([A-Za-z_]+)(?::\s*([\s\S]*))?$/.exec(text.trim());
  // hasOwn: a token such as "constructor" must not find a member of Object.prototype.
  const key = m && Object.hasOwn(ERROR_KEYS, m[1]) ? ERROR_KEYS[m[1]] : undefined;
  if (!m || !key) return null;
  const detail = (m[2] ?? "").trim();
  if (m[1] === "handshake_timeout") {
    // "<seconds>; <the last error>": the seconds and the last error (a token too) are words of their own.
    const at = detail.indexOf(";");
    const seconds = at < 0 ? detail : detail.slice(0, at).trim();
    const last = at < 0 ? "" : detail.slice(at + 1).trim();
    return t(key, { seconds, last: (last && knownError(last)) || last });
  }
  return t(key, { detail });
}

/** An error as the user reads it: a known token in the dictionary's words, anything else as is. Pairing codes are masked. */
export function deviceError(e: unknown): string {
  const text = maskCodes(errorText(e));
  return knownError(text) ?? text;
}
