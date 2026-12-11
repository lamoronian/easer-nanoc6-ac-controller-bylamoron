"use client";
import { useCallback, useEffect, useRef, useState } from "react";
import FieldControl, { clamp, intRange, pickLabel as pick } from "../components/FieldControl";
import { acCommand, acGet, acSend, acSet, controlSchema, deviceError, errorText, maskCodes, type FieldInfo, type ModelSchema } from "../lib/device";
import type { Connection } from "../lib/hooks";
import { t, useLang, type Lang } from "../i18n";

const POLL_MS = 3000;
/** The token the Rust side returns when the device holds no model definition. */
const NO_MODEL = "no_model";

/** The four standard fields and the usual optional ones have names in the dictionary; a model's own labels come first. */
function fieldLabel(field: FieldInfo, lang: Lang): string {
  const own = pick(field.labels, lang, "");
  if (own) return own;
  const key = `control.field.${field.name}`;
  const text = t(key);
  return text === key ? field.name : text;
}

/** Whether the model's `when` holds for these values. A condition on a value nobody knows yet does not block. */
function applies(field: FieldInfo, valueOf: (name: string) => unknown): boolean {
  return (field.when ?? []).every(([other, allowed]) => {
    const v = valueOf(other);
    return v === undefined || allowed.includes(v);
  });
}

/** A message kept as a dictionary key (and the masked error text it shows, if any), so that a language switch translates it. */
type Msg = { key: string; reason?: string; bad: boolean };

function msgText(m: Msg): string {
  return t(m.key, m.reason === undefined ? undefined : { reason: deviceError(m.reason) });
}

/** The message for a failed call: "no model" has its own sentence, everything else shows the reason. */
function failure(e: unknown, key: string): Msg {
  const reason = maskCodes(errorText(e));
  return reason === NO_MODEL ? { key: "control.noModel", bad: true } : { key, reason, bad: true };
}

