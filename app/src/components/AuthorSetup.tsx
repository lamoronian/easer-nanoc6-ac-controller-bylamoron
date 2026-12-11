"use client";
import { useEffect, useId, useState } from "react";
import { folderSlug, KNOWN_MODES, modeLabel, splitList, type DraftMeta, type GuideSetup, type Work } from "../lib/authoring";
import { t } from "../i18n";

/** The modes that take a temperature sweep in the guide (design 4.8: cooling and heating). */
const SWEPT = ["cool", "heat"];
const DEFAULT_RANGE: [number, number] = [16, 30];

/** A model id from the maker and the remote: lowercase letters, digits and `-`. */
function modelId(maker: string, remote: string): string {
  return `${maker}-${remote}`
    .toLowerCase()
    .replace(/[^a-z0-9_]+/g, "-")
    .replace(/^-+|-+$/g, "");
}

/** Step 1 without a work: what the user's remote and AC are. */
export function NewWorkForm({ busy, onCreate }: { busy: boolean; onCreate: (meta: DraftMeta) => void }) {
  const [maker, setMaker] = useState("");
  const [remote, setRemote] = useState("");
  const [ac, setAc] = useState("");
  const [author, setAuthor] = useState("");
  const [model, setModel] = useState("");
  const [modelEdited, setModelEdited] = useState(false);
  const shownModel = modelEdited ? model : modelId(maker, remote);
  // The saved model goes to "<maker>/<remote>", so both need a letter or a digit.
  const makerFolder = folderSlug(maker);
  const remoteFolder = folderSlug(remote);
  const named = makerFolder !== null && remoteFolder !== null;

  const id = useId();
  const field = (key: string, label: string, value: string, onChange: (v: string) => void, placeholder?: string) => (
    <div className="row field">
      <label htmlFor={`${id}-${key}`}>{label}</label>
      <input id={`${id}-${key}`} value={value} onChange={(e) => onChange(e.target.value)} placeholder={placeholder} />
    </div>
  );

  return (
    <form
      className="author-form"
      onSubmit={(e) => {
        e.preventDefault();
        onCreate({ model: shownModel, maker: maker.trim(), remote: remote.trim(), ac: splitList(ac), author: author.trim() });
      }}
    >
      <div className="rows">
        {field("maker", t("author.meta.maker"), maker, setMaker)}
        {field("remote", t("author.meta.remote"), remote, setRemote)}
        {field("ac", t("author.meta.ac"), ac, setAc, t("author.meta.acPlaceholder"))}
        {field("author", t("author.meta.author"), author, setAuthor)}
        {field("model", t("author.meta.model"), shownModel, (v) => {
          setModelEdited(true);
          setModel(v);
        })}
      </div>
      <div className="hints">
        <p className="muted small">{t("author.meta.modelHint")}</p>
        <p className={named || (maker === "" && remote === "") ? "muted small" : "small bad-text"}>
          {named ? t("author.meta.folder", { folder: `${makerFolder}/${remoteFolder}` }) : t("author.meta.folderNeeded")}
        </p>
      </div>
      <div className="toolbar">
        <button type="submit" className="primary" disabled={busy || shownModel.trim() === "" || !named}>
          {t("author.meta.start")}
        </button>
      </div>
    </form>
  );
}

/** Step 1 with a work: the names it was started with, and what the guide asks for. */
export function GuideSetupForm({ work, busy, onSave }: { work: Work; busy: boolean; onSave: (g: GuideSetup) => void }) {
  const g = work.guide;
  const [modes, setModes] = useState<string[]>(g.modes);
  const [ranges, setRanges] = useState<Record<string, [number, number]>>({});
  const [fans, setFans] = useState(g.fan_levels.join(", "));
  const [extras, setExtras] = useState(g.extras.join(", "));

  // The form follows the work when another one is opened.
  useEffect(() => {
    setModes(work.guide.modes);
    setRanges(Object.fromEntries(work.guide.ranges.map(([m, lo, hi]) => [m, [lo, hi] as [number, number]])));
    setFans(work.guide.fan_levels.join(", "));
    setExtras(work.guide.extras.join(", "));
  }, [work.id, work.guide]);

  const toggle = (m: string, on: boolean) => setModes((prev) => (on ? [...prev.filter((x) => x !== m), m] : prev.filter((x) => x !== m)));
  const rangeOf = (m: string): [number, number] => ranges[m] ?? DEFAULT_RANGE;
  const setRange = (m: string, i: 0 | 1, v: number) =>
    setRanges((prev) => {
      const r: [number, number] = [...(prev[m] ?? DEFAULT_RANGE)];
      r[i] = v;
      return { ...prev, [m]: r };
    });

  const save = () => {
    const ordered = KNOWN_MODES.filter((m) => modes.includes(m)) as string[];
    onSave({
      modes: ordered,
      ranges: SWEPT.filter((m) => ordered.includes(m)).map((m) => [m, rangeOf(m)[0], rangeOf(m)[1]]),
      fan_levels: splitList(fans),
      extras: splitList(extras),
      step: g.step,
    });
  };

  const id = useId();
  const modesId = `${id}-modes`;
  const text = (key: string, label: string, value: string, onChange: (v: string) => void, placeholder: string) => (
    <div className="row field">
      <label htmlFor={`${id}-${key}`}>{label}</label>
      <input id={`${id}-${key}`} value={value} onChange={(e) => onChange(e.target.value)} placeholder={placeholder} />
    </div>
  );

  return (
    <>
      <dl className="facts">
        <dt>{t("author.meta.maker")}</dt>
        <dd>{work.meta.maker}</dd>
        <dt>{t("author.meta.remote")}</dt>
        <dd>{work.meta.remote}</dd>
        <dt>{t("author.meta.ac")}</dt>
        <dd>{work.meta.ac.join(", ")}</dd>
        <dt>{t("author.meta.model")}</dt>
        <dd>{work.meta.model}</dd>
      </dl>
      <div className="author-form">
        <h3>{t("author.setup.heading")}</h3>
        <p className="muted small">{t("author.setup.intro")}</p>
        <div className="rows">
          <div className="row field" role="group" aria-labelledby={modesId}>
            <span id={modesId} className="what">
              {t("author.setup.modes")}
            </span>
            <div className="choices">
              {KNOWN_MODES.map((m) => (
                <label key={m} className="inline">
                  <input type="checkbox" checked={modes.includes(m)} onChange={(e) => toggle(m, e.target.checked)} />
                  {modeLabel(m)}
                </label>
              ))}
            </div>
          </div>
          {SWEPT.filter((m) => modes.includes(m)).map((m) => (
            <div key={m} className="row field">
              <span className="what">{t("author.setup.range", { mode: modeLabel(m) })}</span>
              <input type="number" value={rangeOf(m)[0]} onChange={(e) => setRange(m, 0, Number(e.target.value))} aria-label={t("author.setup.low")} />
              <span>{t("author.setup.to")}</span>
              <input type="number" value={rangeOf(m)[1]} onChange={(e) => setRange(m, 1, Number(e.target.value))} aria-label={t("author.setup.high")} />
            </div>
          ))}
          {text("fans", t("author.setup.fans"), fans, setFans, t("author.setup.fansPlaceholder"))}
          {text("extras", t("author.setup.extras"), extras, setExtras, t("author.setup.extrasPlaceholder"))}
        </div>
        <p className="muted small">{t("author.setup.extrasHint")}</p>
        <div className="toolbar">
          <button type="button" className="primary" onClick={save} disabled={busy}>
            {t("author.setup.save")}
          </button>
        </div>
      </div>
    </>
  );
}
