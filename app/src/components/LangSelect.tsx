"use client";
import { useEffect, useLayoutEffect, useState } from "react";
import { detectLang, setLang as applyLang, t, useLang, type Lang } from "../i18n";
import { deviceError, getSettings, setSettings } from "../lib/device";

export default function LangSelect() {
  const { lang } = useLang();
  const [auto, setAuto] = useState(true);
  const [saveError, setSaveError] = useState<string | null>(null);

  // Until the settings arrive, use the OS language (the first render is Japanese, the source language).
  useLayoutEffect(() => applyLang(detectLang()), []);

  // The saved language, if any, wins over the OS language.
  useEffect(() => {
    getSettings()
      .then((s) => {
        if (s.language === "ja" || s.language === "en") {
          setAuto(false);
          applyLang(s.language);
        } else applyLang(detectLang());
      })
      .catch(() => applyLang(detectLang()));
  }, []);

  const change = (value: string) => {
    const next: Lang | null = value === "ja" || value === "en" ? value : null;
    setAuto(next === null);
    applyLang(next ?? detectLang());
    setSaveError(null);
    // A broken settings file is not overwritten (that would drop the model folders in it); the reason is shown instead.
    getSettings()
      .then((s) => setSettings({ ...s, language: next }))
      .catch((e) => setSaveError(deviceError(e)));
  };

  return (
    <label className="langselect">
      {t("lang.label")}
      <select value={auto ? "auto" : lang} onChange={(e) => change(e.target.value)}>
        <option value="auto">{t("lang.auto")}</option>
        <option value="ja">{t("lang.ja")}</option>
        <option value="en">{t("lang.en")}</option>
      </select>
      {saveError && (
        <span className="status bad small" role="status">
          {t("lang.saveFailed", { reason: saveError })}
        </span>
      )}
    </label>
  );
}
