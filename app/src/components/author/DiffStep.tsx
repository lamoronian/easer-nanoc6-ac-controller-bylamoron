"use client";
import AuthorError from "../AuthorError";
import BitGrid, { frameRows, type Selection } from "../BitGrid";
import FieldPanel from "../FieldPanel";
import { authorError, type Analysis, type AuthorErr, type FieldSuggestion, type Work } from "../../lib/authoring";
import { t } from "../../i18n";

/** What the bit grid shows and how the user moves in it. */
export type GridView = {
  frame: number;
  base: "prev" | number;
  selection: Selection | null;
  onFrame: (frame: number) => void;
  onBase: (base: "prev" | number) => void;
  onSelect: (s: Selection) => void;
};

type Props = {
  work: Work;
  analysis: Analysis | null;
  analysisError: AuthorErr | null;
  busy: boolean;
  grid: GridView;
  onReanalyze: () => void;
  onDraft: () => void;
  onSuggest: (name: string) => Promise<FieldSuggestion | null>;
  onSaveField: (f: FieldSuggestion, replaces: string | null) => Promise<boolean>;
  onRemoveField: (name: string) => void;
};

/** Step 3: what differs between the captures, the bits of each frame, and the fields the user keeps. */
export default function DiffStep({ work, analysis, analysisError, busy, grid, onReanalyze, onDraft, onSuggest, onSaveField, onRemoveField }: Props) {
  const shownFrame = analysis && grid.frame < analysis.frames.length ? grid.frame : 0;
  const rows = analysis ? frameRows(analysis, work, shownFrame) : [];
  return (
    <div>
      <section className="section">
        <p className="muted">{t("author.diff.intro")}</p>
        <div className="toolbar">
          <button type="button" onClick={onReanalyze} disabled={busy}>
            {t("author.diff.reanalyze")}
          </button>
        </div>
        <AuthorError error={analysisError} />
        {analysis && (
          <>
            <p className="small">
              {t("author.diff.timing", {
                hm: analysis.timing.header[0] ?? 0,
                hs: analysis.timing.header[1] ?? 0,
                bm: analysis.timing.bit_mark,
                zs: analysis.timing.zero_space,
                os: analysis.timing.one_space,
                gap: analysis.timing.frame_gap,
                carrier: analysis.timing.carrier_hz,
              })}
            </p>
            <p className="small">{t("author.diff.order", { order: t(`author.order.${analysis.order}`) })}</p>
            <ul className="small notes">
              {analysis.frames.map((f, i) => {
                const c = analysis.checksums[i];
                return (
                  <li key={f.name}>
                    {t(f.command ? "author.diff.commandFrame" : "author.diff.stateFrame", { frame: f.name, n: f.length })}
                    {c ? t("author.diff.checksum", { kind: t(`author.sum.${c.kind}`), at: c.at, from: c.from, to: c.to }) : t("author.diff.noChecksum")}
                  </li>
                );
              })}
            </ul>
            {analysis.problem && <AuthorError error={authorError(analysis.problem)} />}
            {analysis.captures.some((c) => c.error) && (
              <ul className="small bad-text notes">
                {analysis.captures.map((c, i) => (c.error ? <li key={i}>{t("author.diff.captureError", { name: work.captures[i]?.name ?? "", reason: authorError(c.error).text })}</li> : null))}
              </ul>
            )}
            {analysis.frames.length > 0 && (
              <>
                <div className="toolbar wrap">
                  <div className="seg">
                    {analysis.frames.map((f, i) => (
                      <button
                        key={f.name}
                        type="button"
                        className={i === shownFrame ? "active" : ""}
                        aria-pressed={i === shownFrame}
                        onClick={() => {
                          grid.onFrame(i);
                          grid.onBase("prev");
                        }}
                      >
                        {t("author.diff.frameTab", { frame: f.name })}
                      </button>
                    ))}
                  </div>
                  <label className="inline">
                    {t("author.diff.base")}
                    <select value={grid.base === "prev" ? "prev" : String(grid.base)} onChange={(e) => grid.onBase(e.target.value === "prev" ? "prev" : Number(e.target.value))}>
                      <option value="prev">{t("author.diff.basePrev")}</option>
                      {rows.map(({ capture }) => (
                        <option key={capture} value={capture}>
                          {work.captures[capture]?.name}
                        </option>
                      ))}
                    </select>
                  </label>
                </div>
                <p className="muted small">{t("author.diff.legend")}</p>
                <BitGrid analysis={analysis} work={work} frame={shownFrame} base={grid.base} selection={grid.selection} onSelect={grid.onSelect} />
              </>
            )}
          </>
        )}
      </section>
      {analysis && (
        <>
          <FieldPanel work={work} analysis={analysis} selection={grid.selection} busy={busy} onSuggest={onSuggest} onSave={onSaveField} onRemove={onRemoveField} />
          <section className="section">
            <div className="toolbar">
              <button type="button" className="primary" onClick={onDraft} disabled={busy}>
                {t("author.diff.draft")}
              </button>
            </div>
          </section>
        </>
      )}
    </div>
  );
}
