"use client";
import { useCallback, useEffect, useRef, useState } from "react";
import AuthorHome from "../components/author/AuthorHome";
import CheckStep from "../components/author/CheckStep";
import DiffStep from "../components/author/DiffStep";
import PrepareStep from "../components/author/PrepareStep";
import SaveStep, { type SaveTarget } from "../components/author/SaveStep";
import TryStep from "../components/author/TryStep";
import WorkBar, { type Panel } from "../components/author/WorkBar";
import YamlStep from "../components/author/YamlStep";
import { type Selection } from "../components/BitGrid";
import ConfirmDialog from "../components/ConfirmDialog";
import GuideSteps, { type Pending } from "../components/GuideSteps";
import {
  analyze,
  authorError,
  captureBegin,
  captureEnd,
  captureRenew,
  CAPTURE_RENEW_MS,
  checkDraft,
  defaultModelDir,
  draft,
  errorCode,
  guideSteps,
  replay,
  saveDraft,
  saveFolder,
  suggest,
  trimDraft,
  tryDraft,
  workAddCapture,
  workList,
  workLoad,
  workNew,
  workRemoveCapture,
  workRemoveField,
  workSetField,
  workSetGuide,
  workSetNames,
  type Analysis,
  type AuthorErr,
  type DraftMeta,
  type FieldSuggestion,
  type GuideSetup,
  type GuideStep,
  type SettingMap,
  type Work,
} from "../lib/authoring";
import { errorText, onNotify, onProgress, pickFolder, type CheckView } from "../lib/device";
import type { Connection } from "../lib/hooks";
import { t } from "../i18n";

/** The work and panel that were open, so that coming back from another tab (to try the model in "Control")
 * opens them again. It lives as long as the window; the work itself is in its file. */
let lastOpen: { id: string; panel: Panel } | null = null;

