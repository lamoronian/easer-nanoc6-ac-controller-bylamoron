"use client";
import { GuideSetupForm } from "../AuthorSetup";
import type { GuideSetup, Work } from "../../lib/authoring";
import { t } from "../../i18n";

/** Step 1: what the AC has (modes, temperature range, fan levels), from which the guide is made. */
export default function PrepareStep({ work, busy, onSave }: { work: Work; busy: boolean; onSave: (g: GuideSetup) => void }) {
  return (
    <section className="section">
      <p className="muted">{t("author.prepare.intro")}</p>
      <GuideSetupForm work={work} busy={busy} onSave={onSave} />
    </section>
  );
}
