"use client";
import { useState } from "react";
import type { Analysis, FieldSuggestion, Work } from "../lib/authoring";
import type { Selection } from "./BitGrid";
import ConfirmDialog from "./ConfirmDialog";
import FieldEditor from "./author/FieldEditor";
import { encodingText, placeText, rangeText } from "./author/fieldText";
import StatusLine from "./author/StatusLine";
import { t } from "../i18n";

type Props = {
  work: Work;
  analysis: Analysis;
  selection: Selection | null;
  busy: boolean;
  onSuggest: (name: string) => Promise<FieldSuggestion | null>;
  onSave: (f: FieldSuggestion, replaces: string | null) => Promise<boolean>;
  onRemove: (name: string) => void;
};

/** Step 3 below the grid: the settings the captures were labeled with (the app suggests where each lives), the
 * selected bits as a new field, and the fields kept so far. */
export default function FieldPanel({ work, analysis, selection, busy, onSuggest, onSave, onRemove }: Props) {
  const [editing, setEditing] = useState<{ field: FieldSuggestion; original: string | null; replaces: string | null } | null>(null);
  const [newName, setNewName] = useState("");
  const [newKind, setNewKind] = useState<"bool" | "int">("bool");

  const kept = new Set(work.names.map((f) => f.name));
  const stated = [...new Set(work.captures.flatMap((c) => Object.keys(c.settings)))].sort();
  const frame = selection ? analysis.frames[selection.frame] : undefined;
  const width = selection ? Math.abs(selection.end - selection.start) + 1 : 0;

  const fromSelection = () => {
    if (!selection || !frame) return;
    const bit = Math.min(selection.start, selection.end);
    const kind = width === 1 ? newKind : "int";
    setEditing({
      field: { name: newName.trim(), frame: frame.name, bit, width, encoding: kind === "bool" ? "bool" : { linear: { scale: 1, offset: 0 } }, range: null },
      original: null,
      replaces: null,
    });
  };

  /** Keeping a field under the name of another kept field replaces that one; ask before it does. */
  const [replaceAsk, setReplaceAsk] = useState<{ f: FieldSuggestion; replaces: string | null } | null>(null);

  const doSave = async (f: FieldSuggestion, replaces: string | null) => {
    if (await onSave(f, replaces)) setEditing(null);
  };

  const save = async (f: FieldSuggestion, replaces: string | null) => {
    if (kept.has(f.name) && f.name !== editing?.original) setReplaceAsk({ f, replaces });
    else await doSave(f, replaces);
  };

  return (
    <>
      <section className="section">
        <h2>{t("author.fields.suggestHeading")}</h2>
        {work.yaml !== null && (
          <StatusLine bad small>
            {t("author.fields.yamlRewritten")}
          </StatusLine>
        )}
        <p className="muted">{t("author.fields.suggestIntro")}</p>
        {stated.length === 0 ? (
          <p className="muted">{t("author.fields.noneStated")}</p>
        ) : (
          <div className="toolbar wrap">
            {stated.map((name) => (
              <button
                key={name}
                type="button"
                disabled={busy}
                onClick={async () => {
                  const s = await onSuggest(name);
                  // The setting key goes along, so renaming the suggestion renames the captures' labels too.
                  if (s) setEditing({ field: s, original: kept.has(name) ? name : null, replaces: name });
                }}
              >
                {kept.has(name) ? t("author.fields.suggestAgain", { name }) : t("author.fields.suggest", { name })}
              </button>
            ))}
          </div>
        )}
      </section>

      <section className="section author-form">
        <h2>{t("author.fields.selectHeading")}</h2>
        {selection && frame ? (
          <div className="row field">
            <span className="what small">{t("author.field.place", { frame: frame.name, from: Math.min(selection.start, selection.end), to: Math.max(selection.start, selection.end), width })}</span>
            <input value={newName} onChange={(e) => setNewName(e.target.value)} placeholder={t("author.fields.namePlaceholder")} aria-label={t("author.field.name")} />
            {width === 1 && (
              <select value={newKind} onChange={(e) => setNewKind(e.target.value === "int" ? "int" : "bool")} aria-label={t("author.fields.kind")}>
                <option value="bool">{t("author.enc.bool")}</option>
                <option value="int">{t("author.fields.kindInt")}</option>
              </select>
            )}
            <button type="button" onClick={fromSelection} disabled={busy || newName.trim() === ""}>
              {t("author.fields.fromSelection")}
            </button>
          </div>
        ) : (
          <p className="muted">{t("author.fields.selectHint")}</p>
        )}
        {editing && (
          <FieldEditor field={editing.field} original={editing.original} replaces={editing.replaces} modes={work.guide.modes} busy={busy} onSave={(f, r) => void save(f, r)} onCancel={() => setEditing(null)} />
        )}
      </section>

      {replaceAsk && (
        <ConfirmDialog
          title={t("author.fields.replaceTitle", { name: replaceAsk.f.name })}
          body={t("author.fields.replaceBody", { name: replaceAsk.f.name })}
          confirmLabel={t("author.fields.replaceConfirm")}
          onConfirm={() => {
            const ask = replaceAsk;
            setReplaceAsk(null);
            void doSave(ask.f, ask.replaces);
          }}
          onCancel={() => setReplaceAsk(null)}
        />
      )}

      <section className="section">
        <h2>{t("author.fields.keptHeading", { n: work.names.length })}</h2>
        {work.names.length === 0 ? (
          <p className="muted">{t("author.fields.noneKept")}</p>
        ) : (
          <div className="table-wrap">
            <table className="grid">
              <thead>
                <tr>
                  <th>{t("author.field.name")}</th>
                  <th>{t("author.fields.where")}</th>
                  <th>{t("author.fields.how")}</th>
                  <th>{t("author.fields.range")}</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {work.names.map((f) => (
                  <tr key={f.name}>
                    <th scope="row">{f.name}</th>
                    <td>{placeText(f)}</td>
                    <td>{encodingText(f.encoding)}</td>
                    <td>{f.range ? rangeText(f.range) : t("author.fields.noRange")}</td>
                    <td className="actions">
                      <div className="row-actions">
                        <button type="button" onClick={() => setEditing({ field: f, original: f.name, replaces: f.name })} disabled={busy}>
                          {t("author.fields.edit")}
                        </button>
                        <button type="button" onClick={() => onRemove(f.name)} disabled={busy}>
                          {t("author.fields.remove")}
                        </button>
                      </div>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </section>
    </>
  );
}
