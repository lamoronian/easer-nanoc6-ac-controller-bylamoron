// Pure helpers for the room-temperature screen. Imports nothing, so node --test can load it.
// Return values are i18n keys only; the texts live in ja.json / en.json.

const SOURCE_KEYS: Record<string, string> = {
  matter_binding: "room.source.sensor",
  fixed: "room.source.fixed",
  manual: "room.source.manual",
  grove: "room.source.grove",
};

const STEPS = new Set([
  "pase", "fabric", "failsafe", "csr", "root", "noc", "case", "complete", "done", "failed",
]);

export function sourceKey(source: unknown): string {
  if (typeof source === "string" && Object.hasOwn(SOURCE_KEYS, source)) return SOURCE_KEYS[source];
  return "room.source.unknown";
}

export function stepKey(step: unknown): string {
  return typeof step === "string" && STEPS.has(step) ? `room.step.${step}` : "room.step.unknown";
}

/** Returns the 11 or 21 ASCII digits of a thermometer code, or null. */
export function normalizeSensorCode(input: string): string | null {
  const s = input
    .replace(/[０-９]/g, (c) => String.fromCharCode(c.charCodeAt(0) - 0xfee0))
    .replace(/[－ー‐−]/g, "-")
    .replace(/\u3000/g, " ")
    .replace(/[\s-]+/g, "");
  return /^(\d{11}|\d{21})$/.test(s) ? s : null;
}

/** Whether a thermometer is registered, from `room.sensor_status`. Only a boolean `registered` decides: a missing or
 * non-boolean value is "unknown" (no registration steps are offered then), and `commission_status.step` is never
 * used (it can still read "done" after `room.forget`). */
export function regView(status: unknown): "unregistered" | "registered" | "unknown" {
  if (typeof status !== "object" || status === null) return "unknown";
  const r = (status as Record<string, unknown>).registered;
  return r === true ? "registered" : r === false ? "unregistered" : "unknown";
}

/** The board refuses the room calls with "NO_MATTER" while Matter is not running (it waits for a model definition). */
export function isNoMatter(errorText: string): boolean {
  return /^NO_MATTER(:|$)/.test(errorText.trim());
}

/** No failure: the board always sends `failed_at`, and `stepName(Idle)` ("idle") while nothing failed. */
const NOT_FAILED = new Set(["", "idle", "none"]);

export function commissionFinished(status: Record<string, unknown>): "running" | "ok" | "failed" {
  const step = status.step;
  // "complete" is the step that sends CommissioningComplete; it can still fail. Only "done" is the end.
  if (step === "done") return "ok";
  const failedAt = status.failed_at;
  if (step === "failed" || (typeof failedAt === "string" && !NOT_FAILED.has(failedAt))) return "failed";
  return "running";
}
