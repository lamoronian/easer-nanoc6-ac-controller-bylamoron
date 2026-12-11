"use client";
import { labelText, type Analysis, type Work } from "../lib/authoring";
import { t } from "../i18n";

/** A range of bits of one frame, in `model.yaml` numbering (`byte * 8 + bit`). */
export type Selection = { frame: number; start: number; end: number };

/** The rows of a frame: the captures that carry it, and where the frame is in each of them. */
export function frameRows(analysis: Analysis, work: Work, frame: number): { capture: number; at: number }[] {
  const f = analysis.frames[frame];
  if (!f) return [];
  if (f.command) {
    return work.captures.flatMap((c, i) => (c.command !== null && analysis.captures[i]?.frames.length === 1 ? [{ capture: i, at: 0 }] : []));
  }
  return (analysis.shapes[0]?.captures ?? []).map((i) => ({ capture: i, at: frame }));
}

function bitOf(bytes: number[] | undefined, p: number): number {
  if (!bytes || p / 8 >= bytes.length) return 0;
  return (bytes[Math.floor(p / 8)] >> p % 8) & 1;
}

type Props = {
  analysis: Analysis;
  work: Work;
  frame: number;
  /** "prev" compares each row with the row above; a number compares every row with that capture. */
  base: "prev" | number;
  selection: Selection | null;
  onSelect: (s: Selection) => void;
};

/**
 * Step 3: the bits of one frame, a row per capture. A bit that differs from the row above (or from the chosen
 * base capture) is coloured; fixed bits, the checksum byte and the bits of the accepted fields are marked. Click a
 * bit to start a range and shift-click to end it.
 */
export default function BitGrid({ analysis, work, frame, base, selection, onSelect }: Props) {
  const f = analysis.frames[frame];
  if (!f) return null;
  const bits = f.length * 8;
  const rows = frameRows(analysis, work, frame);
  const fixed = analysis.fixed[frame] ?? [];
  const checksum = analysis.checksums[frame];
  const fixedAt = (p: number) => fixed.some((g) => g.byte === Math.floor(p / 8) && (g.mask >> p % 8) & 1);
  const fieldAt = (p: number) => work.names.find((n) => n.frame === f.name && p >= n.bit && p < n.bit + n.width);
  const selected = (p: number) => selection !== null && selection.frame === frame && p >= Math.min(selection.start, selection.end) && p <= Math.max(selection.start, selection.end);
  const baseBytes = typeof base === "number" ? analysis.captures[base]?.frames[f.command ? 0 : frame] : undefined;

  const click = (p: number, shift: boolean) => {
    if (shift && selection && selection.frame === frame) onSelect({ frame, start: selection.start, end: p });
    else onSelect({ frame, start: p, end: p });
  };

  const columns = Array.from({ length: bits }, (_, p) => p);
  return (
    <div className="bitgrid-wrap">
      <table className="bitgrid">
        <thead>
          <tr>
            <th />
            {Array.from({ length: f.length }, (_, b) => (
              <th key={b} colSpan={8} className={checksum && checksum.at === b ? "byte sum" : "byte"}>
                {t("author.grid.byte", { n: b })}
              </th>
            ))}
          </tr>
          <tr>
            <th />
            {columns.map((p) => {
              const field = fieldAt(p);
              return (
                <th
                  key={p}
                  className={`bitno${selected(p) ? " sel" : ""}${field ? " kept-field" : ""}`}
                  title={t("author.grid.bitTitle", { byte: Math.floor(p / 8), bit: p % 8, p, field: field?.name ?? "" })}
                  onClick={(e) => click(p, e.shiftKey)}
                >
                  {p % 8}
                </th>
              );
            })}
          </tr>
        </thead>
        <tbody>
          {rows.map(({ capture, at }, r) => {
            const bytes = analysis.captures[capture]?.frames[at];
            const prev = r > 0 ? analysis.captures[rows[r - 1].capture]?.frames[rows[r - 1].at] : undefined;
            const against = base === "prev" ? prev : baseBytes;
            const c = work.captures[capture];
            return (
              <tr key={capture}>
                <th scope="row" className="rowname" title={c ? labelText(c) : ""}>
                  {c?.name}
                </th>
                {columns.map((p) => {
                  const v = bitOf(bytes, p);
                  const changed = against !== undefined && bitOf(against, p) !== v;
                  const cls = [
                    v ? "one" : "zero",
                    changed ? "changed" : "",
                    fixedAt(p) ? "fixed" : "",
                    checksum && checksum.at === Math.floor(p / 8) ? "sum" : "",
                    selected(p) ? "sel" : "",
                    p % 8 === 7 ? "edge" : "",
                  ].join(" ");
                  return (
                    <td key={p} className={cls} onClick={(e) => click(p, e.shiftKey)}>
                      {v}
                    </td>
                  );
                })}
              </tr>
            );
          })}
        </tbody>
      </table>
    </div>
  );
}
