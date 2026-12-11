// Typed wrappers around the definition maker's Tauri commands (design 4.8). The analysis runs in Rust; the screen
// only shows its results and the user's choices.
import { invoke } from "@tauri-apps/api/core";
import { errorText, knownError, maskCodes, type CheckView } from "./device";
import { t } from "../i18n";

/** What the user told about one setting: on/off, a number or a name. */
export type SettingValue = boolean | number | string;
export type SettingMap = Record<string, SettingValue>;
export type DraftMeta = { model: string; maker: string; remote: string; ac: string[]; author: string };
export type LabeledCapture = { name: string; us: number[]; settings: SettingMap; command: string | null };
export type Encoding = "bool" | { linear: { scale: number; offset: number } } | { table: [string, number][] };
/** What the captures showed about a number. `per_mode` is `[mode, [min, max]]`. */
export type NumericRange = { min: number; max: number; per_mode: [string, [number, number]][]; default: number };
/** A field: `bit` counts `byte * 8 + bit` from the start of the frame (bit 0 = the lowest bit of the byte). */
export type FieldSuggestion = { name: string; frame: string; bit: number; width: number; encoding: Encoding; range: NumericRange | null };
export type GuideSetup = { modes: string[]; ranges: [string, number, number][]; fan_levels: string[]; extras: string[]; step: number };
export type Work = { id: string; meta: DraftMeta; captures: LabeledCapture[]; names: FieldSuggestion[]; yaml: string | null; guide: GuideSetup };
/** `key` is a dictionary key; `settings` is what the step asks the user to set. */
export type GuideStep = { key: string; settings: SettingMap };
export type FixedGuess = { byte: number; value: number; mask: number };
export type ChecksumGuess = { kind: "sum8" | "xor8"; at: number; from: number; to: number };
export type Timing = {
  carrier_hz: number;
  preamble: number[];
  preamble_gap: number;
  header: number[];
  bit_mark: number;
  zero_space: number;
  one_space: number;
  frame_gap: number;
};
export type Analysis = {
  timing: Timing;
  order: "lsb" | "msb";
  shapes: { lengths: number[]; captures: number[] }[];
  frames: { name: string; length: number; command: boolean }[];
  fixed: FixedGuess[][];
  checksums: (ChecksumGuess | null)[];
  /** Each capture as frames of bytes, in the work's order. */
  captures: { frames: number[][]; error: string | null }[];
  /** Why no draft can be made yet ("code: detail"). */
  problem: string | null;
};

/** The most intervals one raw signal can have when it is sent again. */
export const RAW_MAX = 1024;
/** The modes the guide knows, in its order. */
export const KNOWN_MODES = ["auto", "cool", "heat", "dry", "fan"] as const;

export const workNew = (meta: DraftMeta) => invoke<Work>("work_new", { meta });
export const workLoad = (id: string) => invoke<Work>("work_load", { id });
/** `[id, heading]`, newest first. */
export const workList = () => invoke<[string, string][]>("work_list");
export const workSetGuide = (id: string, guide: GuideSetup) => invoke<Work>("work_set_guide", { id, guide });
export const guideSteps = (g: GuideSetup) =>
  invoke<GuideStep[]>("guide_steps", { modes: g.modes, ranges: g.ranges, fanLevels: g.fan_levels, extras: g.extras });
/** Starts capturing; each signal arrives as a `device://notify` with the method `ir.captured`. The capture runs
 * for a short lease (two minutes) that `captureRenew` extends, so a capture left behind ends soon. */
export const captureBegin = () => invoke<unknown>("capture_begin");
/** Extends the running capture; call it every `CAPTURE_RENEW_MS` while capturing. */
export const captureRenew = () => invoke<unknown>("capture_renew");
/** How often the screen renews the capture: half of its two-minute lease. */
export const CAPTURE_RENEW_MS = 60_000;
export const captureEnd = () => invoke<unknown>("capture_end");
/** Adds the received signal `seq`. A capture with the same `label` is replaced (a step done again). */
export const workAddCapture = (id: string, seq: number, label: string, settings: SettingMap | null, command: string | null) =>
  invoke<Work>("work_add_capture", { id, seq, label, settings, command });
export const workRemoveCapture = (id: string, index: number) => invoke<Work>("work_remove_capture", { id, index });
export const analyze = (id: string) => invoke<Analysis>("analyze", { id });
export const suggest = (id: string, name: string) => invoke<FieldSuggestion>("suggest", { id, name });
/** Adds or replaces a field; `replaces` is the old name when it was renamed. */
/** Keeps a field. `yaml` is the editor's text, when there is one: the field goes into it, not into an older copy. */
export const workSetField = (id: string, field: FieldSuggestion, replaces: string | null, yaml: string | null) =>
  invoke<Work>("work_set_field", { id, field, replaces, yaml });
export const workRemoveField = (id: string, name: string, yaml: string | null) => invoke<Work>("work_remove_field", { id, name, yaml });
/** Drafts `model.yaml` and keeps it in the work. */
export const draft = (id: string) => invoke<string>("draft", { id });
/** Keeps the YAML in the work and checks it against the captures. */
export const checkDraft = (id: string, yaml: string) => invoke<CheckView>("check_draft", { id, yaml });
export const trimDraft = (yaml: string) => invoke<{ yaml: string; trimmed: number }>("trim_draft", { yaml });
/** Sends the YAML to the device (after the core has loaded it) and waits for the board to restart. */
export const tryDraft = (id: string, yaml: string) => invoke<void>("try_draft", { id, yaml });
export const replay = (id: string, index: number) => invoke<unknown>("replay", { id, index });
export const defaultModelDir = () => invoke<string>("default_model_dir");
/** Saves `yaml` (the editor's text) under `dir/<maker>/<remote>` and returns that folder. Rejects with
 * "exists: ..." when it is there. */
