"use client";
import { useEffect, useId, useState } from "react";
import { modeLabel, type FieldSuggestion, type NumericRange } from "../../lib/authoring";
import { t } from "../../i18n";
import { encodingText, placeText, rangeText } from "./fieldText";
import StatusLine from "./StatusLine";

type Props = {
  field: FieldSuggestion;
  /** The name it has in the work, when it is already kept. */
  original: string | null;
  /** The name the captures' labels use for it now (a suggestion's setting key), renamed with the field. */
  replaces: string | null;
  modes: string[];
  busy: boolean;
  onSave: (f: FieldSuggestion, replaces: string | null) => void;
  onCancel: () => void;
};

/** Edits one field before it is kept: its name, and for a number the range (RT6c: what the captures showed can be
 * narrower than what the AC takes, so the user confirms it and can widen it here). */
export default function FieldEditor({ field, original, replaces, modes, busy, onSave, onCancel }: Props) {
  // Only a scaled number has a range to widen; a table lists its values (more need the YAML editor).
  const nameId = useId();
  const numeric = field.encoding !== "bool" && "linear" in field.encoding;
  const [name, setName] = useState(field.name);
  const [hasRange, setHasRange] = useState(field.range !== null);
  const [min, setMin] = useState(field.range?.min ?? 0);
  const [max, setMax] = useState(field.range?.max ?? 0);
  const [def, setDef] = useState(field.range?.default ?? 0);
  const [perMode, setPerMode] = useState<[string, number, number][]>(field.range?.per_mode.map(([m, [lo, hi]]) => [m, lo, hi]) ?? []);

  useEffect(() => {
    setName(field.name);
    setHasRange(field.range !== null);
    setMin(field.range?.min ?? 0);
    setMax(field.range?.max ?? 0);
    setDef(field.range?.default ?? 0);
    setPerMode(field.range?.per_mode.map(([m, [lo, hi]]) => [m, lo, hi]) ?? []);
  }, [field]);

  // An empty number box is NaN here (not 0): it blocks saving until it is filled.
  const rangeNumbers = hasRange ? [min, max, def, ...perMode.flatMap(([, lo, hi]) => [lo, hi])] : [];
  const incomplete = numeric && rangeNumbers.some((n) => !Number.isFinite(n));

  const save = () => {
    const range: NumericRange | null = !numeric
      ? field.range
      : hasRange
        ? { min, max, default: def, per_mode: perMode.map(([m, lo, hi]) => [m, [lo, hi]]) }
        : null;
    onSave({ ...field, name: name.trim(), range }, replaces);
  };
  const num = (v: number, set: (n: number) => void, label: string) => (
    <input
      type="number"
      value={Number.isFinite(v) ? v : ""}
      onChange={(e) => set(e.target.value.trim() === "" ? NaN : Math.round(Number(e.target.value)))}
      aria-label={label}
    />
  );

  return (
    <div className="card author-form field-editor">
      <h3>{original ? t("author.field.editHeading", { name: original }) : t("author.field.newHeading")}</h3>
      <div className="row field">
        <label htmlFor={nameId}>{t("author.field.name")}</label>
        <input id={nameId} value={name} onChange={(e) => setName(e.target.value)} />
      </div>
      <p className="small">{placeText(field)}</p>
      <p className="small">{encodingText(field.encoding)}</p>
      {!numeric && field.range && <p className="small">{t("author.field.captured", { range: rangeText(field.range) })}</p>}
      {numeric && (
        <>
          {field.range && <p className="small">{t("author.field.captured", { range: rangeText(field.range) })}</p>}
          <label className="inline">
            <input type="checkbox" checked={hasRange} onChange={(e) => setHasRange(e.target.checked)} />
            {t("author.field.useRange")}
          </label>
          {hasRange && (
            <>
              <p className="muted small">{t("author.field.widenHint")}</p>
              <div className="row field">
                <span className="what">{t("author.field.min")}</span>
                {num(min, setMin, t("author.field.min"))}
                <span className="what">{t("author.field.max")}</span>
                {num(max, setMax, t("author.field.max"))}
                <span className="what">{t("author.field.default")}</span>
                {num(def, setDef, t("author.field.default"))}
              </div>
              {perMode.map(([m, lo, hi], i) => (
                <div className="row field" key={i}>
                  <span className="what">{t("author.field.perMode")}</span>
                  <select value={m} onChange={(e) => setPerMode((p) => p.map((x, j) => (j === i ? [e.target.value, x[1], x[2]] : x)))} aria-label={t("author.field.perMode")}>
                    {(modes.includes(m) ? modes : [m, ...modes]).map((mm) => (
                      <option key={mm} value={mm}>
                        {modeLabel(mm)}
                      </option>
                    ))}
                  </select>
                  {num(lo, (n) => setPerMode((p) => p.map((x, j) => (j === i ? [x[0], n, x[2]] : x))), t("author.field.min"))}
                  <span>{t("author.setup.to")}</span>
                  {num(hi, (n) => setPerMode((p) => p.map((x, j) => (j === i ? [x[0], x[1], n] : x))), t("author.field.max"))}
                  <button type="button" onClick={() => setPerMode((p) => p.filter((_, j) => j !== i))}>
                    {t("author.field.removeMode")}
                  </button>
                </div>
              ))}
              {modes.length > 0 && (
                <div className="toolbar">
                  <button type="button" onClick={() => setPerMode((p) => [...p, [modes[0], min, max]])}>
                    {t("author.field.addMode")}
                  </button>
                </div>
              )}
            </>
          )}
        </>
      )}
      <div className="toolbar">
        <button type="button" onClick={onCancel} disabled={busy}>
          {t("dialog.cancel")}
        </button>
        {/* Secondary: the step's one primary button is "make the draft". */}
        <button type="button" onClick={save} disabled={busy || name.trim() === "" || incomplete}>
          {t("author.field.keep")}
        </button>
      </div>
      {incomplete && (
        <StatusLine bad small>
          {t("author.field.needNumbers")}
        </StatusLine>
      )}
    </div>
  );
}
