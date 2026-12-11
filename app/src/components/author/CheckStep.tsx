"use client";
import AuthorError from "../AuthorError";
import CheckTable from "../CheckTable";
import type { AuthorErr } from "../../lib/authoring";
import type { CheckView } from "../../lib/device";
import { t } from "../../i18n";

type Props = {
  yaml: string;
  checking: boolean;
  view: CheckView | null;
  checkError: AuthorErr | null;
  onCheck: (text: string) => void;
};

/** Step 5: the draft checked against every capture, as a table. */
export default function CheckStep({ yaml, checking, view, checkError, onCheck }: Props) {
  return (
    <section className="section">
      <p className="muted">{t("author.check.intro")}</p>
      <div className="toolbar">
        <button type="button" className="primary" onClick={() => onCheck(yaml)} disabled={checking || yaml === ""}>
          {t("author.yaml.checkNow")}
        </button>
        {checking && <span className="muted">{t("author.yaml.checking")}</span>}
      </div>
      <AuthorError error={checkError} />
      {view ? <CheckTable views={[view]} /> : <p className="muted">{t("author.yaml.notChecked")}</p>}
    </section>
  );
}
