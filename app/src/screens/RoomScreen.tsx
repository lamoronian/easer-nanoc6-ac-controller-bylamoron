"use client";
import { useCallback, useEffect, useId, useRef, useState, type ReactNode } from "react";
import ConfirmDialog from "../components/ConfirmDialog";
import { deviceError, errorText, maskCodes, roomCall } from "../lib/device";
import type { Connection } from "../lib/hooks";
import { commissionFinished, isNoMatter, normalizeSensorCode, regView, sourceKey, stepKey } from "../lib/room";
import { t } from "../i18n";

/** How often the room temperature and the thermometer's status are read. */
const POLL_MS = 5000;
/** How often the search list and the registration's progress are read. */
const STEP_MS = 2000;
/** How long the device searches for thermometers. */
const DISCOVER_S = 20;
/** The list is no longer read this long after the search started, even if the device still says it searches. */
const DISCOVER_GIVE_UP_MS = (DISCOVER_S + 15) * 1000;
/** The progress is no longer read this long after the registration started: the firmware's own guard
 * (GUARD_MS, 180 s in sensor_commission.cpp) ends a stuck registration before this. */
const COMMISSION_GIVE_UP_MS = (180 + 15) * 1000;

type Obj = Record<string, unknown>;

/** A message kept as a dictionary key (and the masked error text it shows, if any), so that a language switch translates it.
 * `reason` only ever holds an error from the device or the app, never what was typed in the code field. */
type Msg = { key: string; reason?: string; bad: boolean };

function msgText(m: Msg): string {
  return t(m.key, m.reason === undefined ? undefined : { reason: deviceError(m.reason) });
}

const failure = (key: string, e: unknown): Msg => ({ key, reason: maskCodes(errorText(e)), bad: true });

const isObj = (v: unknown): v is Obj => typeof v === "object" && v !== null && !Array.isArray(v);
const num = (v: unknown): number | null => (typeof v === "number" && Number.isFinite(v) ? v : null);
const str = (v: unknown): string => (typeof v === "string" ? v : "");
const yesNo = (v: unknown) => (v === true ? t("room.yes") : v === false ? t("room.no") : t("room.none"));
const celsius = (v: number) => t("room.celsius", { value: v.toFixed(1) });

/** `lost`: the app gave up reading the progress; the device's outcome is not known. */
type Registration = { status: Obj | null; result: "running" | "ok" | "failed" | "lost" };

/** One numbered step of the registration. */
function Step({ n, children }: { n: number; children: ReactNode }) {
  return (
    <li className="row">
      <span className="step-no" aria-hidden="true">
        {n}
      </span>
      <div className="row-body">
        <div className="what section">{children}</div>
      </div>
    </li>
  );
}

function Note({ msg }: { msg: Msg }) {
  return (
    <p className="status-line" role="status">
      <span className={msg.bad ? "status-dot bad" : "status-dot ok"} aria-hidden="true" />
      <span>{msgText(msg)}</span>
    </p>
  );
}

/**
 * The room temperature and the thermometer. The thermometer's code lives in the field's state
 * alone: the field is emptied when "Register" is pressed (before anything is sent), when the link goes down, when the
 * window is hidden and when the tab is left. It is never logged or put in a message.
 */
