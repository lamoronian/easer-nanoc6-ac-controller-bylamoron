import { modeLabel, type Encoding, type FieldSuggestion, type NumericRange } from "../../lib/authoring";
import { t } from "../../i18n";

export function encodingText(e: Encoding): string {
  if (e === "bool") return t("author.enc.bool");
  if ("linear" in e) return t("author.enc.linear", { scale: e.linear.scale });
  return t("author.enc.table", { values: e.table.map(([n, raw]) => t("author.cap.pair", { key: n, value: raw })).join(t("author.cap.sep")) });
}

export function placeText(f: FieldSuggestion): string {
  return t("author.field.place", { frame: f.frame, from: f.bit, to: f.bit + f.width - 1, width: f.width });
}

export function rangeText(r: NumericRange): string {
  const modes = r.per_mode.map(([m, [lo, hi]]) => t("author.field.modeRange", { mode: modeLabel(m), min: lo, max: hi })).join(t("author.cap.sep"));
  return t("author.field.rangeText", { min: r.min, max: r.max, def: r.default }) + (modes ? t("author.field.modeRanges", { modes }) : "");
}
