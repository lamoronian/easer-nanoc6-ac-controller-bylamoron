"use client";
import { useEffect, useState } from "react";
import type { FieldInfo, Labels } from "../lib/device";
import { getLang, t, type Lang } from "../i18n";

/** The name for the screen's language, the other language when it is missing, else the key (設計 4.13). */
export function pickLabel(labels: Labels, lang: Lang, key: string): string {
  const [first, second] = lang === "ja" ? [labels.ja, labels.en] : [labels.en, labels.ja];
  return first ?? second ?? key;
}

/** The range of an int field for a mode: the mode's own range when the definition has one, else min..max. */
export function intRange(kind: { min: number; max: number; per_mode: [string, number, number][] }, mode: string | undefined): [number, number] {
  const own = mode === undefined ? undefined : kind.per_mode.find(([m]) => m === mode);
  return own ? [own[1], own[2]] : [kind.min, kind.max];
}

export function clamp(value: number, [min, max]: [number, number]): number {
  return Math.min(max, Math.max(min, value));
}

/** The text for an enum value: the model's own label when it has one, else the dictionary's generic name, else the value as written. */
function valueText(field: FieldInfo, name: string): string {
  const own = field.value_labels.find(([v]) => v === name);
  if (own) return pickLabel(own[1], getLang(), name);
  const key = `control.value.${name}`;
  const text = t(key);
  return text === key ? name : text;
}

type Props = {
  field: FieldInfo;
  label: string;
  /** The value to show (an edit, else the device's); `undefined` when the device did not report it. */
  value: unknown;
  /** The mode the range follows: the edited mode if there is one, else the device's. */
  mode: string | undefined;
  edited: boolean;
  disabled: boolean;
  /** The model's `when` is false for the effective values: the field is shown greyed and cannot be edited. */
  inapplicable: boolean;
  onChange: (value: unknown) => void;
};

export default function FieldControl({ field, label, value, mode, edited, disabled: busy, inapplicable, onChange }: Props) {
  const disabled = busy || inapplicable;
  const kind = field.kind;
  const id = `field-${field.name}`;
  const cls = (edited ? "row field edited" : "row field") + (inapplicable ? " inapplicable" : "");
  const hint = inapplicable ? <span className="muted small">{t("control.notApplicable")}</span> : null;

  if (kind === "bool") {
    return (
      <div className={cls}>
        <label htmlFor={id}>{label}</label>
        <input id={id} type="checkbox" checked={value === true} disabled={disabled} onChange={(e) => onChange(e.target.checked)} />
        {hint}
      </div>
    );
  }
  if ("enum" in kind) {
    return (
      <div className={cls}>
        <label htmlFor={id}>{label}</label>
        <select id={id} value={typeof value === "string" ? value : ""} disabled={disabled} onChange={(e) => onChange(e.target.value)}>
          {typeof value !== "string" && <option value="">{t("control.unset")}</option>}
          {kind.enum.map((v) => (
            <option key={v} value={v}>
              {valueText(field, v)}
            </option>
          ))}
        </select>
        {hint}
      </div>
    );
  }
  const range = intRange(kind.int, mode);
  return (
    <IntInput
      id={id}
      className={cls}
      label={label}
      value={typeof value === "number" ? value : undefined}
      range={range}
      hint={hint}
      unit={field.name === "temp" ? t("control.unit.temp") : ""}
      disabled={disabled}
      onChange={onChange}
    />
  );
}

/** A number box that keeps what is typed until it loses focus (or Enter), then clamps it to the range of the mode. */
function IntInput(props: {
  id: string;
  className: string;
  label: string;
  value: number | undefined;
  range: [number, number];
  unit: string;
  hint: React.ReactNode;
  disabled: boolean;
  onChange: (value: number) => void;
}) {
  const { id, className, label, value, range, unit, hint, disabled, onChange } = props;
  const [draft, setDraft] = useState<string | null>(null);

  // A new value from outside (the poll, a reset, another mode) replaces what was being typed.
  useEffect(() => setDraft(null), [value]);

  const commit = () => {
    if (draft === null) return;
    const n = Number(draft);
    setDraft(null);
    if (draft.trim() === "" || !Number.isFinite(n)) return;
    onChange(clamp(Math.round(n), range));
  };

  return (
    <div className={className}>
      <label htmlFor={id}>{label}</label>
      <input
        id={id}
        type="number"
        min={range[0]}
        max={range[1]}
        step={1}
        value={draft ?? (value === undefined ? "" : String(value))}
        disabled={disabled}
        onChange={(e) => setDraft(e.target.value)}
        onBlur={commit}
        onKeyDown={(e) => e.key === "Enter" && commit()}
      />
      {unit && <span className="muted">{unit}</span>}
      <span className="muted small">{t("control.range", { min: range[0], max: range[1] })}</span>
      {hint}
    </div>
  );
}
