"use client";
import { useEffect, useId, useRef, useState } from "react";
import {
  captureLabel,
  cleanLabel,
  modeLabel,
  RAW_MAX,
  valueText,
  type GuideStep,
  type SettingMap,
  type SettingValue,
  type Work,
} from "../lib/authoring";
import { t } from "../i18n";
import CaptureTable from "./author/CaptureTable";
import StatusLine from "./author/StatusLine";

/** A signal the device sent while capturing, not yet recorded. */
export type Pending = { seq: number; count: number; truncated: boolean };

/** The settings the guide itself asks for; any other key of a step is one of the model's own items. */
const GUIDE_KEYS = ["power", "mode", "temp", "fan", "swing"];

/** The capture name of a step (without its number): the step, then the values it asks for. */
export function stepLabel(step: GuideStep): string {
  const parts = [step.key.replace("author.step.", "")];
  for (const [k, v] of Object.entries(step.settings)) {
    if (k === "power") continue;
    if (typeof v === "boolean") {
      if (!GUIDE_KEYS.includes(k)) parts.push(k);
    } else parts.push(String(v));
  }
  return cleanLabel(parts.join("_"));
}

/** The words of a step's request. */
function stepText(step: GuideStep): string {
  const s = step.settings;
  const extra = Object.keys(s).find((k) => !GUIDE_KEYS.includes(k)) ?? "";
  return t(step.key, {
    mode: typeof s.mode === "string" ? modeLabel(s.mode) : "",
    temp: typeof s.temp === "number" ? s.temp : "",
    fan: typeof s.fan === "string" ? s.fan : "",
    extra,
  });
}

/** One setting the user checks on the remote's screen before recording. */
function SettingInput({ name, value, work, onChange }: { name: string; value: SettingValue; work: Work; onChange: (v: SettingValue) => void }) {
  if (typeof value === "boolean") {
    return (
      <label className="inline">
        <input type="checkbox" checked={value} onChange={(e) => onChange(e.target.checked)} />
        {valueText(value)}
      </label>
    );
  }
  if (typeof value === "number") {
    return <input type="number" value={value} onChange={(e) => {
          // An empty box is not a number: keep the last value instead of sending NaN.
          const n = Math.round(Number(e.target.value));
          if (e.target.value.trim() !== "" && Number.isFinite(n)) onChange(n);
        }}
        aria-label={name}
      />;
  }
  const choices = name === "mode" ? work.guide.modes : name === "fan" ? work.guide.fan_levels : null;
  if (choices && choices.length > 0) {
    return (
      <select value={value} onChange={(e) => onChange(e.target.value)} aria-label={name}>
        {(choices.includes(value) ? choices : [value, ...choices]).map((c) => (
          <option key={c} value={c}>
            {name === "mode" ? modeLabel(c) : c}
          </option>
        ))}
      </select>
    );
  }
  return <input value={value} onChange={(e) => onChange(e.target.value)} aria-label={name} />;
}

type Props = {
  work: Work;
  steps: GuideStep[];
  connected: boolean;
  capturing: boolean;
  pending: Pending | null;
  busy: boolean;
  onCapture: (on: boolean) => void;
  /** Records the pending signal as `label`, with the settings or as a command. */
  onRecord: (label: string, settings: SettingMap | null, command: string | null) => void;
  onStep: (step: number) => void;
  onRemove: (index: number) => void;
};