export default function ControlScreen({ conn }: { conn: Connection }) {
  const connected = conn.state.connected;
  const { lang } = useLang();
  const [schema, setSchema] = useState<ModelSchema | null>(null);
  const [schemaError, setSchemaError] = useState<Msg | null>(null);
  /** What the device last reported. */
  const [device, setDevice] = useState<Record<string, unknown> | null>(null);
  /** What the user changed and has not sent. The poll never touches it. */
  const [edits, setEdits] = useState<Record<string, unknown>>({});
  const [busy, setBusy] = useState(false);
  const [note, setNote] = useState<Msg | null>(null);
  const busyRef = useRef(false);

  // The model's fields and commands, read when the connection comes up.
  useEffect(() => {
    if (!connected) {
      setSchema(null);
      setDevice(null);
      setEdits({});
      return;
    }
    let cancelled = false;
    setSchemaError(null);
    controlSchema()
      .then((s) => !cancelled && setSchema(s))
      .catch((e) => {
        if (cancelled) return;
        setSchema(null);
        setSchemaError(failure(e, "control.schemaFailed"));
      });
    return () => {
      cancelled = true;
    };
  }, [connected]);

  const refresh = useCallback(async () => {
    try {
      const r = await acGet();
      setDevice(r.state ?? {});
    } catch (e) {
      // A failed poll leaves the last state on the screen; the next one tries again.
      void e;
    }
  }, []);

  // Read the state now and every 3 seconds while connected and while this screen is mounted. Not during a send.
  useEffect(() => {
    if (!connected || !schema) return;
    void refresh();
    const id = setInterval(() => {
      if (!busyRef.current) void refresh();
    }, POLL_MS);
    return () => clearInterval(id);
  }, [connected, schema, refresh]);

  /** Runs a job that talks to the device; one at a time. */
  const run = async (job: () => Promise<void>) => {
    if (busyRef.current) return;
    busyRef.current = true;
    setBusy(true);
    setNote(null);
    try {
      await job();
    } catch (e) {
      setNote(failure(e, "control.failed"));
    } finally {
      busyRef.current = false;
      setBusy(false);
    }
  };

  const valueOf = (name: string) => (name in edits ? edits[name] : device?.[name]);
  const modeNow = typeof valueOf("mode") === "string" ? (valueOf("mode") as string) : undefined;
  const fieldNamed = (name: string) => schema?.fields.find((f) => f.name === name);
  // Only fields that apply to the effective values are ever sent.
  const pendingNames = Object.keys(edits).filter((n) => {
    const f = fieldNamed(n);
    return edits[n] !== device?.[n] && f !== undefined && applies(f, valueOf);
  });

  const change = (field: FieldInfo, value: unknown) => {
    setNote(null);
    setEdits((prev) => {
      const next = { ...prev, [field.name]: value };
      if (field.name === "mode" && schema) {
        // A new mode has its own range: bring the int values (edited or the device's) into it.
        for (const f of schema.fields) {
          if (typeof f.kind === "string" || !("int" in f.kind)) continue;
          const cur = f.name in next ? next[f.name] : device?.[f.name];
          if (typeof cur !== "number") continue;
          const fixed = clamp(cur, intRange(f.kind.int, String(value)));
          if (fixed !== cur) next[f.name] = fixed;
        }
      }
      if (schema) {
        // A change can make other fields inapplicable (a new mode, a timer): drop their pending edits.
        const at = (name: string) => (name in next ? next[name] : device?.[name]);
        for (const f of schema.fields) if (f.name in next && !applies(f, at)) delete next[f.name];
      }
      return next;
    });
  };

  const sendChanges = () =>
    run(async () => {
      const sent = pendingNames;
      const change: Record<string, unknown> = {};
      for (const n of sent) change[n] = edits[n];
      await acSet(change);
      // The fields that were sent now match the device; edits made while the send ran stay.
      setEdits((prev) => Object.fromEntries(Object.entries(prev).filter(([n, v]) => !(sent.includes(n) && v === change[n]))));
      await refresh();
      setNote({ key: "control.sent", bad: false });
    });

  const resend = () =>
    run(async () => {
      await acSend();
      await refresh();
      setNote({ key: "control.resent", bad: false });
    });

  const command = (name: string) =>
    run(async () => {
      await acCommand(name);
      setNote({ key: "control.commandSent", bad: false });
    });

  const discard = () => {
    setEdits({});
    setNote(null);
  };

  if (!connected) {
    return <p className="empty">{t("control.needConnection")}</p>;
  }
  if (schemaError) {
    return (
      <p className="status bad" role="status">
        <span className="status-dot bad" aria-hidden="true" />
        {msgText(schemaError)}
      </p>
    );
  }
  if (!schema) {
    return <p className="empty">{t("control.loading")}</p>;
  }

  const renderField = (f: FieldInfo) => (
    <FieldControl
      key={f.name}
      field={f}
      label={fieldLabel(f, lang)}
      value={valueOf(f.name)}
      mode={modeNow}
      edited={f.name in edits && pendingNames.includes(f.name)}
      disabled={busy}
      inapplicable={!applies(f, valueOf)}
      onChange={(v) => change(f, v)}
    />
  );
  const required = schema.fields.filter((f) => f.required);
  const others = schema.fields.filter((f) => !f.required);

  return (
    <section className="section">
      <div className="rows">{required.map(renderField)}</div>
      {others.length > 0 && (
        <div className="section">
          <h2>{t("control.others")}</h2>
          <div className="rows">{others.map(renderField)}</div>
        </div>
      )}
      <div className="toolbar wrap">
        <button type="button" className="primary" onClick={() => void sendChanges()} disabled={busy || pendingNames.length === 0}>
          {t("control.apply")}
        </button>
        <button type="button" onClick={discard} disabled={busy || Object.keys(edits).length === 0}>
          {t("control.discard")}
        </button>
        <button type="button" onClick={() => void resend()} disabled={busy}>
          {t("control.resend")}
        </button>
      </div>
      {schema.commands.length > 0 && (
        <div className="section">
          <h2>{t("control.commands")}</h2>
          <div className="toolbar wrap">
            {schema.commands.map(([name, labels]) => (
              <button key={name} type="button" onClick={() => void command(name)} disabled={busy}>
                {pick(labels, lang, name)}
              </button>
            ))}
          </div>
        </div>
      )}
      {note && (
        <p className={note.bad ? "status bad" : "status ok"} role="status">
          <span className={note.bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
          {msgText(note)}
        </p>
      )}
    </section>
  );
}
