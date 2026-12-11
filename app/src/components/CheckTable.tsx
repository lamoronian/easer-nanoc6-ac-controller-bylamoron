"use client";
import type { CheckCell, CheckView } from "../lib/device";
import { t } from "../i18n";

function Cell({ cell }: { cell: CheckCell }) {
  return (
    <td className={`check-${cell.status}`} title={cell.message ?? undefined}>
      {t(`check.mark.${cell.status}`)}
    </td>
  );
}

/** The check result of one model folder: a row per capture, a column per check. */
function One({ view }: { view: CheckView }) {
  const failedCells = view.rows.flatMap((r) =>
    (["wave", "rebuild", "rewave", "expect"] as const)
      .filter((k) => r[k].status === "fail")
      .map((k) => `${r.name} / ${t(`check.col.${k}`)}: ${r[k].message ?? ""}`),
  );
  return (
    <div className="checkview">
      <h3>
        {view.model}{" "}
        <span className="status">
          <span className={view.passed ? "status-dot ok" : "status-dot bad"} aria-hidden="true" />
          {view.passed ? t("check.passed") : t("check.failed", { n: view.failures })}
        </span>
      </h3>
      <p className="muted">{t("check.counts", { captures: view.captures, expect: view.expect })}</p>
      {view.rows.length > 0 && (
        <div className="table-wrap">
          <table className="grid">
            <thead>
              <tr>
                <th>{t("check.col.capture")}</th>
                <th>{t("check.col.wave")}</th>
                <th>{t("check.col.rebuild")}</th>
                <th>{t("check.col.rewave")}</th>
                <th>{t("check.col.expect")}</th>
              </tr>
            </thead>
            <tbody>
              {view.rows.map((r) => (
                <tr key={r.name}>
                  <th scope="row">{r.name}</th>
                  <Cell cell={r.wave} />
                  <Cell cell={r.rebuild} />
                  <Cell cell={r.rewave} />
                  <Cell cell={r.expect} />
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
      {view.problems.length > 0 && (
        <>
          <h4>{t("check.problems")}</h4>
          <ul className="small bad-text">
            {view.problems.map((p, i) => (
              <li key={i}>{p}</li>
            ))}
          </ul>
        </>
      )}
      {failedCells.length > 0 && (
        <ul className="small bad-text">
          {failedCells.map((m, i) => (
            <li key={i}>{m}</li>
          ))}
        </ul>
      )}
    </div>
  );
}

export default function CheckTable({ views }: { views: CheckView[] }) {
  return (
    <div>
      {views.map((v) => (
        <One key={v.folder} view={v} />
      ))}
    </div>
  );
}
