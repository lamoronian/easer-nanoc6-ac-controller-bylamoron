"use client";
import AuthorError from "../AuthorError";
import { NewWorkForm } from "../AuthorSetup";
import type { AuthorErr, DraftMeta } from "../../lib/authoring";
import { t } from "../../i18n";

type Props = {
  works: [string, string][];
  busy: boolean;
  error: AuthorErr | null;
  onResume: (id: string) => void;
  onCreate: (meta: DraftMeta) => void;
};

/** Without a work: resume one or start one. */
export default function AuthorHome({ works, busy, error, onResume, onCreate }: Props) {
  return (
    <div>
      <section className="section">
        <p className="muted">{t("author.intro")}</p>
        <AuthorError error={error} />
      </section>
      {works.length > 0 && (
        <section className="section">
          <h2>{t("author.works.heading")}</h2>
          <ul className="rows">
            {works.map(([id, heading]) => (
              <li key={id} className="row">
                <div className="row-body">
                  <div className="what">
                    {heading || t("author.works.unreadable")}
                    <span className="muted small">{id}</span>
                  </div>
                </div>
                <button type="button" onClick={() => onResume(id)} disabled={busy}>
                  {t("author.works.resume")}
                </button>
              </li>
            ))}
          </ul>
        </section>
      )}
      <section className="section">
        <h2>{t("author.works.new")}</h2>
        <NewWorkForm busy={busy} onCreate={onCreate} />
      </section>
    </div>
  );
}