/** Step 2: the guide asks for one setting at a time; the user presses the remote, checks the settings and records. */
export default function GuideSteps({ work, steps, connected, capturing, pending, busy, onCapture, onRecord, onStep, onRemove }: Props) {
  const index = Math.min(work.guide.step, Math.max(steps.length - 1, 0));
  const step = steps[index] as GuideStep | undefined;
  const [values, setValues] = useState<SettingMap>({});
  const [command, setCommand] = useState("");

  // A new step starts from what it asks for.
  useEffect(() => {
    setValues(step ? { ...step.settings } : {});
  }, [step]);

  const recorded = new Set(work.captures.map((c) => captureLabel(c.name)));
  const isCommand = step?.key === "author.step.command";
  const label = step ? (isCommand ? cleanLabel(`cmd_${command}`) : stepLabel(step)) : "";
  const canRecord = !!step && !!pending && !pending.truncated && !busy && (!isCommand || command.trim() !== "");

  const record = () => {
    if (!step || !pending) return;
    if (isCommand) onRecord(label, null, command.trim());
    else onRecord(label, values, null);
  };

  // The current row of the list stays in view when the step changes.
  const list = useRef<HTMLUListElement>(null);
  useEffect(() => {
    const box = list.current;
    const row = box?.querySelector<HTMLElement>('[aria-current="step"]');
    if (!box || !row) return;
    if (row.offsetTop < box.scrollTop) box.scrollTop = row.offsetTop;
    else if (row.offsetTop + row.offsetHeight > box.scrollTop + box.clientHeight) box.scrollTop = row.offsetTop + row.offsetHeight - box.clientHeight;
  }, [index, steps]);

  const id = useId();

  return (
    <>
      <section className="section">
        <div className="row">
          <div className="row-body">
            <div className="what">
              {capturing ? (
                <StatusLine role="status">{t("author.capture.on")}</StatusLine>
              ) : (
                <span className="muted">{connected ? t("author.capture.off") : t("author.capture.needConnection")}</span>
              )}
            </div>
          </div>
          {capturing ? (
            <button type="button" onClick={() => onCapture(false)} disabled={busy}>
              {t("author.capture.stop")}
            </button>
          ) : (
            <button type="button" className="primary" onClick={() => onCapture(true)} disabled={!connected || busy}>
              {t("author.capture.start")}
            </button>
          )}
        </div>
      </section>

      {steps.length === 0 || !step ? (
        <section className="section">
          <p className="muted">{t("author.guide.noSteps")}</p>
        </section>
      ) : (
        <section className="section">
          <ul className="rows steplist" ref={list} aria-label={t("author.guide.jump")}>
            {steps.map((s, i) => {
              const done = recorded.has(s.key === "author.step.command" ? "" : stepLabel(s));
              const mark = done ? t("author.guide.doneMark") : "";
              return (
                <li key={i}>
                  <button
                    type="button"
                    className="step-pick"
                    aria-current={i === index ? "step" : undefined}
                    aria-label={t("author.guide.option", { n: i + 1, text: stepText(s), mark })}
                    onClick={() => { if (i !== index) onStep(i); }}
                  >
                    <span className="step-no" aria-hidden="true">
                      {i + 1}
                    </span>
                    <span className="what" aria-hidden="true">
                      {mark}
                      {stepText(s)}
                    </span>
                  </button>
                </li>
              );
            })}
          </ul>
          <p className="muted small">{t("author.guide.position", { n: index + 1, total: steps.length })}</p>

          <div className="card author-form" aria-live="polite">
            <h3>{stepText(step)}</h3>
            {isCommand ? (
              <>
                <p className="muted small">{t("author.guide.commandHint")}</p>
                <div className="row field">
                  <label htmlFor={`${id}-command`}>{t("author.guide.commandName")}</label>
                  <input id={`${id}-command`} value={command} onChange={(e) => setCommand(e.target.value)} placeholder={t("author.guide.commandPlaceholder")} />
                </div>
              </>
            ) : (
              <>
                <p className="muted small">{t("author.guide.confirm")}</p>
                <div className="rows">
                  {Object.entries(values).map(([k, v]) => (
                    <div className="row field" key={k}>
                      <span className="what">{GUIDE_KEYS.includes(k) ? t(`author.setting.${k}`) : k}</span>
                      <SettingInput name={k} value={v} work={work} onChange={(nv) => setValues((prev) => ({ ...prev, [k]: nv }))} />
                    </div>
                  ))}
                </div>
              </>
            )}
            {!isCommand && recorded.has(label) && <p className="muted small">{t("author.guide.already")}</p>}

            {pending ? (
              pending.truncated ? (
                <StatusLine bad>{t("author.guide.truncated", { n: pending.count })}</StatusLine>
              ) : (
                <StatusLine>
                  {t("author.guide.received", { n: pending.count })}
                  {pending.count > RAW_MAX && <span className="muted small">{t("author.guide.tooLongToReplay", { max: RAW_MAX })}</span>}
                </StatusLine>
              )
            ) : (
              <p className="muted">{capturing ? t("author.guide.waiting") : t("author.guide.startFirst")}</p>
            )}

            <div className="toolbar">
              <button type="button" onClick={() => onStep(index - 1)} disabled={index === 0 || busy}>
                {t("author.guide.back")}
              </button>
              <button type="button" onClick={() => onStep(index + 1)} disabled={index >= steps.length - 1 || busy}>
                {t("author.guide.skip")}
              </button>
              {/* The one primary of this step: "start" while the capture is off, "record" while it runs. */}
              <button type="button" className={capturing ? "primary" : ""} onClick={record} disabled={!canRecord}>
                {t("author.guide.record")}
              </button>
            </div>
            <p className="muted small">{t("author.guide.redoHint")}</p>
          </div>
        </section>
      )}

      <section className="section">
        <h2>{t("author.cap.heading", { n: work.captures.length })}</h2>
        <CaptureTable work={work} busy={busy} onRemove={onRemove} />
      </section>
    </>
  );
}