/** The definition maker (design 4.8): prepare, press along the guide, look at the bits, edit the YAML, check, try, save. */
export default function AuthoringScreen({ conn }: { conn: Connection }) {
  const connected = conn.state.connected;
  const [works, setWorks] = useState<[string, string][]>([]);
  const [work, setWork] = useState<Work | null>(null);
  const [steps, setSteps] = useState<GuideStep[]>([]);
  const [panel, setPanel] = useState<Panel>("prepare");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<AuthorErr | null>(null);
  const [note, setNote] = useState<string | null>(null);

  const [capturing, setCapturing] = useState(false);
  const [pending, setPending] = useState<Pending | null>(null);
  const capturingRef = useRef(false);
  capturingRef.current = capturing;

  const [analysis, setAnalysis] = useState<Analysis | null>(null);
  const [analysisError, setAnalysisError] = useState<AuthorErr | null>(null);
  const [frame, setFrame] = useState(0);
  const [base, setBase] = useState<"prev" | number>("prev");
  const [selection, setSelection] = useState<Selection | null>(null);

  const [yaml, setYaml] = useState("");
  const [checking, setChecking] = useState(false);
  const [view, setView] = useState<CheckView | null>(null);
  const [checkError, setCheckError] = useState<AuthorErr | null>(null);
  const checkCount = useRef(0);
  /** The YAML text last written to the work file, so edits not yet checked can be told apart and kept. */
  const sentYaml = useRef<string | null>(null);
  const yamlRef = useRef(yaml);
  yamlRef.current = yaml;
  const workIdRef = useRef<string | undefined>(undefined);
  const [confirmRedraft, setConfirmRedraft] = useState(false);

  const [sending, setSending] = useState(false);
  const [percent, setPercent] = useState(0);
  const [saveDir, setSaveDir] = useState("");
  const [confirmOverwrite, setConfirmOverwrite] = useState<string | null>(null);
  /** The folder the save would write, or why it cannot (shown before the user saves). */
  const [target, setTarget] = useState<SaveTarget | null>(null);
  const [names, setNames] = useState({ maker: "", remote: "" });

  /** Runs a command of the screen: one at a time, its error shown in the dictionary's words. */
  const run = useCallback(async (job: () => Promise<void>) => {
    setBusy(true);
    setError(null);
    setNote(null);
    try {
      await job();
    } catch (e) {
      setError(authorError(e));
    } finally {
      setBusy(false);
    }
  }, []);

  const reloadWorks = useCallback(async () => {
    try {
      setWorks(await workList());
    } catch (e) {
      setError(authorError(e));
    }
  }, []);

  useEffect(() => {
    if (work) lastOpen = { id: work.id, panel };
  }, [work, panel]);

  useEffect(() => {
    void reloadWorks();
    const again = lastOpen;
    if (again) {
      workLoad(again.id)
        .then(async (w) => {
          await open(w);
          setPanel(again.panel);
        })
        .catch(() => (lastOpen = null));
    }
    defaultModelDir()
      .then(setSaveDir)
      .catch(() => {});
  }, [reloadWorks]);

  // Signals from the device while capturing, and the end of the capture.
  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onNotify((n) => {
      if (n.method === "ir.captured") {
        const p = (n.params ?? {}) as { seq?: unknown; us?: unknown; truncated?: unknown };
        if (typeof p.seq === "number") setPending({ seq: p.seq, count: Array.isArray(p.us) ? p.us.length : 0, truncated: p.truncated === true });
      } else if (n.method === "ir.capture.ended") {
        setCapturing(false);
        setPending(null);
        setNote(t("author.capture.ended"));
      }
    }).then((u) => (cancelled ? u() : (off = u)));
    return () => {
      cancelled = true;
      off?.();
    };
  }, []);

  // A lost connection ends the capture; what was recorded is already in the work file.
  useEffect(() => {
    if (!connected) {
      setCapturing(false);
      setPending(null);
    }
  }, [connected]);

  // The device ends a capture after a short lease (so one left behind gives the remote back soon); while the
  // screen is capturing it renews the lease.
  useEffect(() => {
    if (!capturing || !connected) return;
    const timer = setInterval(() => void captureRenew().catch(() => {}), CAPTURE_RENEW_MS);
    return () => clearInterval(timer);
  }, [capturing, connected]);

  // Leaving the screen stops a capture that is still running.
  useEffect(
    () => () => {
      if (capturingRef.current) void captureEnd().catch(() => {});
    },
    [],
  );

  useEffect(() => {
    let off: (() => void) | undefined;
    let cancelled = false;
    onProgress((p) => setPercent(p.total > 0 ? Math.round((p.done / p.total) * 100) : 0)).then((u) => (cancelled ? u() : (off = u)));
    return () => {
      cancelled = true;
      off?.();
    };
  }, []);

  async function open(w: Work) {
    setWork(w);
    sentYaml.current = w.yaml;
    setYaml(w.yaml ?? "");
    setView(null);
    setCheckError(null);
    setAnalysis(null);
    setSelection(null);
    setFrame(0);
    setBase("prev");
    setPending(null);
    setSteps(await guideSteps(w.guide));
  }

  /** Writes editor text that the one-second check has not written yet (leaving the screen or the work). */
  const flushYaml = useCallback(() => {
    const id = workIdRef.current;
    const text = yamlRef.current;
    if (!id || text === "" || text === sentYaml.current) return;
    sentYaml.current = text;
    void checkDraft(id, text).catch(() => {});
  }, []);

  // Leaving the screen keeps the editor's latest text.
  useEffect(() => () => flushYaml(), [flushYaml]);

  const close = () =>
    run(async () => {
      flushYaml();
      if (capturing) await captureEnd().catch(() => {});
      setCapturing(false);
      lastOpen = null;
      setWork(null);
      setPanel("prepare");
      await reloadWorks();
    });

  const loadAnalysis = useCallback(async (id: string) => {
    try {
      setAnalysis(await analyze(id));
      setAnalysisError(null);
    } catch (e) {
      setAnalysis(null);
      setAnalysisError(authorError(e));
    }
  }, []);

  const captures = work?.captures;
  const workId = work?.id;
  workIdRef.current = workId;
  useEffect(() => {
    if (panel === "diff" && workId) void loadAnalysis(workId);
  }, [panel, workId, captures, loadAnalysis]);

  const runCheck = useCallback(
    async (text: string) => {
      if (!workId) return;
      const mine = ++checkCount.current;
      // check_draft writes the text to the work before it checks it.
      sentYaml.current = text;
      setChecking(true);
      try {
        const v = await checkDraft(workId, text);
        if (mine !== checkCount.current) return;
        setView(v);
        setCheckError(null);
        setWork((w) => (w ? { ...w, yaml: text } : w));
      } catch (e) {
        if (mine !== checkCount.current) return;
        setView(null);
        setCheckError(authorError(e));
      } finally {
        if (mine === checkCount.current) setChecking(false);
      }
    },
    [workId],
  );

  // A YAML that was not checked in this visit is checked when its panel opens.
  useEffect(() => {
    if ((panel === "yaml" || panel === "check") && yaml !== "" && view === null && !checking) void runCheck(yaml);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [panel, workId]);

  /** Changes panel; editor text not yet checked is checked (and so written) first. */
  const goPanel = (p: Panel) => {
    if (yamlRef.current !== "" && yamlRef.current !== sentYaml.current) void runCheck(yamlRef.current);
    setPanel(p);
  };

  /** Puts a YAML made outside the editor into it: the old check result no longer applies. */
  const replaceYaml = (text: string) => {
    sentYaml.current = text;
    checkCount.current++;
    setChecking(false);
    setYaml(text);
    setView(null);
    setCheckError(null);
  };

  /** The editor's text for field changes, so they go into it and not into an older copy. */
  const editorYaml = () => (yaml !== "" ? yaml : null);

  // ---- actions ----
  const create = (meta: DraftMeta) =>
    run(async () => {
      await open(await workNew(meta));
      setPanel("prepare");
    });

  const resume = (id: string) =>
    run(async () => {
      const w = await workLoad(id);
      await open(w);
      setPanel(w.captures.length > 0 ? "guide" : "prepare");
    });

  const saveGuide = (g: GuideSetup) =>
    run(async () => {
      if (!work) return;
      const w = await workSetGuide(work.id, g);
      setWork(w);
      setSteps(await guideSteps(w.guide));
      setPanel("guide");
    });

  const capture = (on: boolean) =>
    run(async () => {
      if (on) {
        await captureBegin();
        setPending(null);
        setCapturing(true);
      } else {
        setCapturing(false);
        setPending(null);
        await captureEnd();
      }
    });

  const goStep = (n: number) =>
    run(async () => {
      if (!work) return;
      const step = Math.max(0, Math.min(n, steps.length - 1));
      setPending(null);
      setWork(await workSetGuide(work.id, { ...work.guide, step }));
    });

  const record = (label: string, settings: SettingMap | null, command: string | null) =>
    run(async () => {
      if (!work || !pending) return;
      let w = await workAddCapture(work.id, pending.seq, label, settings, command);
      setPending(null);
      // The command step stays, so several commands can be recorded one after another.
      if (command === null && w.guide.step < steps.length - 1) w = await workSetGuide(w.id, { ...w.guide, step: w.guide.step + 1 });
      setWork(w);
      setNote(t("author.guide.recorded", { name: w.captures.find((c) => c.name.endsWith(`_${label}`))?.name ?? label }));
    });

  const removeCapture = (index: number) =>
    run(async () => {
      if (!work) return;
      setWork(await workRemoveCapture(work.id, index));
    });

  const onSuggest = async (name: string): Promise<FieldSuggestion | null> => {
    if (!work) return null;
    setError(null);
    try {
      return await suggest(work.id, name);
    } catch (e) {
      setError(authorError(e));
      return null;
    }
  };

  const onSaveField = async (f: FieldSuggestion, replaces: string | null): Promise<boolean> => {
    if (!work) return false;
    setError(null);
    setBusy(true);
    try {
      const w = await workSetField(work.id, f, replaces, editorYaml());
      setWork(w);
      if (w.yaml !== null) replaceYaml(w.yaml);
      setSelection(null);
      return true;
    } catch (e) {
      setError(authorError(e));
      return false;
    } finally {
      setBusy(false);
    }
  };

  const removeField = (name: string) =>
    run(async () => {
      if (!work) return;
      const w = await workRemoveField(work.id, name, editorYaml());
      setWork(w);
      if (w.yaml !== null) replaceYaml(w.yaml);
    });

  const doDraft = () =>
    run(async () => {
      if (!work) return;
      setConfirmRedraft(false);
      const y = await draft(work.id);
      replaceYaml(y);
      setWork({ ...work, yaml: y });
      setPanel("yaml");
      await runCheck(y);
    });

  const trim = () =>
    run(async () => {
      const r = await trimDraft(yaml);
      setYaml(r.yaml);
      setNote(t("author.yaml.trimmed", { n: r.trimmed }));
    });

  const tryOnDevice = () =>
    run(async () => {
      if (!work) return;
      setSending(true);
      setPercent(0);
      try {
        await tryDraft(work.id, yaml);
        sentYaml.current = yaml;
        setWork({ ...work, yaml });
        setNote(t("author.try.sent"));
      } finally {
        setSending(false);
      }
    });

  const replayCapture = (index: number) =>
    run(async () => {
      if (!work) return;
      await replay(work.id, index);
      setNote(t("author.try.replayed", { name: work.captures[index]?.name ?? "" }));
    });

  // The folder a save would write, read again when the folder or the names change.
  const meta = work?.meta;
  useEffect(() => {
    if (panel !== "save" || !workId || !meta) return;
    let stale = false;
    setNames({ maker: meta.maker, remote: meta.remote });
    saveFolder(workId, saveDir.trim())
      .then((folder) => !stale && setTarget({ folder }))
      .catch((e) => !stale && setTarget({ error: authorError(e), names: errorCode(e) === "folder_name" }));
    return () => {
      stale = true;
    };
  }, [panel, workId, meta, saveDir]);

  const save = (overwrite: boolean) =>
    run(async () => {
      if (!work) return;
      setConfirmOverwrite(null);
      // The editor's text is the one that is saved (and kept as the work's YAML), whatever a check wrote before.
      const text = yaml !== "" ? yaml : null;
      try {
        const folder = await saveDraft(work.id, saveDir.trim(), overwrite, text);
        if (text !== null) sentYaml.current = text;
        setNote(t("author.save.saved", { folder }));
      } catch (e) {
        if (errorCode(e) !== "exists") throw e;
        if (text !== null) sentYaml.current = text;
        setConfirmOverwrite(errorText(e).replace(/^exists:\s*/, ""));
      }
    });

  const rename = () =>
    run(async () => {
      if (!work) return;
      setWork(await workSetNames(work.id, names.maker, names.remote));
    });

  const chooseDir = () =>
    run(async () => {
      const dir = await pickFolder();
      if (dir) setSaveDir(dir);
    });

  // ---- without a work: resume one or start one ----
  if (!work) {
    return <AuthorHome works={works} busy={busy} error={error} onResume={(id) => void resume(id)} onCreate={(m) => void create(m)} />;
  }

  const redraft = () => (work.yaml ? setConfirmRedraft(true) : void doDraft());

  return (
    <div>
      <WorkBar work={work} panel={panel} busy={busy} sending={sending} error={error} note={note} onClose={() => void close()} onPanel={goPanel} />

      {panel === "prepare" && <PrepareStep work={work} busy={busy} onSave={(g) => void saveGuide(g)} />}

      {panel === "guide" && (
        <GuideSteps
          work={work}
          steps={steps}
          connected={connected}
          capturing={capturing}
          pending={pending}
          busy={busy}
          onCapture={(on) => void capture(on)}
          onRecord={(l, s, c) => void record(l, s, c)}
          onStep={(n) => void goStep(n)}
          onRemove={(i) => void removeCapture(i)}
        />
      )}

      {panel === "diff" && (
        <DiffStep
          work={work}
          analysis={analysis}
          analysisError={analysisError}
          busy={busy}
          grid={{ frame, base, selection, onFrame: setFrame, onBase: setBase, onSelect: setSelection }}
          onReanalyze={() => void loadAnalysis(work.id)}
          onDraft={redraft}
          onSuggest={onSuggest}
          onSaveField={onSaveField}
          onRemoveField={(n) => void removeField(n)}
        />
      )}

      {panel === "yaml" && (
        <YamlStep
          work={work}
          yaml={yaml}
          busy={busy}
          checking={checking}
          view={view}
          checkError={checkError}
          onChange={setYaml}
          onDraft={redraft}
          onTrim={() => void trim()}
          onCheck={(text) => void runCheck(text)}
        />
      )}

      {panel === "check" && <CheckStep yaml={yaml} checking={checking} view={view} checkError={checkError} onCheck={(text) => void runCheck(text)} />}

      {panel === "try" && (
        <TryStep work={work} yaml={yaml} connected={connected} busy={busy} sending={sending} percent={percent} onSend={() => void tryOnDevice()} onReplay={(i) => void replayCapture(i)} />
      )}

      {panel === "save" && (
        <SaveStep
          work={work}
          yaml={yaml}
          busy={busy}
          saveDir={saveDir}
          target={target}
          names={names}
          onDir={setSaveDir}
          onNames={setNames}
          onChoose={() => void chooseDir()}
          onRename={() => void rename()}
          onSave={() => void save(false)}
        />
      )}

      {confirmRedraft && (
        <ConfirmDialog
          title={t("author.redraft.title")}
          body={t("author.redraft.body")}
          confirmLabel={t("author.redraft.confirm")}
          onConfirm={() => void doDraft()}
          onCancel={() => setConfirmRedraft(false)}
        />
      )}
      {confirmOverwrite !== null && (
        <ConfirmDialog
          title={t("author.save.existsTitle")}
          body={t("author.save.existsBody", { folder: confirmOverwrite })}
          confirmLabel={t("author.save.overwrite")}
          onConfirm={() => void save(true)}
          onCancel={() => setConfirmOverwrite(null)}
        />
      )}
    </div>
  );
}
