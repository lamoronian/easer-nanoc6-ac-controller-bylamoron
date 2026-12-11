// Pure helper (imports nothing from device.ts, Tauri or i18n) so node tests can load it.

/**
 * Hides anything in a text that looks like a pairing code: `MT:` / `MT%3A` payloads and runs of 11 or more digits
 * (a single `-` or space may sit between two digits). The device never sends one in these replies; this is a second guard.
 */
export function maskCodes(text: string): string {
  return text
    .replace(/MT:[0-9A-Z.-]+/g, "MT:<code>")
    .replace(/(MT%3A)[0-9A-Z.-]+/gi, (_m, p: string) => `${p}<code>`)
    .replace(/\d(?:[- ]?\d)*/g, (run) => (run.replace(/\D/g, "").length >= 11 ? "<code>" : run));
}
