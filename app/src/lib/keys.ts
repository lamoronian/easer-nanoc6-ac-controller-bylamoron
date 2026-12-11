/** The keys that reload the window: F5, and Ctrl/Cmd+R with or without Shift. */
export function isReloadKey(e: { key: string; ctrlKey: boolean; metaKey: boolean }): boolean {
  return e.key === "F5" || ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "r");
}