export const saveDraft = (id: string, dir: string, overwrite: boolean, yaml: string | null) =>
  invoke<string>("save_draft", { id, dir, overwrite, yaml });
/** The folder `saveDraft` would write. Rejects with "not_absolute: ..." or "folder_name: ..." when it cannot. */
export const saveFolder = (id: string, dir: string) => invoke<string>("save_folder", { id, dir });
/** Changes the maker and the remote of a work (they name its folder). */
export const workSetNames = (id: string, maker: string, remote: string) => invoke<Work>("work_set_names", { id, maker, remote });

/** The error codes the definition maker's commands put before ":". */
const CODES = new Set([
  "not_pulse_distance",
  "too_few_signals",
  "inconsistent",
  "bad_name",
  "unsupported",
  "exists",
  "io",
  "truncated",
  "no_signal",
  "too_long",
  "no_work",
  "bad_id",
  "no_draft",
  "yaml",
  "invalid",
  "bad_capture",
  "command_is_state",
  "timing_outlier",
  "missing_fields",
  "folder_name",
  "not_absolute",
]);
/** Codes whose detail is data the sentence itself shows (a name, a count, a folder). */
const INLINE = new Set(["too_few_signals", "bad_name", "exists", "truncated", "too_long", "no_work", "bad_id", "missing_fields", "not_absolute"]);
/** Codes whose detail is "names; detail": the capture names go into the sentence, the rest is the technical part. */
const NAMED = new Set(["bad_capture", "command_is_state", "timing_outlier"]);

/** An error in the screen's own words: `text` from the dictionary, `detail` the technical part (or null). */
export type AuthorErr = { text: string; detail: string | null };

export function authorError(e: unknown): AuthorErr {
  const raw = maskCodes(errorText(e));
  if (raw === "reconnect_failed") return { text: t("author.err.reconnect_failed"), detail: null };
  const m = /^([a-z_]+):\s?([\s\S]*)$/.exec(raw);
  if (m && CODES.has(m[1])) {
    const detail = m[2].trim();
    if (NAMED.has(m[1])) {
      const at = detail.indexOf(";");
      const names = (at < 0 ? detail : detail.slice(0, at)).trim();
      const rest = at < 0 ? "" : detail.slice(at + 1).trim();
      return { text: t(`author.err.${m[1]}`, { names }), detail: rest || null };
    }
    if (m[1] === "folder_name") {
      // "maker", "remote" or "maker, remote": the boxes of the form, in the screen's words.
      const names = detail
        .split(",")
        .map((n) => n.trim())
        .filter((n) => n === "maker" || n === "remote")
        .map((n) => t(`author.meta.${n}`))
        .join(t("author.cap.sep"));
      return { text: t("author.err.folder_name", { names }), detail: null };
    }
    return INLINE.has(m[1]) ? { text: t(`author.err.${m[1]}`, { detail }), detail: null } : { text: t(`author.err.${m[1]}`), detail: detail || null };
  }
  // The app-wide tokens (not connected, timeout, ...) have their own sentences.
  const known = knownError(raw);
  if (known) return { text: known, detail: null };
  return { text: t("author.err.other"), detail: raw };
}

/** The code before ":" of an error, such as "exists". */
export function errorCode(e: unknown): string | null {
  return /^([a-z_]+):/.exec(errorText(e))?.[1] ?? null;
}

/** A mode name in the screen's words when the guide knows it, otherwise as the user typed it. */
export function modeLabel(mode: string): string {
  return (KNOWN_MODES as readonly string[]).includes(mode) ? t(`author.mode.${mode}`) : mode;
}

/** A setting value as text, in the screen's words for on and off. */
export function valueText(v: SettingValue): string {
  return typeof v === "boolean" ? t(v ? "author.value.on" : "author.value.off") : String(v);
}

/** What a capture was labeled with, in one line. */
export function labelText(c: LabeledCapture): string {
  if (c.command) return t("author.cap.command", { name: c.command });
  const pairs = Object.entries(c.settings).map(([k, v]) => t("author.cap.pair", { key: k, value: valueText(v) }));
  return pairs.length > 0 ? pairs.join(t("author.cap.sep")) : t("author.cap.nothing");
}

/** The part of a capture name after its number (`07_temp_cool_25` -> `temp_cool_25`). */
export function captureLabel(name: string): string {
  return name.replace(/^\d+_/, "");
}

/** A label made safe the same way the app's Rust side makes it (letters, digits, `-`; the rest become `_`). */
export function cleanLabel(label: string): string {
  const s = label.replace(/[^A-Za-z0-9-]/g, "_").slice(0, 48);
  return s.replace(/_/g, "") === "" ? "signal" : s;
}

/** Splits a list the user typed ("auto, quiet, 1" or with "、" or spaces). */
export function splitList(text: string): string[] {
  return text
    .split(/[,、\s]+/)
    .map((s) => s.trim())
    .filter((s) => s !== "");
}

/** The folder name the app's Rust side makes from a maker or remote name: lowercase letters, digits and `_`, the
 * rest become one `-`. `null` when it would hold no letter or digit (the name cannot be saved). */
export function folderSlug(text: string): string | null {
  let s = "";
  for (const c of text.trim().toLowerCase()) {
    if (/^[a-z0-9_]$/.test(c)) s += c;
    else if (!s.endsWith("-")) s += "-";
  }
  s = s.replace(/^-+|-+$/g, "");
  return /[a-z0-9]/.test(s) ? s : null;
}
