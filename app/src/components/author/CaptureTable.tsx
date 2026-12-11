"use client";
import { labelText, type Work } from "../../lib/authoring";
import { t } from "../../i18n";

/** The signals recorded so far, one row each, with a button that removes it. */
export default function CaptureTable({ work, busy, onRemove }: { work: Work; busy: boolean; onRemove: (index: number) => void }) {
  if (work.captures.length === 0) return <p className="muted">{t("author.cap.none")}</p>;
  return (
    <div className="table-wrap">
      <table className="grid">
        <thead>
          <tr>
            <th>{t("author.cap.name")}</th>
            <th>{t("author.cap.labels")}</th>
            <th>{t("author.cap.intervals")}</th>
            <th />
          </tr>
        </thead>
        <tbody>
          {work.captures.map((c, i) => (
            <tr key={c.name}>
              <th scope="row">{c.name}</th>
              <td>{labelText(c)}</td>
              <td>{t("author.cap.count", { n: c.us.length })}</td>
              <td className="actions">
                <button type="button" onClick={() => onRemove(i)} disabled={busy}>
                  {t("author.cap.remove")}
                </button>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}
