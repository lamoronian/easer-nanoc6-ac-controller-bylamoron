"use client";
import AuthorError from "../AuthorError";
import type { AuthorErr, Work } from "../../lib/authoring";
import { t } from "../../i18n";
import StatusLine from "./StatusLine";

export const PANELS = ["prepare", "guide", "diff", "yaml", "check", "try", "save"] as const;
export type Panel = (typeof PANELS)[number];

type Props = {
  work: Work;
  panel: Panel;
  busy: boolean;
  sending: boolean;
  error: AuthorErr | null;
  note: string | null;
  onClose: () => void;
  onPanel: (p: Panel) => void;
};

/** The top of an open work: its name, the way out, the seven steps, and the latest error or note. */
export default function WorkBar({ work, panel, busy, sending, error, note, onClose, onPanel }: Props) {
  return (
    <div className="author-bar">
      <div className="row">
        <div className="row-body">
          <div className="what">
            <h2>{t("author.workHeading", { heading: [work.meta.maker, work.meta.remote].filter(Boolean).join(" ") || work.meta.model })}</h2>
            <span className="muted small">{t("author.workId", { id: work.id })}</span>
          </div>
        </div>
        <button type="button" onClick={onClose} disabled={busy || sending}>
          {t("author.close")}
        </button>
      </div>
      <nav className="seg" aria-label={t("author.panels")}>
        {PANELS.map((p, i) => (
          <button key={p} type="button" className={panel === p ? "active" : ""} aria-current={panel === p ? "step" : undefined} onClick={() => onPanel(p)} disabled={sending}>
            {t("author.panel.label", { n: i + 1, name: t(`author.panel.${p}`) })}
          </button>
        ))}
      </nav>
      <AuthorError error={error} />
      {note && (
        <StatusLine role="status">{note}</StatusLine>
      )}
    </div>
  );
}