export default function RoomScreen({ conn }: { conn: Connection }) {
  const connected = conn.state.connected;
  // Only the board of this firmware answers the room calls; any other board gets the "not available" text.
  const active = connected && conn.state.kind === "ir_ac";
  const id = useId();

  const [room, setRoom] = useState<Obj | null>(null);
  const [roomError, setRoomError] = useState<Msg | null>(null);
  const [sensor, setSensor] = useState<Obj | null>(null);
  const [sensorError, setSensorError] = useState<Msg | null>(null);

  /** The board refused the room calls with NO_MATTER: Matter is not running yet (no model definition). */
  const [noMatter, setNoMatter] = useState(false);
  /** Counts the reasons to read again at once (after the thermometer's registration was removed). */
  const [reload, setReload] = useState(0);
  const [asking, setAsking] = useState(false);
  const [forgetBusy, setForgetBusy] = useState(false);
  /** Kept when the link goes down: the board may reboot after the removal, and the result must still be readable. */
  const [forgetNote, setForgetNote] = useState<Msg | null>(null);
  const [search, setSearch] = useState<"idle" | "running" | "done">("idle");
  const [found, setFound] = useState<Obj[]>([]);
  const [pick, setPick] = useState<number | null>(null);
  const [code, setCode] = useState("");
  const [registration, setRegistration] = useState<Registration | null>(null);
  const [regNote, setRegNote] = useState<Msg | null>(null);
  /** The last failed read of the search list, kept until a read succeeds. */
  const [searchError, setSearchError] = useState<Msg | null>(null);
  /** The last failed read of the registration's progress, kept until a read succeeds. */
  const [statusError, setStatusError] = useState<Msg | null>(null);

  const discoverTimer = useRef<ReturnType<typeof setInterval> | null>(null);
  const statusTimer = useRef<ReturnType<typeof setInterval> | null>(null);
  /** Counts the reasons to drop a reply of the registration steps (a new search or registration, link down, unmounted). */
  const epoch = useRef(0);

  const stopDiscover = useCallback(() => {
    if (discoverTimer.current) clearInterval(discoverTimer.current);
    discoverTimer.current = null;
  }, []);
  const stopStatus = useCallback(() => {
    if (statusTimer.current) clearInterval(statusTimer.current);
    statusTimer.current = null;
  }, []);

  // Link down (or a board without the thermometer): stop every timer and forget the registration and the field.
  useEffect(() => {
    if (active) return;
    epoch.current++;
    stopDiscover();
    stopStatus();
    setRoom(null);
    setRoomError(null);
    setSensor(null);
    setSensorError(null);
    setNoMatter(false);
    setAsking(false);
    setForgetBusy(false);
    setSearch("idle");
    setFound([]);
    setPick(null);
    setCode("");
    setRegistration(null);
    setRegNote(null);
    setSearchError(null);
    setStatusError(null);
  }, [active, stopDiscover, stopStatus]);

  const view = regView(sensor);
  // The code must not stay once the registration steps are gone (a thermometer got registered).
  useEffect(() => {
    if (view !== "unregistered") setCode("");
  }, [view]);

  // The code must not stay in a window nobody is looking at; the timers end with the screen.
  useEffect(() => {
    const hide = () => {
      if (document.visibilityState === "hidden") setCode("");
    };
    document.addEventListener("visibilitychange", hide);
    return () => {
      document.removeEventListener("visibilitychange", hide);
      epoch.current++; // the screen is gone: a reply still on its way is dropped
      stopDiscover();
      stopStatus();
    };
  }, [stopDiscover, stopStatus]);

  // room.get and room.sensor_status now and every 5 seconds while a board that answers is connected.
  // A NO_MATTER refusal ends the reading: nothing more is sent until the link comes back.
  useEffect(() => {
    if (!active || noMatter) return;
    let stopped = false;
    let reading = false;
    const read = async () => {
      if (reading) return;
      reading = true;
      try {
        const [r, s] = await Promise.allSettled([roomCall({ kind: "get" }), roomCall({ kind: "sensor_status" })]);
        if (stopped) return;
        if (
          (r.status === "rejected" && isNoMatter(errorText(r.reason))) ||
          (s.status === "rejected" && isNoMatter(errorText(s.reason)))
        ) {
          setNoMatter(true);
          return;
        }
        // A failed read leaves the last values on the screen with the reason; the next one tries again.
        if (r.status === "fulfilled") {
          setRoom(r.value);
          setRoomError(null);
        } else setRoomError(failure("room.readFailed", r.reason));
        if (s.status === "fulfilled") {
          setSensor(s.value);
          setSensorError(null);
        } else setSensorError(failure("room.readFailed", s.reason));
      } finally {
        reading = false;
      }
    };
    void read();
    const timer = setInterval(() => void read(), POLL_MS);
    return () => {
      stopped = true;
      clearInterval(timer);
    };
  }, [active, noMatter, reload]);

  const startSearch = async () => {
    // A new job: replies still on their way for an earlier search or registration are dropped.
    const asked = ++epoch.current;
    stopDiscover();
    setForgetNote(null);
    setRegNote(null);
    setRegistration(null);
    setSearchError(null);
    setStatusError(null);
    setFound([]);
    setPick(null);
    setSearch("running");
    try {
      await roomCall({ kind: "discover", seconds: DISCOVER_S });
    } catch (e) {
      if (asked !== epoch.current) return;
      setSearch("idle");
      setRegNote(failure("room.reg.searchFailed", e));
      return;
    }
    if (asked !== epoch.current) return;
    const began = Date.now();
    let reading = false;
    const readList = async () => {
      if (reading) return;
      reading = true;
      let finished = Date.now() - began > DISCOVER_GIVE_UP_MS;
      try {
        const r = await roomCall({ kind: "discovered" });
        if (asked !== epoch.current) return;
        const list = Array.isArray(r.found) ? r.found.filter(isObj) : [];
        setFound(list);
        setPick((p) => (p !== null && p < list.length ? p : list.length === 1 ? 0 : null));
        setSearchError(null);
        if (r.running !== true) finished = true;
      } catch (e) {
        // Shown with the reason; tried again at the next tick, until the give-up time.
        if (asked === epoch.current) setSearchError(failure("room.reg.searchFailed", e));
      } finally {
        reading = false;
      }
      if (finished && asked === epoch.current) {
        stopDiscover();
        setSearch("done");
      }
    };
    discoverTimer.current = setInterval(() => void readList(), STEP_MS);
  };

  const register = async () => {
    // The field is emptied before anything is sent, also when the code is not valid.
    const digits = normalizeSensorCode(code);
    setCode("");
    setForgetNote(null);
    setRegNote(null);
    if (digits === null) {
      setRegNote({ key: "err.bad_code", bad: true });
      return;
    }
    if (pick === null) return;
    const asked = ++epoch.current; // also drops the search list still on its way
    stopDiscover();
    setSearch((s) => (s === "running" ? "done" : s));
    setSearchError(null);
    setStatusError(null);
    setRegistration({ status: null, result: "running" });
    try {
      await roomCall({ kind: "commission", code: digits, index: pick });
    } catch (e) {
      if (asked !== epoch.current) return;
      setRegistration(null);
      setRegNote(failure("room.reg.startFailed", e));
      return;
    }
    if (asked !== epoch.current) return;
    const began = Date.now();
    let reading = false;
    const readStatus = async () => {
      if (reading) return;
      reading = true;
      try {
        const s = await roomCall({ kind: "commission_status" });
        if (asked !== epoch.current) return;
        setStatusError(null);
        const result = commissionFinished(s);
        setRegistration({ status: s, result });
        if (result === "running") return;
        stopStatus();
        if (result === "ok") {
          // The next read of the thermometer's status shows the registered view.
          setSearch("idle");
          setFound([]);
          setPick(null);
        }
      } catch (e) {
        // Shown with the reason; tried again at the next tick, until the give-up time.
        if (asked === epoch.current) setStatusError(failure("room.readFailed", e));
      } finally {
        reading = false;
        // In finally, so that it also runs after a read that still says "running" (which returns early above).
        // Still running after the firmware's own guard should have ended it: stop reading and free the buttons.
        if (asked === epoch.current && statusTimer.current !== null && Date.now() - began > COMMISSION_GIVE_UP_MS) {
          stopStatus();
          setRegistration((r) => (r && r.result === "running" ? { ...r, result: "lost" } : r));
        }
      }
    };
    stopStatus();
    statusTimer.current = setInterval(() => void readStatus(), STEP_MS);
    void readStatus();
  };

  const forget = async () => {
    setAsking(false);
    setForgetBusy(true);
    setForgetNote(null);
    try {
      const r = await roomCall({ kind: "forget" });
      if (r.forgotten === true) {
        setForgetNote({ key: r.rebooting === true ? "room.forget.doneReboot" : "room.forget.done", bad: false });
      } else {
        setForgetNote({ key: "room.forget.nothing", bad: false });
      }
      setSensor(null);
      setReload((n) => n + 1);
    } catch (e) {
      setForgetNote(failure("room.forget.failed", e));
    } finally {
      setForgetBusy(false);
    }
  };

  if (!connected) {
    return (
      <>
        <p className="empty">{t("room.needConnection")}</p>
        {forgetNote && <Note msg={forgetNote} />}
      </>
    );
  }
  if (!active) {
    return (
      <section className="section">
        <p>{t("err.room_unsupported")}</p>
      </section>
    );
  }
  if (noMatter) {
    return (
      <section className="section">
        <p>{t("room.needModel")}</p>
      </section>
    );
  }

  const running = registration?.result === "running";

  // Now
  const roomC = num(room?.celsius);
  const ageMs = num(room?.age_ms);
  // Sensor
  const lastC = num(sensor?.value_c);
  const lastAge = num(sensor?.age_s);
  const count = (v: unknown) => {
    const n = num(v);
    return n === null ? t("room.none") : String(n);
  };

  const status = registration?.status ?? null;
  const elapsed = num(status?.elapsed_ms);
  // Text from the board: masked like everything else the device says (belt and braces, as in Diagnostics).
  const why = maskCodes(str(status?.why));
  const errNo = num(status?.error);

  const registrationView = registration && (
    <div className="section" role="status" aria-live="polite">
      {registration.result === "running" && (
        <p className="status-line">
          <span className="status-dot wait" aria-hidden="true" />
          <span>{t("room.reg.running")}</span>
        </p>
      )}
      {registration.result === "ok" && <Note msg={{ key: "room.reg.ok", bad: false }} />}
      {registration.result === "failed" && <Note msg={{ key: "room.reg.failed", bad: true }} />}
      {registration.result === "lost" && <Note msg={{ key: "room.reg.lost", bad: true }} />}
      {status && (
        <dl className="facts">
          <dt>{t("room.reg.step")}</dt>
          <dd>{t(stepKey(status.step))}</dd>
          <dt>{t("room.reg.elapsed")}</dt>
          <dd>{elapsed === null ? t("room.none") : t("room.seconds", { n: Math.floor(elapsed / 1000) })}</dd>
          {registration.result === "failed" && (
            <>
              <dt>{t("room.reg.failedAt")}</dt>
              <dd>{t(stepKey(status.failed_at))}</dd>
              <dt>{t("room.reg.error")}</dt>
              <dd>{errNo === null ? t("room.none") : String(errNo)}</dd>
            </>
          )}
          {why && (
            <>
              <dt>{t("room.reg.why")}</dt>
              <dd>{why}</dd>
            </>
          )}
        </dl>
      )}
      {statusError && <Note msg={statusError} />}
    </div>
  );

  return (
    <>
      <section className="section" aria-labelledby={`${id}-now`}>
        <h2 id={`${id}-now`}>{t("room.now.heading")}</h2>
        {room ? (
          <dl className="facts">
            <dt>{t("room.now.value")}</dt>
            <dd>{roomC === null ? t("room.none") : celsius(roomC)}</dd>
            <dt>{t("room.now.source")}</dt>
            <dd>{t(sourceKey(room.source))}</dd>
            <dt>{t("room.now.age")}</dt>
            {/* The device sends 0 when it holds no time for the value (a fixed value). */}
            <dd>{ageMs === null || ageMs <= 0 ? t("room.none") : t("room.ago", { n: Math.floor(ageMs / 1000) })}</dd>
          </dl>
        ) : (
          !roomError && <p className="muted">{t("room.loading")}</p>
        )}
        {roomError && <Note msg={roomError} />}
      </section>

      {view === "registered" && (
        <>
          <section className="section" aria-labelledby={`${id}-sensor`}>
            <h2 id={`${id}-sensor`}>{t("room.sensor.heading")}</h2>
            {sensor ? (
              <dl className="facts">
                <dt>{t("room.sensor.subscribed")}</dt>
                <dd>{yesNo(sensor.subscribed)}</dd>
                <dt>{t("room.sensor.last")}</dt>
                <dd>
                  {lastC === null
                    ? t("room.none")
                    : lastAge === null
                      ? celsius(lastC)
                      : t("room.sensor.lastValue", { value: celsius(lastC), n: lastAge })}
                </dd>
                <dt>{t("room.sensor.reports")}</dt>
                <dd>{count(sensor.reports)}</dd>
                <dt>{t("room.sensor.resubscribes")}</dt>
                <dd>{count(sensor.resubscribes)}</dd>
                <dt>{t("room.sensor.lastError")}</dt>
                <dd>{count(sensor.last_error)}</dd>
              </dl>
            ) : (
              !sensorError && <p className="muted">{t("room.loading")}</p>
            )}
            {sensorError && <Note msg={sensorError} />}
          </section>

          <section className="section" aria-labelledby={`${id}-forget`}>
            <h2 id={`${id}-forget`}>{t("room.reg.heading")}</h2>
            <p className="muted">{t("room.forget.lead")}</p>
            <div className="toolbar">
              <button type="button" onClick={() => setAsking(true)} disabled={forgetBusy}>
                {t("room.forget.button")}
              </button>
            </div>
            {registration?.result === "ok" && <Note msg={{ key: "room.reg.ok", bad: false }} />}
          </section>
        </>
      )}

      {view === "unknown" && (
        <section className="section">
          {sensorError ? null : sensor ? <Note msg={{ key: "room.reg.unknown", bad: true }} /> : <p className="muted">{t("room.loading")}</p>}
          {sensorError && <Note msg={sensorError} />}
        </section>
      )}

      {view === "unregistered" && (
        <section className="section" aria-labelledby={`${id}-reg`}>
          <h2 id={`${id}-reg`}>{t("room.reg.heading")}</h2>
          <p className="muted">{t("room.reg.lead")}</p>
          <ol className="rows">
            <Step n={1}>
              <p>{t("room.reg.step1")}</p>
            </Step>

            <Step n={2}>
              <p>{t("room.reg.step2", { n: DISCOVER_S })}</p>
              <div className="toolbar">
                {/* The one primary of the screen: "search" until something is found, then "register". */}
                <button
                  type="button"
                  className={found.length === 0 && !running ? "primary" : ""}
                  onClick={() => void startSearch()}
                  disabled={search === "running" || running}
                >
                  {search === "idle" ? t("room.reg.search") : t("room.reg.searchAgain")}
                </button>
              </div>
              {search === "running" && (
                <p className="status-line" role="status">
                  <span className="status-dot wait" aria-hidden="true" />
                  <span>{t("room.reg.searching")}</span>
                </p>
              )}
              {searchError && <Note msg={searchError} />}
              {search === "done" && found.length === 0 && !running && !searchError && <p className="muted">{t("room.reg.noneFound")}</p>}
            </Step>

            <Step n={3}>
              <p>{t("room.reg.step3")}</p>
              {found.length > 0 && (
                <div className="rows" role="radiogroup" aria-label={t("room.reg.list")}>
                  {found.map((f, i) => {
                    const name = maskCodes(str(f.device_name) || str(f.instance)) || t("room.reg.noName");
                    const product = maskCodes(str(f.vendor_product));
                    const disc = num(f.discriminator);
                    return (
                      <label className="row" key={i}>
                        <input type="radio" name={`${id}-found`} checked={pick === i} onChange={() => setPick(i)} disabled={running} />
                        <span className="what">
                          {name}
                          <span className="muted small">
                            {[product, disc === null ? "" : t("room.reg.discriminator", { n: disc }), maskCodes(str(f.address))].filter(Boolean).join(" · ")}
                          </span>
                        </span>
                      </label>
                    );
                  })}
                </div>
              )}
              <div className="row field">
                <label htmlFor={`${id}-code`}>{t("room.reg.codeLabel")}</label>
                <input
                  id={`${id}-code`}
                  type="text"
                  inputMode="numeric"
                  autoComplete="off"
                  autoCorrect="off"
                  autoCapitalize="off"
                  spellCheck={false}
                  value={code}
                  onChange={(e) => setCode(e.target.value)}
                  aria-describedby={`${id}-code-hint`}
                  disabled={running}
                />
              </div>
              <p className="muted small" id={`${id}-code-hint`}>
                {t("room.reg.codeHint")}
              </p>
              <div className="toolbar">
                <button
                  type="button"
                  className={found.length > 0 && !running ? "primary" : ""}
                  onClick={() => void register()}
                  disabled={running || pick === null || code.trim() === ""}
                >
                  {t("room.reg.register")}
                </button>
              </div>
            </Step>

            <Step n={4}>
              <p>{t("room.reg.step4")}</p>
              {registrationView}
            </Step>
          </ol>
          {regNote && <Note msg={regNote} />}
        </section>
      )}

      {forgetNote && (
        <section className="section">
          <Note msg={forgetNote} />
        </section>
      )}

      {asking && (
        <ConfirmDialog
          title={t("room.forget.confirmTitle")}
          body={t("room.forget.confirmBody")}
          confirmLabel={t("room.forget.confirmOk")}
          onConfirm={() => void forget()}
          onCancel={() => setAsking(false)}
        />
      )}
    </>
  );
}
