"use client";
import { useId } from "react";
import AuthorError from "../AuthorError";
import type { AuthorErr, Work } from "../../lib/authoring";
import { t } from "../../i18n";

/** The folder the save would write, or why it cannot (shown before the user saves). */
export type SaveTarget = { folder: string } | { error: AuthorErr; names: boolean };

type Props = {
  work: Work;
  yaml: string;
  busy: boolean;
  saveDir: string;
  target: SaveTarget | null;
  names: { maker: string; remote: string };
  onDir: (dir: string) => void;
  onNames: (names: { maker: string; remote: string }) => void;
  onChoose: () => void;
  onRename: () => void;
  onSave: () => void;
};

/** Step 7: where to save, and the names the folder is made from. */
export default function SaveStep({ work, yaml, busy, saveDir, target, names, onDir, onNames, onChoose, onRename, onSave }: Props) {
  const id = useId();
  return (
    <section className="section author-form">
      <p className="muted">{t("author.save.intro")}</p>
      <div className="row field">
        <label htmlFor={`${id}-dir`}>{t("author.save.dir")}</label>
        <input id={`${id}-dir`} className="wide" value={saveDir} onChange={(e) => onDir(e.target.value)} />
        <button type="button" onClick={onChoose} disabled={busy}>
          {t("author.save.choose")}
        </button>
      </div>
      <p className="muted small">{t("author.save.where")}</p>
      {target && "folder" in target && <p className="small">{t("author.save.target", { folder: target.folder })}</p>}
      {target && "error" in target && <AuthorError error={target.error} />}
      {target && "error" in target && target.names && (
        <div className="card author-form">
          <div className="rows">
            <div className="row field">
              <label htmlFor={`${id}-maker`}>{t("author.meta.maker")}</label>
              <input id={`${id}-maker`} value={names.maker} onChange={(e) => onNames({ ...names, maker: e.target.value })} />
            </div>
            <div className="row field">
              <label htmlFor={`${id}-remote`}>{t("author.meta.remote")}</label>
              <input id={`${id}-remote`} value={names.remote} onChange={(e) => onNames({ ...names, remote: e.target.value })} />
            </div>
          </div>
          <div className="toolbar">
            <button type="button" onClick={onRename} disabled={busy}>
              {t("author.save.rename")}
            </button>
          </div>
        </div>
      )}
      <div className="toolbar">
        <button type="button" className="primary" onClick={onSave} disabled={busy || saveDir.trim() === "" || (yaml === "" && !work.yaml) || !(target && "folder" in target)}>
          {t("author.save.save")}
        </button>
      </div>
    </section>
  );
}
