"use client";
import AuthorError from "../AuthorError";
import YamlEditor from "../YamlEditor";
import type { AuthorErr, Work } from "../../lib/authoring";
import type { CheckView } from "../../lib/device";
import { t } from "../../i18n";

type Props = {
  work: Work;
  yaml: string;
  busy: boolean;
  checking: boolean;
  view: CheckView | null;
  checkError: AuthorErr | null;
  onChange: (text: string) => void;
  onDraft: () => void;
  onTrim: () => void;
  onCheck: (text: string) => void;
};

/** Step 4: the draft model.yaml as text, checked against the captures after every pause. */
export default function YamlStep({ work, yaml, busy, checking, view, checkError, onChange, onDraft, onTrim, onCheck }: Props) {
  return (
    <section className="section">
      <p className="muted">{t("author.yaml.intro")}</p>
      <div className="toolbar wrap">
        <button type="button" onClick={onDraft} disabled={busy}>
          {t("author.diff.draft")}
        </button>
        <button type="button" onClick={onTrim} disabled={busy || yaml === ""}>
          {t("author.yaml.trim")}
        </button>
        <button type="button" onClick={() => onCheck(yaml)} disabled={checking || yaml === ""}>
          {t("author.yaml.checkNow")}
        </button>
      </div>
      <p className="muted small">{t("author.yaml.trimHint")}</p>
      {yaml === "" && !work.yaml ? (
        <p className="muted">{t("author.yaml.none")}</p>
      ) : (
        <YamlEditor value={yaml} onChange={onChange} onCheck={onCheck} checking={checking} view={view} />
      )}
      <AuthorError error={checkError} />
    </section>
  );
}
