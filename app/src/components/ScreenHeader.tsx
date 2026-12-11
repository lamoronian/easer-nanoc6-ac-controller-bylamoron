"use client";
import { t } from "../i18n";
import type { Tab } from "../lib/tabs";

export default function ScreenHeader({ tab }: { tab: Tab }) {
  return (
    <header className="screen-header">
      <span className="screen-tag">{t(`tab.${tab}`)}</span>
      <h1>{t(`screen.${tab}.title`)}</h1>
      <p className="screen-lead">{t(`screen.${tab}.lead`)}</p>
    </header>
  );
}
