"use client";
import { useEffect, useRef } from "react";
import type { CheckView } from "../lib/device";
import { t } from "../i18n";
import StatusLine from "./author/StatusLine";

/** How long the text must stay unchanged before it is checked. */
const CHECK_AFTER_MS = 1000;

type Props = {
  value: string;
  onChange: (text: string) => void;
  /** Called once the text has not changed for a second. */
  onCheck: (text: string) => void;
  checking: boolean;
  view: CheckView | null;
};

/** Step 4: the draft `model.yaml` as plain text. Every pause of a second checks it against the captures. */
export default function YamlEditor({ value, onChange, onCheck, checking, view }: Props) {
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const first = useRef(true);
  const check = useRef(onCheck);
  check.current = onCheck;

  useEffect(() => {
    // The text the editor opens with is checked by the screen itself; only edits wait here.
    if (first.current) {
      first.current = false;
      return;
    }
    if (timer.current) clearTimeout(timer.current);
    timer.current = setTimeout(() => check.current(value), CHECK_AFTER_MS);
    return () => {
      if (timer.current) clearTimeout(timer.current);
    };
  }, [value]);

  return (
    <div className="yaml-box">
      <textarea
        className="yaml-editor"
        value={value}
        onChange={(e) => onChange(e.target.value)}
        spellCheck={false}
        autoCapitalize="off"
        autoCorrect="off"
        aria-label={t("author.yaml.label")}
      />
      <div role="status">
        {checking || !view ? (
          <p className="muted">{checking ? t("author.yaml.checking") : t("author.yaml.notChecked")}</p>
        ) : (
          <StatusLine bad={!view.passed}>
            {view.passed ? t("author.yaml.passed", { n: view.rows.length }) : t("author.yaml.failed", { n: view.failures })}
          </StatusLine>
        )}
      </div>
    </div>
  );
}
