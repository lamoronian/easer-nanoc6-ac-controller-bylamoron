"use client";
import { RAW_MAX, type Work } from "../../lib/authoring";
import { t } from "../../i18n";

type Props = {
  work: Work;
  yaml: string;
  connected: boolean;
  busy: boolean;
  sending: boolean;
  percent: number;
  onSend: () => void;
  onReplay: (index: number) => void;
};

/** Step 6: send the draft to the device, and send the captured signals back out to the AC. */
export default function TryStep({ work, yaml, connected, busy, sending, percent, onSend, onReplay }: Props) {
  return (
    <>
      <section className="section">
        <p className="muted">{t("author.try.intro")}</p>
        {!connected && <p className="muted">{t("author.capture.needConnection")}</p>}
        <div className="toolbar">
          <button type="button" className="primary" onClick={onSend} disabled={!connected || busy || yaml === ""}>
            {t("author.try.send")}
          </button>
        </div>
        {sending && (
          <p role="status">
            {t("model.sending", { percent })} <progress max={100} value={percent} />
          </p>
        )}
        <p className="muted small">{t("author.try.useControl")}</p>
      </section>
      <section className="section">
        <h2>{t("author.try.replayHeading")}</h2>
        <p className="muted">{t("author.try.replayIntro", { max: RAW_MAX })}</p>
        <div className="table-wrap">
          <table className="grid">
            <tbody>
              {work.captures.map((c, i) => (
                <tr key={c.name}>
                  <th scope="row">{c.name}</th>
                  <td>{t("author.cap.count", { n: c.us.length })}</td>
                  <td className="actions">
                    <button type="button" onClick={() => onReplay(i)} disabled={!connected || busy}>
                      {t("author.try.replay")}
                    </button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </section>
    </>
  );
}
