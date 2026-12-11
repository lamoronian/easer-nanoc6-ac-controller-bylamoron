//! The device worker: one thread owns the serial port for the life of the app, runs the requests one after
//! another and, while it has nothing to do, reads the port with `Rpc::pump` so that log lines and notifications
//! reach the screens as events. A read or write error closes the port and reports "disconnected".
use irdef_lib::device::{api, CallError, Incoming, PairingCode, Rpc, SerialTransport, Transport};
use irdef_lib::mask::mask_codes;
use serde::Serialize;
use serde_json::{json, Value};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, Sender};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

/// `device://log`: one non-JSON line from the device, pairing codes already masked.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct LogEvent {
    /// Local time, `HH:MM:SS.mmm`.
    pub time: String,
    pub line: String,
}

/// `device://connection`
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct ConnectionEvent {
    pub connected: bool,
    /// The port while connected, otherwise `None`.
    pub port: Option<String>,
    /// Why the link is down when it was not the user's doing.
    pub reason: Option<String>,
    /// Which firmware answered `system.info`, while connected; otherwise `None`.
    pub kind: Option<DeviceKind>,
    /// `system.info.version` while connected, when the device sent a string.
    pub version: Option<String>,
}

pub const IR_AC_NAME: &str = "ir-ac-remote";

/// The firmware on the board, told apart by the `name` in its `system.info` reply.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum DeviceKind {
    IrAc,
    Unknown,
}

impl DeviceKind {
    pub fn from_info(info: &Value) -> Self {
        match info.get("name").and_then(Value::as_str) {
            Some(IR_AC_NAME) => Self::IrAc,
            _ => Self::Unknown,
        }
    }
}

/// "Connected" as the screens hear of it, from the `system.info` reply of the board.
fn connected_event(port: &str, info: &Value) -> ConnectionEvent {
    ConnectionEvent {
        connected: true,
        port: Some(port.to_string()),
        reason: None,
        kind: Some(DeviceKind::from_info(info)),
        version: info
            .get("version")
            .and_then(Value::as_str)
            .map(mask_codes),
    }
}

/// "Not connected", with the reason when it was not the user's doing.
fn disconnected_event(reason: Option<String>) -> ConnectionEvent {
    ConnectionEvent {
        connected: false,
        port: None,
        reason,
        kind: None,
        version: None,
    }
}

/// `device://notify`: a notification object from the device (`ir.captured` and so on).
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct NotifyEvent {
    pub method: String,
    pub params: Value,
}

/// `device://progress`: how much of a model definition has been sent.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct ProgressEvent {
    pub done: usize,
    pub total: usize,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Event {
    Log(LogEvent),
    Connection(ConnectionEvent),
    Notify(NotifyEvent),
    Progress(ProgressEvent),
}

/// Where the worker sends its events (the Tauri side turns them into `emit` calls).
pub type Emit = Arc<dyn Fn(Event) + Send + Sync>;

/// A job that runs on the worker thread with the connection. It returns the reason to close the port when it hit
/// a serial I/O error (the port is broken), otherwise `None`.
pub type RawJob<T> = Box<dyn FnOnce(&mut Rpc<T>, DeviceKind) -> Option<String> + Send>;

pub enum Request<T: Transport = SerialTransport> {
    Connect(String),
    Disconnect,
    Call {
        method: String,
        params: Value,
        timeout_ms: u64,
        reply: Sender<Result<Value, String>>,
    },
    /// Runs a closure with the `Rpc` on the worker thread (for multi-call jobs such as `api::model_put`).
    /// Dropped without running when there is no connection.
    Raw(RawJob<T>),
    /// Sends a model definition, then waits for the rebooted board to come back on the same port.
    PutModel {
        text: String,
        reply: Sender<Result<Value, String>>,
    },
    /// Closes the port (if open) and answers with the port it held, so that another owner (the flasher) can use it.
    /// A capture the app started is stopped first.
    Release { reply: Sender<Option<String>> },
    /// `ir.capture.start`. `renew` restarts a running capture to extend it: the device then reports the end of
    /// the old one, which is not passed on (the capture goes on).
    CaptureStart {
        timeout_s: u32,
        renew: bool,
        reply: Sender<Result<Value, String>>,
    },
    /// `ir.capture.stop`.
    CaptureStop { reply: Sender<Result<Value, String>> },
    /// One of the confirmed device actions. When the device answers that it is rebooting, the port is opened
    /// again like after a model is stored.
    Action {
        action: DeviceAction,
        reply: Sender<Result<Value, String>>,
    },
    /// Opens `port` again and again until `system.info` answers or `total` is over (a board that is restarting).
    Reopen {
        port: String,
        total: Duration,
        reply: Sender<Result<(), String>>,
    },
}

#[derive(Debug, Clone)]
pub struct WorkerConfig {
    /// How long one `system.info` try waits while connecting.
    pub handshake_attempt: Duration,
    /// How long the connecting tries last in all.
    pub handshake_total: Duration,
    /// How long one idle read of the port waits.
    pub idle_pump: Duration,
    /// How long to wait for the board's port to come back after a model is stored.
    pub reconnect_total: Duration,
    /// The pause between two tries to open the port again.
    pub reconnect_pause: Duration,
}

impl Default for WorkerConfig {
    fn default() -> Self {
        WorkerConfig {
            handshake_attempt: Duration::from_millis(300),
            handshake_total: Duration::from_secs(5),
            idle_pump: Duration::from_millis(50),
            reconnect_total: Duration::from_secs(15),
            reconnect_pause: Duration::from_millis(250),
        }
    }
}

type Opener<T> = Box<dyn FnMut(&str) -> Result<T, String> + Send>;

pub struct DeviceWorker<T: Transport + Send + 'static = SerialTransport> {
    tx: Sender<Request<T>>,
    /// The last connection event the worker emitted (for a page that loads while a port is already open).
    state: Arc<Mutex<ConnectionEvent>>,
}

impl<T: Transport + Send + 'static> Clone for DeviceWorker<T> {
    fn clone(&self) -> Self {
        DeviceWorker {
            tx: self.tx.clone(),
            state: self.state.clone(),
        }
    }
}

/// What `device_action` can do. Each one needs the screen's confirmation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceAction {
    Reboot,
    AcReset,
    Decommission,
    EraseAll,
}

impl DeviceAction {
    pub fn parse(kind: &str) -> Result<Self, String> {
        match kind {
            "reboot" => Ok(Self::Reboot),
            "ac_reset" => Ok(Self::AcReset),
            "decommission" => Ok(Self::Decommission),
            "erase_all" => Ok(Self::EraseAll),
            other => Err(format!("unknown_action: {}", mask_codes(other))),
        }
    }
}

/// One call of the thermometer / room-temperature screen (the board's `room.*` calls). `Commission` carries the thermometer's pairing code:
/// its `Debug` leaves it out.
#[derive(serde::Deserialize, Clone, PartialEq)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum RoomCall {
    Get,
    SensorStatus,
    Discover { seconds: u32 },
    Discovered,
    Commission { code: String, index: u32 },
    CommissionStatus,
    Set { celsius: f64 },
    /// Removes the registered thermometer (the firmware never reboots for this). Always sent with `confirm: true`: the
    /// screen asks the user first.
    Forget,
}

impl std::fmt::Debug for RoomCall {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Get => write!(f, "Get"),
            Self::SensorStatus => write!(f, "SensorStatus"),
            Self::Discover { seconds } => write!(f, "Discover {{ seconds: {seconds} }}"),
            Self::Discovered => write!(f, "Discovered"),
            Self::Commission { index, .. } => write!(f, "Commission {{ code: <code>, index: {index} }}"),
            Self::CommissionStatus => write!(f, "CommissionStatus"),
            Self::Set { celsius } => write!(f, "Set {{ celsius: {celsius} }}"),
            Self::Forget => write!(f, "Forget"),
        }
    }
}

impl RoomCall {
    /// The method and params to send, or the error token when the call is not worth sending.
    fn to_request(&self) -> Result<(&'static str, Value), String> {
        Ok(match self {
            Self::Get => ("room.get", json!({})),
            Self::SensorStatus => ("room.sensor_status", json!({})),
            Self::Discover { seconds } => ("room.discover", json!({"seconds": (*seconds).clamp(5, 120)})),
            Self::Discovered => ("room.discovered", json!({})),
            Self::CommissionStatus => ("room.commission_status", json!({})),
            Self::Commission { code, index } => {
                let digits: String = code.chars().filter(|c| !c.is_whitespace() && *c != '-').collect();
                let ok = (digits.len() == 11 || digits.len() == 21) && digits.bytes().all(|b| b.is_ascii_digit());
                if !ok {
                    return Err("bad_code".to_string());
                }
                ("room.commission", json!({"code": digits, "index": index}))
            }
            Self::Set { celsius } => {
                if !(-20.0..=60.0).contains(celsius) {
                    return Err("bad_value".to_string());
                }
                ("room.set", json!({"celsius": celsius}))
            }
            Self::Forget => ("room.forget", json!({"confirm": true})),
        })
    }
}

impl DeviceWorker<SerialTransport> {
    /// The worker for the real serial port.
    pub fn spawn_serial(emit: Emit) -> Self {
        DeviceWorker::spawn(
            Box::new(SerialTransport::open),
            emit,
            WorkerConfig::default(),
        )
    }
}

impl<T: Transport + Send + 'static> DeviceWorker<T> {
    pub fn spawn(open: Opener<T>, emit: Emit, config: WorkerConfig) -> Self {
        let (tx, rx) = mpsc::channel();
        let state = Arc::new(Mutex::new(disconnected_event(None)));
        let seen = state.clone();
        let emit: Emit = Arc::new(move |event| {
            if let Event::Connection(c) = &event {
                if let Ok(mut s) = seen.lock() {
                    *s = c.clone();
                }
            }
            emit(event)
        });
        thread::Builder::new()
            .name("device-worker".into())
            .spawn(move || run_loop(rx, open, emit, config))
            .expect("start the device worker thread");
        DeviceWorker { tx, state }
    }

    /// The connection as the screens last heard of it.
    pub fn connection(&self) -> ConnectionEvent {
        self.state
            .lock()
            .map(|s| s.clone())
            .unwrap_or_else(|_| disconnected_event(None))
    }

    /// The kind of firmware on the connected board (`None` while not connected).
    pub fn kind(&self) -> Option<DeviceKind> {
        self.connection().kind
    }

    pub fn sender(&self) -> Sender<Request<T>> {
        self.tx.clone()
    }

    /// Queues a connection; the outcome arrives as a `device://connection` event.
    pub fn connect(&self, port: &str) -> Result<(), String> {
        self.tx
            .send(Request::Connect(port.to_string()))
            .map_err(|_| STOPPED.to_string())
    }

    pub fn disconnect(&self) {
        let _ = self.tx.send(Request::Disconnect);
    }

    /// One JSON-RPC call; waits for the reply (or the error that ended the wait).
    pub fn call(&self, method: &str, params: Value, timeout_ms: u64) -> Result<Value, String> {
        let (reply, wait) = mpsc::channel();
        self.tx
            .send(Request::Call {
                method: method.to_string(),
                params,
                timeout_ms,
                reply,
            })
            .map_err(|_| STOPPED.to_string())?;
        wait.recv().map_err(|_| STOPPED.to_string())?
    }

    /// The call behind the `rpc_call` command: refuses the methods that have their own commands, before anything is
    /// written (even without a connection).
    pub fn generic_call(
        &self,
        method: &str,
        params: Value,
        timeout_ms: u64,
    ) -> Result<Value, String> {
        if let Some(why) = refuse_generic(method) {
            return Err(why);
        }
        let method = method.to_string();
        let timeout = Duration::from_millis(timeout_ms.clamp(1, 60_000));
        self.run(move |rpc, _| rpc.call(&method, params, timeout))?
            .map_err(|e| call_error_message(&e))
    }

    pub fn raw(&self, f: RawJob<T>) -> Result<(), String> {
        self.tx
            .send(Request::Raw(f))
            .map_err(|_| STOPPED.to_string())
    }

    /// Runs `f` on the worker thread with the connection (and the kind of firmware that answered when it was made)
    /// and waits for its result. Without a connection the job is dropped and this returns "not connected" at once.
    /// A serial I/O error of `f` closes the port.
    pub fn run<V: Send + 'static>(
        &self,
        f: impl FnOnce(&mut Rpc<T>, DeviceKind) -> Result<V, CallError> + Send + 'static,
    ) -> Result<Result<V, CallError>, String> {
        let (tx, wait) = mpsc::channel();
        self.raw(Box::new(move |rpc, kind| {
            let result = f(rpc, kind);
            let broken = match &result {
                Err(e @ CallError::Io(_)) => Some(call_error_message(e)),
                _ => None,
            };
            let _ = tx.send(result);
            broken
        }))?;
        wait.recv().map_err(|_| NOT_CONNECTED.to_string())
    }

    /// Sends a request and waits for its reply.
    fn ask<R>(&self, make: impl FnOnce(Sender<R>) -> Request<T>) -> Result<R, String> {
        let (reply, wait) = mpsc::channel();
        self.tx.send(make(reply)).map_err(|_| STOPPED.to_string())?;
        wait.recv().map_err(|_| STOPPED.to_string())
    }

    /// `matter.status`.
    pub fn matter_status(&self) -> Result<Value, String> {
        self.run(|rpc, _| api::matter_status(rpc))?
            .map_err(|e| call_error_message(&e))
    }

    /// `matter.code`. The error text is masked; the code itself goes to the caller and nowhere else.
    pub fn matter_code(&self) -> Result<PairingCode, String> {
        self.run(|rpc, _| api::matter_code(rpc))?
            .map_err(|e| call_error_message(&e))
    }

    /// A `room.*` call of the new firmware. The kind is checked on the worker thread: a board that is not the new one
    /// gets `Err("room_unsupported")` and nothing is written; without a connection it is `not_connected`. Device errors
    /// that start with `no_matter`, `registered` or `busy` become the tokens `NO_MATTER`, `room_registered` and
    /// `room_busy`; any other error text is masked (the thermometer's code may be in it).
    pub fn room(&self, call: RoomCall) -> Result<Value, String> {
        let (method, params) = call.to_request()?;
        self.run(move |rpc, kind| match kind {
            DeviceKind::IrAc => rpc.call(method, params, Duration::from_secs(5)).map(Ok),
            DeviceKind::Unknown => Ok(Err("room_unsupported".to_string())),
        })?
        .map_err(|e| room_error_message(&e))?
    }

    /// `model.get`: the definition stored on the device, as JSON text. It has its own path because the generic call
    /// refuses `model.*`.
    pub fn model_get(&self) -> Result<String, String> {
        self.run(|rpc, _| api::model_get(rpc))?
            .map_err(|e| model_error_message(&e))
    }

    /// `ac.get`: `{state, stats}`. The device answers "no_model" while it waits for a definition.
    pub fn ac_get(&self) -> Result<Value, String> {
        self.run(|rpc, _| api::ac_get(rpc))?
            .map_err(|e| model_error_message(&e))
    }

    /// `ac.set` with the changed fields only (a JSON object).
    pub fn ac_set(&self, change: Value) -> Result<Value, String> {
        if !change.is_object() {
            return Err("needs_object".to_string());
        }
        self.run(move |rpc, _| api::ac_set(rpc, change))?
            .map_err(|e| model_error_message(&e))
    }

    /// `ac.send`: sends the current state again.
    pub fn ac_send(&self) -> Result<Value, String> {
        self.run(|rpc, _| api::ac_send(rpc))?
            .map_err(|e| model_error_message(&e))
    }

    /// `ac.command`: one of the model's one-shot commands.
    pub fn ac_command(&self, name: String) -> Result<Value, String> {
        self.run(move |rpc, _| api::ac_command(rpc, &name))?
            .map_err(|e| model_error_message(&e))
    }

    /// `ir.capture.start`: the device sends every signal it receives as an `ir.captured` notification until the
    /// capture is stopped or `timeout_s` is over (then `ir.capture.ended`). The worker remembers the capture and
    /// stops it before it lets the port go (disconnect, release, the end of the worker).
    pub fn capture_start(&self, timeout_s: u32) -> Result<Value, String> {
        self.ask(|reply| Request::CaptureStart {
            timeout_s,
            renew: false,
            reply,
        })?
    }

    /// Starts the running capture again with a fresh `timeout_s`, so that it lasts while the screen is capturing
    /// and ends soon after the screen is gone. The end of the old capture is not reported. When no capture is
    /// active (the screen has just stopped it), nothing is sent and the reply is `{"renewed": false}`.
    pub fn capture_renew(&self, timeout_s: u32) -> Result<Value, String> {
        self.ask(|reply| Request::CaptureStart {
            timeout_s,
            renew: true,
            reply,
        })?
    }

    /// `ir.capture.stop`.
    pub fn capture_stop(&self) -> Result<Value, String> {
        self.ask(|reply| Request::CaptureStop { reply })?
    }

    /// Sends one raw signal again (`ir.raw.begin`, `ir.raw.chunk`..., `ir.raw.send`). The generic call refuses
    /// `ir.raw.*`; this is their only way out.
    pub fn send_raw(&self, us: Vec<u32>, carrier_hz: u32) -> Result<Value, String> {
        self.run(move |rpc, _| api::send_raw(rpc, &us, carrier_hz))?
            .map_err(|e| call_error_message(&e))
    }

    /// Reboot, reset the AC state, remove the Matter registration or erase everything. `confirm` must be the
    /// screen's answer to its own confirmation; an unknown `kind` or a missing confirmation sends nothing. When the
    /// device answers `rebooting`, this waits (up to 15 s) for it to answer on the same port again, like
    /// `put_model`; `Err("reconnect_failed")` when it does not come back in time.
    pub fn device_action(&self, kind: &str, confirm: bool) -> Result<Value, String> {
        let action = DeviceAction::parse(kind)?;
        if !confirm {
            return Err("confirm_required".to_string());
        }
        self.ask(|reply| Request::Action { action, reply })?
    }

    /// Sends a model definition (JSON text) and waits for the board to restart and answer on the same port.
    /// `Err("reconnect_failed")` when it does not come back in time. Progress goes out as `device://progress`.
    pub fn put_model(&self, text: String) -> Result<Value, String> {
        let (reply, wait) = mpsc::channel();
        self.tx
            .send(Request::PutModel { text, reply })
            .map_err(|_| STOPPED.to_string())?;
        wait.recv().map_err(|_| STOPPED.to_string())?
    }

    /// Closes the connection and returns the port it held (`None` when there was none). When this returns, the
    /// worker no longer has the port open.
    pub fn release(&self) -> Result<Option<String>, String> {
        self.ask(|reply| Request::Release { reply })
    }

    /// For the app's exit: stops a running capture and closes the port, waiting at most `wait` (a job that is
    /// still running is not waited for longer).
    pub fn shutdown(&self, wait: Duration) {
        let (reply, done) = mpsc::channel();
        if self.tx.send(Request::Release { reply }).is_ok() {
            let _ = done.recv_timeout(wait);
        }
    }

    /// Connects to `port`, retrying until the board answers or `total` is over (it may still be restarting).
    /// `Err("reconnect_failed")` when it does not come back in time.
    pub fn reopen(&self, port: &str, total: Duration) -> Result<(), String> {
        let (reply, wait) = mpsc::channel();
        self.tx
            .send(Request::Reopen {
                port: port.to_string(),
                total,
                reply,
            })
            .map_err(|_| STOPPED.to_string())?;
        wait.recv().map_err(|_| STOPPED.to_string())?
    }
}

/// What the control commands return when the device holds no model definition; the screen maps it to its own text.
pub const NO_MODEL: &str = "no_model";
const NO_MATTER: &str = "NO_MATTER";
const ROOM_REGISTERED: &str = "room_registered";
const ROOM_BUSY: &str = "room_busy";

const STOPPED: &str = "worker_stopped";
/// How long the worker waits for `ir.capture.stop` before it lets the port go anyway.
const CAPTURE_STOP_WAIT: Duration = Duration::from_secs(1);
const NOT_CONNECTED: &str = "not_connected";
const RECONNECT_FAILED: &str = "reconnect_failed";

/// `matter.code` returns the pairing code, `room.commission` and `room.pase` carry the thermometer's pairing code, `ir.raw.*` and
/// `model.*` move big payloads in steps: the generic call refuses them on every board (each has its own command).
/// A name with any character other than `[A-Za-z0-9._]` is refused first: the firmware compares names with
/// `strcmp`, so "matter.code\0x" would reach it as `matter.code`.
fn refuse_generic(method: &str) -> Option<String> {
    let name = method.trim();
    let odd = name.chars().any(|c| !(c.is_ascii_alphanumeric() || c == '.' || c == '_'));
    let m = name.to_ascii_lowercase();
    let refused = odd
        || m == "matter.code"
        || m == "room.commission"
        || m == "room.pase"
        || m.starts_with("ir.raw.")
        || m.starts_with("model.");
    refused.then(|| format!("generic_refused: {}", mask_codes(method.trim())))
}

fn local_time() -> String {
    chrono::Local::now().format("%H:%M:%S%.3f").to_string()
}

/// Like `call_error_message`, but the "device holds no model" reply becomes the stable token `NO_MODEL`.
/// The firmware sends no distinct JSON-RPC error code for it (both replies use E_FAILED, and `Rpc::call` keeps
/// only the message), so it is recognised by its text, here and nowhere else. Mirrors firmware/ir_ac/src/rpc/rpc.cpp:
/// `model.get` fails with "機種定義がない" (mModelGet) and every `ac.*` call with "no_model: ..." (requireController).
fn model_error_message(e: &CallError) -> String {
    match e {
        CallError::Device(m) if m.starts_with("no_model") || m.trim() == "機種定義がない" => NO_MODEL.to_string(),
        _ => call_error_message(e),
    }
}

/// Like `call_error_message`, but the firmware's `room.*` refusals become stable tokens (recognised by the text's
/// start, here and nowhere else). Everything else stays masked.
fn room_error_message(e: &CallError) -> String {
    if let CallError::Device(m) = e {
        let m = m.trim_start();
        if m.starts_with("no_matter") {
            return NO_MATTER.to_string();
        }
        if m.starts_with("registered") {
            return ROOM_REGISTERED.to_string();
        }
        if m.starts_with("busy") {
            return ROOM_BUSY.to_string();
        }
    }
    call_error_message(e)
}

pub(crate) fn call_error_message(e: &CallError) -> String {
    let text = match e {
        CallError::Device(m) => m.clone(),
        CallError::Timeout => "timeout".to_string(),
        CallError::Io(err) => format!("serial_io: {err}"),
    };
    mask_codes(&text)
}

struct Connected<T: Transport> {
    rpc: Rpc<T>,
    port: String,
    /// Which firmware answered `system.info` when this connection was made; the jobs route on it.
    kind: DeviceKind,
    /// An `ir.capture.start` of the app succeeded and no stop has been sent since.
    capturing: bool,
    /// While set, the device's `ir.capture.ended` is not passed on (a renewal restarts the capture).
    quiet_end: Arc<AtomicBool>,
}

/// An `Rpc` on a freshly opened port, with its log lines and notifications going to `emit`.
fn new_rpc<T: Transport>(transport: T, emit: &Emit) -> (Rpc<T>, Arc<AtomicBool>) {
    let quiet_end = Arc::new(AtomicBool::new(false));
    let mut rpc = Rpc::new(transport, false);
    rpc.set_incoming(incoming_sink(emit.clone(), quiet_end.clone()));
    (rpc, quiet_end)
}

/// Stops a capture the app started (errors ignored), so that the board does not keep the receiver to itself
/// after the app has let the port go.
fn stop_capture<T: Transport>(conn: &mut Option<Connected<T>>) {
    if let Some(c) = conn.as_mut() {
        if c.capturing {
            c.capturing = false;
            let _ = c.rpc.call("ir.capture.stop", json!({}), CAPTURE_STOP_WAIT);
        }
    }
}

/// The reply of a call on the open connection: the error as text, and a serial I/O error closes the port.
fn answer<T: Transport>(
    conn: &mut Option<Connected<T>>,
    emit: &Emit,
    result: Result<Value, CallError>,
) -> Result<Value, String> {
    result.map_err(|e| {
        let msg = call_error_message(&e);
        if matches!(e, CallError::Io(_)) {
            close(conn, emit, Some(msg.clone()));
        }
        msg
    })
}

fn run_loop<T: Transport + Send + 'static>(
    rx: Receiver<Request<T>>,
    mut open: Opener<T>,
    emit: Emit,
    cfg: WorkerConfig,
) {
    let mut conn: Option<Connected<T>> = None;
    loop {
        // Idle and connected: look at the port between requests so that log lines and notifications flow.
        // Not connected: nothing to read, so wait for the next request without polling.
        let next = if conn.is_some() {
            rx.recv_timeout(Duration::from_millis(5))
        } else {
            rx.recv().map_err(|_| RecvTimeoutError::Disconnected)
        };
        match next {
            Ok(req) => handle(req, &mut conn, &mut open, &emit, &cfg),
            Err(RecvTimeoutError::Timeout) => {
                if let Some(c) = conn.as_mut() {
                    if let Err(e) = c.rpc.pump(cfg.idle_pump) {
                        close(&mut conn, &emit, Some(mask_codes(&format!("serial_io: {e}"))));
                    }
                }
            }
            Err(RecvTimeoutError::Disconnected) => break,
        }
    }
    // Every handle of the worker is gone (the app is closing): do not leave a capture running on the board.
    stop_capture(&mut conn);
}

fn handle<T: Transport + Send + 'static>(
    req: Request<T>,
    conn: &mut Option<Connected<T>>,
    open: &mut Opener<T>,
    emit: &Emit,
    cfg: &WorkerConfig,
) {
    match req {
        Request::Connect(port) => {
            stop_capture(conn);
            *conn = None; // a new connection replaces the old one
            match open(&port) {
                Err(reason) => emit(Event::Connection(disconnected_event(Some(mask_codes(&reason))))),
                Ok(transport) => {
                    let (mut rpc, quiet_end) = new_rpc(transport, emit);
                    match handshake(&mut rpc, cfg) {
                        Ok(info) => {
                            let event = connected_event(&port, &info);
                            *conn = Some(Connected {
                                rpc,
                                port,
                                kind: DeviceKind::from_info(&info),
                                capturing: false,
                                quiet_end,
                            });
                            emit(Event::Connection(event));
                        }
                        Err(reason) => emit(Event::Connection(disconnected_event(Some(reason)))),
                    }
                }
            }
        }
        Request::Disconnect => {
            stop_capture(conn);
            close(conn, emit, None);
        }
        Request::Call {
            method,
            params,
            timeout_ms,
            reply,
        } => {
            let Some(c) = conn.as_mut() else {
                let _ = reply.send(Err(NOT_CONNECTED.to_string()));
                return;
            };
            let timeout = Duration::from_millis(timeout_ms.clamp(1, 60_000));
            match c.rpc.call(&method, params, timeout) {
                Ok(v) => {
                    let _ = reply.send(Ok(v));
                }
                Err(e) => {
                    let msg = call_error_message(&e);
                    let _ = reply.send(Err(msg.clone()));
                    // A device that answers with an error is still there; a broken port is not.
                    if matches!(e, CallError::Io(_)) {
                        close(conn, emit, Some(msg));
                    }
                }
            }
        }
        Request::Raw(job) => {
            if let Some(c) = conn.as_mut() {
                if let Some(reason) = job(&mut c.rpc, c.kind) {
                    close(conn, emit, Some(reason));
                }
            }
        }
        Request::CaptureStart {
            timeout_s,
            renew,
            reply,
        } => {
            let Some(c) = conn.as_mut() else {
                let _ = reply.send(Err(NOT_CONNECTED.to_string()));
                return;
            };
            // A renewal that arrives after the capture was stopped must not start it again.
            if renew && !c.capturing {
                let _ = reply.send(Ok(json!({"renewed": false})));
                return;
            }
            c.quiet_end.store(renew, Ordering::SeqCst);
            let result = api::capture_start(&mut c.rpc, timeout_s);
            c.quiet_end.store(false, Ordering::SeqCst);
            if result.is_ok() {
                c.capturing = true;
            }
            let _ = reply.send(answer(conn, emit, result));
        }
        Request::CaptureStop { reply } => {
            let Some(c) = conn.as_mut() else {
                let _ = reply.send(Err(NOT_CONNECTED.to_string()));
                return;
            };
            c.capturing = false;
            let result = api::capture_stop(&mut c.rpc);
            let _ = reply.send(answer(conn, emit, result));
        }
        Request::Action { action, reply } => {
            let _ = reply.send(device_action(action, conn, open, emit, cfg));
        }
        Request::PutModel { text, reply } => {
            let _ = reply.send(put_model(&text, conn, open, emit, cfg));
        }
        Request::Release { reply } => {
            let held = conn.as_ref().map(|c| c.port.clone());
            if held.is_some() {
                stop_capture(conn);
                close(conn, emit, None);
            }
            let _ = reply.send(held);
        }
        Request::Reopen { port, total, reply } => {
            stop_capture(conn);
            *conn = None; // a new connection replaces the old one
            let _ = reply.send(reopen(&port, total, conn, open, emit, cfg));
        }
    }
}

/// Closes the port (if open) and tells the screens. `reason` is `None` when the user asked for it.
fn close<T: Transport>(conn: &mut Option<Connected<T>>, emit: &Emit, reason: Option<String>) {
    *conn = None;
    emit(Event::Connection(disconnected_event(reason)));
}

fn incoming_sink(emit: Emit, quiet_end: Arc<AtomicBool>) -> Box<dyn FnMut(Incoming) + Send> {
    Box::new(move |item| match item {
        // `Incoming::Log` is already masked; mask again so that nothing reaches an event unmasked.
        Incoming::Log(line) => emit(Event::Log(LogEvent {
            time: local_time(),
            line: mask_codes(&line),
        })),
        Incoming::Notify { method, .. }
            if method == "ir.capture.ended" && quiet_end.load(Ordering::SeqCst) => {}
        Incoming::Notify { method, params } => emit(Event::Notify(NotifyEvent { method, params })),
    })
}

/// A confirmed device action on the open connection. The board restarts after a reply with `rebooting: true`,
/// so the port is dropped and opened again (the same name) until `system.info` answers or `cfg.reconnect_total`
/// is over, as after `put_model`.
fn device_action<T: Transport + Send + 'static>(
    action: DeviceAction,
    conn: &mut Option<Connected<T>>,
    open: &mut Opener<T>,
    emit: &Emit,
    cfg: &WorkerConfig,
) -> Result<Value, String> {
    let Some(c) = conn.as_mut() else {
        return Err(NOT_CONNECTED.to_string());
    };
    let result = match action {
        DeviceAction::Reboot => api::reboot(&mut c.rpc),
        DeviceAction::AcReset => api::ac_reset(&mut c.rpc),
        DeviceAction::Decommission => api::matter_decommission(&mut c.rpc),
        DeviceAction::EraseAll => api::device_erase_all(&mut c.rpc),
    };
    let port = c.port.clone();
    let reply = answer(conn, emit, result)?;
    if reply["rebooting"] != json!(true) {
        return Ok(reply);
    }
    *conn = None; // the board is restarting; its old port is gone
    reopen(&port, cfg.reconnect_total, conn, open, emit, cfg).map(|()| reply)
}

/// `api::model_put` on the open connection. The board restarts after it commits, so the port is dropped and
/// opened again (the same name) until `system.info` answers or `cfg.reconnect_total` is over.
fn put_model<T: Transport + Send + 'static>(
    text: &str,
    conn: &mut Option<Connected<T>>,
    open: &mut Opener<T>,
    emit: &Emit,
    cfg: &WorkerConfig,
) -> Result<Value, String> {
    let Some(c) = conn.as_mut() else {
        return Err(NOT_CONNECTED.to_string());
    };
    let mut progress =
        |done: usize, total: usize| emit(Event::Progress(ProgressEvent { done, total }));
    let reply = match api::model_put(&mut c.rpc, text, &mut progress) {
        Ok(v) => v,
        Err(e) => {
            let msg = call_error_message(&e);
            if matches!(e, CallError::Io(_)) {
                close(conn, emit, Some(msg.clone()));
            }
            return Err(msg);
        }
    };
    let port = c.port.clone();
    *conn = None; // the board is restarting; its old port is gone
    reopen(&port, cfg.reconnect_total, conn, open, emit, cfg).map(|()| reply)
}

/// Opens `port` until `system.info` answers or `total` is over. On success the connection is in `conn` and
/// "connected" has been reported; otherwise "disconnected" with `reconnect_failed`.
fn reopen<T: Transport + Send + 'static>(
    port: &str,
    total: Duration,
    conn: &mut Option<Connected<T>>,
    open: &mut Opener<T>,
    emit: &Emit,
    cfg: &WorkerConfig,
) -> Result<(), String> {
    let deadline = Instant::now() + total;
    loop {
        if let Ok(transport) = open(port) {
            let (mut rpc, quiet_end) = new_rpc(transport, emit);
            let left = deadline.saturating_duration_since(Instant::now());
            if let Ok(info) = handshake_within(&mut rpc, cfg, left.min(cfg.handshake_total)) {
                let event = connected_event(port, &info);
                *conn = Some(Connected {
                    rpc,
                    port: port.to_string(),
                    kind: DeviceKind::from_info(&info),
                    capturing: false,
                    quiet_end,
                });
                emit(Event::Connection(event));
                return Ok(());
            }
        }
        if Instant::now() >= deadline {
            close(conn, emit, Some(RECONNECT_FAILED.to_string()));
            return Err(RECONNECT_FAILED.to_string());
        }
        thread::sleep(cfg.reconnect_pause);
    }
}

/// Right after the port appears the board may still be starting: the first write can fail, and a partial line
/// can make it answer "not JSON". So send a lone newline (closes any partial line), then ask `system.info`
/// until it answers. Opening the port does not reset the board, so there are no DTR / RTS games here.
fn handshake<T: Transport>(rpc: &mut Rpc<T>, cfg: &WorkerConfig) -> Result<Value, String> {
    handshake_within(rpc, cfg, cfg.handshake_total)
}

fn handshake_within<T: Transport>(
    rpc: &mut Rpc<T>,
    cfg: &WorkerConfig,
    total: Duration,
) -> Result<Value, String> {
    let _ = rpc.transport_mut().send_line("");
    let deadline = Instant::now() + total;
    loop {
        let last = match rpc.call("system.info", json!({}), cfg.handshake_attempt) {
            Ok(info) => return Ok(info),
            Err(e) => {
                if matches!(e, CallError::Io(_)) {
                    thread::sleep(Duration::from_millis(50));
                }
                call_error_message(&e)
            }
        };
        if Instant::now() >= deadline {
            return Err(format!(
                "handshake_timeout: {:.1}; {last}",
                total.as_secs_f32()
            ));
        }
    }
}

/// The fake port and the scripted devices; `commands` tests use them too.
#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::collections::VecDeque;
    use std::io;
    use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
    use std::sync::Mutex;

    /// What the test sees of a fake port and what it can do to it.
    #[derive(Default)]
    pub(crate) struct Shared {
        /// Reads and writes fail while this is set (the USB cable is out).
        broken: AtomicBool,
        /// Every line written to the port, in order ("" is the lone newline).
        pub(crate) sent: Mutex<Vec<String>>,
        /// Lines the device prints by itself; delivered before anything else.
        inject: Mutex<VecDeque<String>>,
        opens: AtomicUsize,
        /// How many fake ports have been dropped (closed).
        closes: AtomicUsize,
        /// The next this-many opens fail (the board is rebooting and its port is not there yet).
        fail_opens: AtomicUsize,
        /// The text of the I/O error while `broken` is set ("device gone" when empty).
        io_message: Mutex<String>,
    }

    impl Shared {
        fn io_error(&self) -> io::Error {
            let m = self.io_message.lock().unwrap().clone();
            io::Error::new(
                io::ErrorKind::BrokenPipe,
                if m.is_empty() { "device gone".to_string() } else { m },
            )
        }

        /// Waits until `method` has been written to the port.
        fn wait_for(&self, method: &str) -> bool {
            let deadline = Instant::now() + Duration::from_secs(5);
            while Instant::now() < deadline {
                if self.methods().iter().any(|m| m == method) {
                    return true;
                }
                thread::sleep(Duration::from_millis(5));
            }
            false
        }
    }

    impl Shared {
        pub(crate) fn methods(&self) -> Vec<String> {
            self.sent
                .lock()
                .unwrap()
                .iter()
                .map(|l| {
                    if l.is_empty() {
                        String::new()
                    } else {
                        serde_json::from_str::<Value>(l).unwrap()["method"]
                            .as_str()
                            .unwrap()
                            .to_string()
                    }
                })
                .collect()
        }
    }

    pub(crate) type Responder = Box<dyn FnMut(&Value) -> Vec<String> + Send>;

    pub(crate) struct Fake {
        shared: Arc<Shared>,
        responder: Responder,
        inbox: VecDeque<String>,
    }

    impl Drop for Fake {
        fn drop(&mut self) {
            self.shared.closes.fetch_add(1, Ordering::SeqCst);
        }
    }

    impl Transport for Fake {
        fn send_line(&mut self, line: &str) -> io::Result<()> {
            if self.shared.broken.load(Ordering::SeqCst) {
                return Err(self.shared.io_error());
            }
            self.shared.sent.lock().unwrap().push(line.to_string());
            if !line.is_empty() {
                let req: Value = serde_json::from_str(line).expect("request is JSON");
                self.inbox.extend((self.responder)(&req));
            }
            Ok(())
        }
        fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>> {
            if self.shared.broken.load(Ordering::SeqCst) {
                return Err(self.shared.io_error());
            }
            if let Some(l) = self.shared.inject.lock().unwrap().pop_front() {
                return Ok(Some(l));
            }
            if let Some(l) = self.inbox.pop_front() {
                return Ok(Some(l));
            }
            thread::sleep(timeout.min(Duration::from_millis(5)));
            Ok(None)
        }
    }

    fn ok(req: &Value, result: Value) -> String {
        json!({"id": req["id"], "result": result}).to_string()
    }

    /// A device that answers every call; `ac.get` makes it "unplug" itself (no reply) when `unplug_on_ac_get`.
    fn answering(shared: &Arc<Shared>, unplug_on_ac_get: bool) -> Responder {
        let shared = shared.clone();
        Box::new(move |req| {
            if unplug_on_ac_get && req["method"] == "ac.get" {
                shared.broken.store(true, Ordering::SeqCst);
                return vec![];
            }
            vec![ok(req, json!({"echo": req["method"]}))]
        })
    }

    fn fast_config() -> WorkerConfig {
        WorkerConfig {
            handshake_attempt: Duration::from_millis(20),
            handshake_total: Duration::from_millis(400),
            ..WorkerConfig::default()
        }
    }

    pub(crate) struct Rig {
        pub(crate) worker: DeviceWorker<Fake>,
        pub(crate) shared: Arc<Shared>,
        events: Receiver<Event>,
    }

    /// `make` builds the responder of each newly opened port. Opening a port always clears `broken` (the device was plugged in again).
    fn rig(cfg: WorkerConfig, make: impl Fn(&Arc<Shared>) -> Responder + Send + 'static) -> Rig {
        let shared = Arc::new(Shared::default());
        let (tx, events) = mpsc::channel();
        let emit: Emit = Arc::new(move |e| {
            let _ = tx.send(e);
        });
        let s = shared.clone();
        let worker = DeviceWorker::spawn(
            Box::new(move |name| {
                s.opens.fetch_add(1, Ordering::SeqCst);
                if name == "NOPE" {
                    return Err("cannot open NOPE: no such port".to_string());
                }
                if s.fail_opens.load(Ordering::SeqCst) > 0 {
                    s.fail_opens.fetch_sub(1, Ordering::SeqCst);
                    return Err(format!("cannot open {name}: no such port"));
                }
                s.broken.store(false, Ordering::SeqCst);
                Ok(Fake {
                    shared: s.clone(),
                    responder: make(&s),
                    inbox: VecDeque::new(),
                })
            }),
            emit,
            cfg,
        );
        Rig {
            worker,
            shared,
            events,
        }
    }

    fn next_connection(events: &Receiver<Event>) -> ConnectionEvent {
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let left = deadline.saturating_duration_since(Instant::now());
            match events.recv_timeout(left) {
                Ok(Event::Connection(c)) => return c,
                Ok(_) => continue,
                Err(_) => panic!("no connection event within 5 s"),
            }
        }
    }

    fn next_log(events: &Receiver<Event>) -> LogEvent {
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let left = deadline.saturating_duration_since(Instant::now());
            match events.recv_timeout(left) {
                Ok(Event::Log(l)) => return l,
                Ok(_) => continue,
                Err(_) => panic!("no log event within 5 s"),
            }
        }
    }

    #[test]
    fn connect_sends_lone_newline_then_retries_info() {
        // The device ignores the first two `system.info` requests (it is still starting), then answers.
        let seen = Arc::new(AtomicUsize::new(0));
        let r = rig(fast_config(), move |_| {
            let seen = seen.clone();
            Box::new(move |req| {
                if seen.fetch_add(1, Ordering::SeqCst) < 2 {
                    vec![]
                } else {
                    vec![ok(req, json!({"name": "ir_ac"}))]
                }
            })
        });
        r.worker.connect("COM9").unwrap();
        let c = next_connection(&r.events);
        assert_eq!(
            c,
            ConnectionEvent {
                connected: true,
                port: Some("COM9".into()),
                reason: None,
                kind: Some(DeviceKind::Unknown),
                version: None
            }
        );
        assert_eq!(
            r.shared.methods(),
            vec!["", "system.info", "system.info", "system.info"],
            "newline first, then info until it answers"
        );
    }

    #[test]
    fn connect_gives_up_when_the_device_stays_silent() {
        let r = rig(fast_config(), |_| Box::new(|_| vec![]));
        r.worker.connect("COM9").unwrap();
        let c = next_connection(&r.events);
        assert!(!c.connected);
        assert!(
            c.reason.as_deref().unwrap_or("").contains("handshake_timeout"),
            "{c:?}"
        );
        assert!(
            r.worker.call("ac.get", json!({}), 100).is_err(),
            "no connection after giving up"
        );
    }

    #[test]
    fn connect_failure_is_reported() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("NOPE").unwrap();
        let c = next_connection(&r.events);
        assert!(!c.connected && c.port.is_none());
        assert_eq!(c.reason.as_deref(), Some("cannot open NOPE: no such port"));
    }

    #[test]
    fn read_error_disconnects() {
        let r = rig(fast_config(), |s| answering(s, true));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(
            r.worker.call("system.info", json!({}), 1000).unwrap()["echo"],
            "system.info"
        );

        // `ac.get` unplugs the device while the call waits. A second call is already queued behind it.
        let (t1, w1) = mpsc::channel();
        let (t2, w2) = mpsc::channel();
        let call = |tx| Request::Call {
            method: "ac.get".into(),
            params: json!({}),
            timeout_ms: 5000,
            reply: tx,
        };
        r.worker.sender().send(call(t1)).unwrap();
        r.worker.sender().send(call(t2)).unwrap();
        let e1 = w1
            .recv_timeout(Duration::from_secs(5))
            .expect("the waiting call is answered")
            .unwrap_err();
        let e2 = w2
            .recv_timeout(Duration::from_secs(5))
            .expect("the queued call is answered")
            .unwrap_err();
        assert!(e1.contains("serial_io"), "{e1}");
        assert!(e2.contains("not_connected"), "{e2}");
        let c = next_connection(&r.events);
        assert!(
            !c.connected
                && c.reason
                    .as_deref()
                    .unwrap_or("")
                    .contains("serial_io"),
            "{c:?}"
        );

        // Connecting again brings it back.
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(r.shared.opens.load(Ordering::SeqCst), 2);
        assert_eq!(
            r.worker.call("system.info", json!({}), 1000).unwrap()["echo"],
            "system.info"
        );
    }

    #[test]
    fn idle_read_error_disconnects() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r.shared.broken.store(true, Ordering::SeqCst); // unplugged while nobody is calling
        let c = next_connection(&r.events);
        assert!(!c.connected, "{c:?}");
        assert!(r
            .worker
            .call("ac.get", json!({}), 100)
            .unwrap_err()
            .contains("not_connected"));
    }

    #[test]
    fn log_lines_are_masked() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r.shared
            .inject
            .lock()
            .unwrap()
            .push_back("[MATTER] 3497-011-2332".to_string());
        r.shared
            .inject
            .lock()
            .unwrap()
            .push_back("[MATTER] qr MT:Y.K9042C00KA0648G00".to_string());
        let a = next_log(&r.events);
        let b = next_log(&r.events);
        assert_eq!(a.line, "[MATTER] <code>");
        assert_eq!(b.line, "[MATTER] qr MT:<code>");
        // HH:MM:SS.mmm in local time
        let t = a.time.as_bytes();
        assert!(
            t.len() == 12
                && t[2] == b':'
                && t[5] == b':'
                && t[8] == b'.'
                && a.time.chars().filter(|c| c.is_ascii_digit()).count() == 9,
            "{}",
            a.time
        );
    }

    #[test]
    fn notifications_are_forwarded() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r.shared.inject.lock().unwrap().push_back(
            json!({"method": "ir.captured", "params": {"seq": 1, "us": [9000, 4500]}}).to_string(),
        );
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            match r
                .events
                .recv_timeout(deadline.saturating_duration_since(Instant::now()))
                .expect("a notify event")
            {
                Event::Notify(n) => {
                    assert_eq!(
                        n,
                        NotifyEvent {
                            method: "ir.captured".into(),
                            params: json!({"seq": 1, "us": [9000, 4500]})
                        }
                    );
                    break;
                }
                _ => continue,
            }
        }
    }

    fn failing(req: &Value, message: &str) -> String {
        json!({"id": req["id"], "error": {"code": -32000, "message": message}}).to_string()
    }

    #[test]
    fn no_model_replies_of_the_real_firmware_become_one_token() {
        // model.get: "機種定義がない" (mModelGet); ac.*: "no_model: ..." (requireController).
        let r = rig(fast_config(), |_| {
            Box::new(|req| {
                match req["method"].as_str().unwrap() {
                    "system.info" => vec![ok(req, json!({"echo": "system.info"}))],
                    "model.get" => vec![failing(req, "機種定義がない")],
                    _ => vec![failing(req, "no_model: 機種定義がない（待ち）ので、エアコンの制御は使えない")],
                }
            })
        });
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(r.worker.model_get().unwrap_err(), NO_MODEL);
        assert_eq!(r.worker.ac_get().unwrap_err(), NO_MODEL);
        assert_eq!(r.worker.ac_command("clean".into()).unwrap_err(), NO_MODEL);
        assert_eq!(
            model_error_message(&CallError::Device("書き込みに失敗".into())),
            "書き込みに失敗",
            "other device errors keep their text"
        );
    }

    #[test]
    fn generic_call_rejects_matter_code() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        let before = r.shared.sent.lock().unwrap().len();
        for m in [
            "matter.code",
            " Matter.Code ",
            "ir.raw.begin",
            "ir.raw.chunk",
            "ir.raw.send",
            "model.get",
            "model.begin",
            "model.chunk",
            "model.commit",
            "model.erase",
        ] {
            let e = r.worker.generic_call(m, json!({}), 1000).unwrap_err();
            assert!(e.starts_with("generic_refused: "), "{m}: {e}");
        }
        assert_eq!(
            r.shared.sent.lock().unwrap().len(),
            before,
            "nothing was written to the port"
        );
        // Other methods go through.
        assert_eq!(
            r.worker
                .generic_call("matter.status", json!({}), 1000)
                .unwrap()["echo"],
            "matter.status"
        );
        assert_eq!(r.shared.sent.lock().unwrap().len(), before + 1);
    }

    #[test]
    fn disconnect_closes_and_reports() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r.worker.disconnect();
        assert_eq!(
            next_connection(&r.events),
            ConnectionEvent {
                connected: false,
                port: None,
                reason: None,
                kind: None,
                version: None
            }
        );
        assert!(r.worker.call("ac.get", json!({}), 100).is_err());
    }

    /// A device that stores a model: `commit` answers like the firmware, then the board "reboots" (the next
    /// `after_commit_fail_opens` opens of its port fail).
    fn committing(shared: &Arc<Shared>, after_commit_fail_opens: usize) -> Responder {
        let shared = shared.clone();
        let mut begun = (0u64, 0u64);
        Box::new(move |req| match req["method"].as_str().unwrap() {
            "model.begin" => {
                begun = (
                    req["params"]["size"].as_u64().unwrap(),
                    req["params"]["crc32"].as_u64().unwrap(),
                );
                vec![ok(req, json!({}))]
            }
            "model.commit" => {
                shared
                    .fail_opens
                    .store(after_commit_fail_opens, Ordering::SeqCst);
                vec![ok(
                    req,
                    json!({"saved": true, "size": begun.0, "crc32": begun.1}),
                )]
            }
            m => vec![ok(req, json!({"echo": m}))],
        })
    }

    fn reconnect_config(total_ms: u64) -> WorkerConfig {
        WorkerConfig {
            reconnect_total: Duration::from_millis(total_ms),
            reconnect_pause: Duration::from_millis(10),
            ..fast_config()
        }
    }

    #[test]
    fn reconnect_after_commit() {
        let r = rig(reconnect_config(3000), |s| committing(s, 2));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);

        let reply = r
            .worker
            .put_model(r#"{"model":"acme-x1"}"#.to_string())
            .expect("the model is stored and the port comes back");
        assert_eq!(reply["saved"], true);
        // 1 open to connect, 2 that fail while the board restarts, 1 that works.
        assert_eq!(r.shared.opens.load(Ordering::SeqCst), 4);

        let events: Vec<Event> = r.events.try_iter().collect();
        assert!(
            events.iter().any(|e| matches!(
                e,
                Event::Progress(ProgressEvent { done, total }) if done == total && *total > 0
            )),
            "the last progress event reaches 100 %: {events:?}"
        );
        assert!(events.contains(&Event::Connection(ConnectionEvent {
            connected: true,
            port: Some("COM9".into()),
            reason: None,
            kind: Some(DeviceKind::Unknown),
            version: None
        })));
        assert_eq!(
            r.worker.connection(),
            ConnectionEvent {
                connected: true,
                port: Some("COM9".into()),
                reason: None,
                kind: Some(DeviceKind::Unknown),
                version: None
            }
        );
        assert_eq!(
            r.worker.call("ac.get", json!({}), 1000).unwrap()["echo"],
            "ac.get",
            "the new port answers"
        );
    }

    #[test]
    fn reconnect_gives_up_after_deadline() {
        let r = rig(reconnect_config(300), |s| committing(s, usize::MAX / 2));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);

        let started = Instant::now();
        let err = r
            .worker
            .put_model(r#"{"model":"acme-x1"}"#.to_string())
            .unwrap_err();
        assert_eq!(err, "reconnect_failed");
        let took = started.elapsed();
        assert!(
            took >= Duration::from_millis(300) && took < Duration::from_secs(3),
            "{took:?}"
        );
        let c = next_connection(&r.events);
        assert!(!c.connected && c.port.is_none(), "{c:?}");
        assert!(!r.worker.connection().connected);
        assert!(
            r.worker
                .call("ac.get", json!({}), 100)
                .unwrap_err()
                .contains("not_connected"),
            "a call queued after the failure is answered, not left waiting"
        );
    }

    #[test]
    fn release_hands_the_port_over_and_reopen_comes_back() {
        let r = rig(reconnect_config(3000), |s| answering(s, false));
        assert_eq!(r.worker.release().unwrap(), None, "nothing held");
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);

        assert_eq!(r.worker.release().unwrap().as_deref(), Some("COM9"));
        assert!(!next_connection(&r.events).connected);
        assert!(!r.worker.connection().connected, "the port is closed when release returns");

        // The board restarts after the write: the first two opens fail.
        r.shared.fail_opens.store(2, Ordering::SeqCst);
        r.worker.reopen("COM9", Duration::from_secs(3)).unwrap();
        assert_eq!(r.worker.connection().port.as_deref(), Some("COM9"));
        assert_eq!(r.worker.call("ac.get", json!({}), 1000).unwrap()["echo"], "ac.get");

        r.worker.release().unwrap();
        r.shared.fail_opens.store(usize::MAX / 2, Ordering::SeqCst);
        let started = Instant::now();
        assert_eq!(
            r.worker.reopen("COM9", Duration::from_millis(200)).unwrap_err(),
            "reconnect_failed"
        );
        assert!(started.elapsed() < Duration::from_secs(3), "it gives up at the deadline");
        assert!(!r.worker.connection().connected);
    }

    #[test]
    fn put_model_without_a_connection_fails_at_once() {
        let r = rig(fast_config(), |s| answering(s, false));
        assert!(r.worker.put_model("{}".into()).unwrap_err().contains("not_connected"));
    }

    /// The fixed errors are stable tokens (the screen turns them into its own words), not English sentences.
    #[test]
    fn fixed_errors_are_tokens() {
        let r = rig(fast_config(), |s| answering(s, false));
        // Without a connection.
        assert_eq!(r.worker.call("ac.get", json!({}), 100).unwrap_err(), "not_connected");
        assert_eq!(r.worker.ac_get().unwrap_err(), "not_connected");
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(r.worker.ac_set(json!([1])).unwrap_err(), "needs_object");
        assert_eq!(
            r.worker.generic_call("model.get", json!({}), 100).unwrap_err(),
            "generic_refused: model.get"
        );
        assert_eq!(
            r.worker.device_action("format", true).unwrap_err(),
            "unknown_action: format"
        );
        assert_eq!(r.worker.device_action("reboot", false).unwrap_err(), "confirm_required");
    }

    #[test]
    fn device_action_requires_known_kind() {
        let r = rig(fast_config(), |s| answering(s, false));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        let before = r.shared.sent.lock().unwrap().len();

        for kind in ["", "format", "Reboot", "model.erase", "erase_all "] {
            let e = r.worker.device_action(kind, true).unwrap_err();
            assert!(e.starts_with("unknown_action"), "{kind:?}: {e}");
        }
        // A known kind without the screen's confirmation is refused too.
        for kind in ["reboot", "ac_reset", "decommission", "erase_all"] {
            let e = r.worker.device_action(kind, false).unwrap_err();
            assert!(e == "confirm_required", "{kind}: {e}");
        }
        assert_eq!(
            r.shared.sent.lock().unwrap().len(),
            before,
            "nothing was written to the port"
        );

        let want = [
            ("reboot", "system.reboot"),
            ("ac_reset", "ac.reset"),
            ("decommission", "matter.decommission"),
            ("erase_all", "device.erase_all"),
        ];
        for (kind, method) in want {
            r.worker.device_action(kind, true).unwrap();
            let last = r.shared.sent.lock().unwrap().last().cloned().unwrap();
            let v: Value = serde_json::from_str(&last).unwrap();
            assert_eq!(v["method"], method);
            assert_eq!(v["params"]["confirm"], true, "{method}");
        }
    }

    #[test]
    fn connection_state_follows_the_events() {
        let r = rig(fast_config(), |s| answering(s, false));
        assert!(!r.worker.connection().connected);
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(r.worker.connection().port.as_deref(), Some("COM9"));
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert!(!r.worker.connection().connected);
    }

    /// A device that captures: `ir.capture.start` first ends a running capture (as the firmware does, with its
    /// own `ir.capture.ended`), then answers; `ir.capture.stop` answers `{active: false}`.
    fn capturing(_: &Arc<Shared>) -> Responder {
        let mut active = false;
        Box::new(move |req| match req["method"].as_str().unwrap() {
            "ir.capture.start" => {
                let mut out = Vec::new();
                if active {
                    out.push(
                        json!({"method": "ir.capture.ended", "params": {"reason": "stopped"}})
                            .to_string(),
                    );
                }
                active = true;
                out.push(ok(req, json!({"active": true})));
                out
            }
            "ir.capture.stop" => {
                active = false;
                vec![ok(req, json!({"active": false, "count": 0}))]
            }
            m => vec![ok(req, json!({"echo": m}))],
        })
    }

    pub(crate) fn connected_rig(make: impl Fn(&Arc<Shared>) -> Responder + Send + 'static) -> Rig {
        let r = rig(reconnect_config(3000), make);
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r
    }

    fn stops(shared: &Shared) -> usize {
        shared
            .methods()
            .iter()
            .filter(|m| *m == "ir.capture.stop")
            .count()
    }

    #[test]
    fn capture_is_stopped_on_disconnect() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert_eq!(stops(&r.shared), 1, "{:?}", r.shared.methods());
        // Once stopped, a second disconnect sends nothing more.
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert_eq!(stops(&r.shared), 1);
    }

    #[test]
    fn capture_is_stopped_on_release() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        assert_eq!(r.worker.release().unwrap().as_deref(), Some("COM9"));
        assert_eq!(stops(&r.shared), 1, "stopped before the port is handed over");
        let methods = r.shared.methods();
        assert_eq!(methods.last().map(String::as_str), Some("ir.capture.stop"));
    }

    #[test]
    fn capture_is_stopped_when_the_worker_is_dropped() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        let shared = r.shared.clone();
        drop(r);
        assert!(shared.wait_for("ir.capture.stop"), "{:?}", shared.methods());
    }

    #[test]
    fn shutdown_stops_the_capture_and_closes() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        r.worker.shutdown(Duration::from_secs(2));
        assert_eq!(stops(&r.shared), 1);
        assert!(!r.worker.connection().connected);
    }

    #[test]
    fn a_stopped_capture_is_not_stopped_again() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        r.worker.capture_stop().unwrap();
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert_eq!(stops(&r.shared), 1, "only the screen's own stop");
    }

    #[test]
    fn a_renewal_after_the_stop_does_not_start_the_capture_again() {
        let starts = |r: &Rig| r.shared.methods().iter().filter(|m| *m == "ir.capture.start").count();
        let r = connected_rig(capturing);
        // Never started: nothing to renew.
        assert_eq!(r.worker.capture_renew(120).unwrap(), json!({"renewed": false}));
        assert_eq!(starts(&r), 0);
        r.worker.capture_start(120).unwrap();
        r.worker.capture_stop().unwrap();
        // The screen's timer fires once more after the stop.
        assert_eq!(r.worker.capture_renew(120).unwrap(), json!({"renewed": false}));
        assert_eq!(starts(&r), 1, "only the screen's own start");
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert_eq!(stops(&r.shared), 1, "no capture was left running to stop");
    }

    fn ended_events(events: &Receiver<Event>) -> usize {
        // Give the worker's idle reads a moment to pass on anything left.
        thread::sleep(Duration::from_millis(100));
        events
            .try_iter()
            .filter(|e| matches!(e, Event::Notify(n) if n.method == "ir.capture.ended"))
            .count()
    }

    #[test]
    fn renewing_the_capture_hides_the_end_of_the_old_one() {
        let r = connected_rig(capturing);
        r.worker.capture_start(120).unwrap();
        r.worker.capture_renew(120).unwrap();
        assert_eq!(ended_events(&r.events), 0, "the renewal is not an end");
        assert_eq!(
            r.shared
                .methods()
                .iter()
                .filter(|m| *m == "ir.capture.start")
                .count(),
            2
        );
        // A start that is not a renewal reports the end of the old capture as before, and so does the device
        // when it ends the capture by itself after the renewal.
        r.worker.capture_start(120).unwrap();
        assert_eq!(ended_events(&r.events), 1);
        r.shared.inject.lock().unwrap().push_back(
            json!({"method": "ir.capture.ended", "params": {"reason": "timeout"}}).to_string(),
        );
        assert_eq!(ended_events(&r.events), 1);
        // The renewed capture is still stopped on disconnect.
        r.worker.disconnect();
        assert!(!next_connection(&r.events).connected);
        assert_eq!(stops(&r.shared), 1);
    }

    #[test]
    fn io_error_in_a_job_closes_the_connection() {
        let r = connected_rig(|s| answering(s, true));
        let e = r.worker.ac_get().unwrap_err();
        assert!(e.starts_with("serial_io: "), "{e}");
        let c = next_connection(&r.events);
        assert!(!c.connected, "{c:?}");
        assert!(c.reason.as_deref().unwrap_or("").starts_with("serial_io"), "{c:?}");
        assert!(!r.worker.connection().connected);
        assert_eq!(r.worker.ac_get().unwrap_err(), "not_connected");
        // A device that answers with an error is still there.
        let r = connected_rig(|_| {
            Box::new(|req| match req["method"].as_str().unwrap() {
                "system.info" => vec![ok(req, json!({}))],
                _ => vec![failing(req, "nope")],
            })
        });
        assert_eq!(r.worker.ac_get().unwrap_err(), "nope");
        assert!(r.worker.connection().connected);
    }

    #[test]
    fn errors_made_here_are_masked() {
        assert_eq!(
            DeviceAction::parse("x 3497-011-2332 MT:Y.K9042C00KA0648G00").unwrap_err(),
            "unknown_action: x <code> MT:<code>"
        );
        let r = connected_rig(|s| answering(s, false));
        *r.shared.io_message.lock().unwrap() = "gone 34970112332 MT:Y.K9042C00KA0648G00".to_string();
        r.shared.broken.store(true, Ordering::SeqCst); // unplugged while idle
        let c = next_connection(&r.events);
        assert_eq!(c.reason.as_deref(), Some("serial_io: gone <code> MT:<code>"));
    }

    /// A device whose actions answer like the firmware: reboot, decommission and erase_all say `rebooting`
    /// and the board restarts (the next `restart_fail_opens` opens fail); ac.reset does not restart.
    fn restarting(shared: &Arc<Shared>, restart_fail_opens: usize) -> Responder {
        let shared = shared.clone();
        Box::new(move |req| match req["method"].as_str().unwrap() {
            "system.reboot" | "matter.decommission" | "device.erase_all" => {
                shared.fail_opens.store(restart_fail_opens, Ordering::SeqCst);
                vec![ok(req, json!({"rebooting": true}))]
            }
            "ac.reset" => vec![ok(req, json!({"reset": true}))],
            m => vec![ok(req, json!({"echo": m}))],
        })
    }

    /// A device that answers `system.info` with `info` and everything else with an echo; `reboot` makes it restart.
    fn with_info(info: Value) -> impl Fn(&Arc<Shared>) -> Responder + Send + 'static {
        move |s| {
            let info = info.clone();
            let shared = s.clone();
            Box::new(move |req| match req["method"].as_str().unwrap() {
                "system.info" => vec![ok(req, info.clone())],
                "system.reboot" => {
                    shared.fail_opens.store(1, Ordering::SeqCst);
                    vec![ok(req, json!({"rebooting": true}))]
                }
                m => vec![ok(req, json!({"echo": m}))],
            })
        }
    }

    #[test]
    fn kind_from_info_names() {
        assert_eq!(DeviceKind::from_info(&json!({"name": IR_AC_NAME})), DeviceKind::IrAc);
        assert_eq!(
            DeviceKind::from_info(&json!({"name": "m5nanoc6-ac-remote", "version": "0.0.16-c5"})),
            DeviceKind::Unknown,
            "the old board is not a board the app knows"
        );
    }

    #[test]
    fn unknown_name_is_unknown() {
        assert_eq!(DeviceKind::from_info(&json!({})), DeviceKind::Unknown);
        assert_eq!(DeviceKind::from_info(&json!({"name": "other"})), DeviceKind::Unknown);
        assert_eq!(DeviceKind::from_info(&json!({"name": 5})), DeviceKind::Unknown);
    }

    #[test]
    fn kind_serializes_as_snake_case() {
        assert_eq!(serde_json::to_value(DeviceKind::IrAc).unwrap(), json!("ir_ac"));
        assert_eq!(serde_json::to_value(DeviceKind::Unknown).unwrap(), json!("unknown"));
    }

    #[test]
    fn connect_reports_kind() {
        let r = rig(
            fast_config(),
            with_info(json!({"name": IR_AC_NAME, "version": "0.2.0-dev"})),
        );
        r.worker.connect("COM9").unwrap();
        let c = next_connection(&r.events);
        assert!(c.connected);
        assert_eq!(c.kind, Some(DeviceKind::IrAc));
        assert_eq!(c.version.as_deref(), Some("0.2.0-dev"));
        assert_eq!(r.worker.kind(), Some(DeviceKind::IrAc));
        assert_eq!(r.worker.connection().version.as_deref(), Some("0.2.0-dev"));
    }

    #[test]
    fn reopen_redetects_kind() {
        // The board answers as the new firmware first; after the restart another firmware answers.
        let opened = Arc::new(AtomicUsize::new(0));
        let r = rig(fast_config(), move |s| {
            let name = if opened.fetch_add(1, Ordering::SeqCst) == 0 { IR_AC_NAME } else { "other" };
            with_info(json!({"name": name, "version": "1.2.3"}))(s)
        });
        r.worker.connect("COM9").unwrap();
        assert_eq!(next_connection(&r.events).kind, Some(DeviceKind::IrAc));
        let reply = r.worker.device_action("reboot", true).unwrap();
        assert_eq!(reply["rebooting"], true);
        assert_eq!(r.worker.kind(), Some(DeviceKind::Unknown));
        assert_eq!(r.worker.connection().version.as_deref(), Some("1.2.3"));
    }

    #[test]
    fn disconnect_clears_kind() {
        let r = rig(fast_config(), with_info(json!({"name": IR_AC_NAME})));
        r.worker.connect("COM9").unwrap();
        assert_eq!(next_connection(&r.events).kind, Some(DeviceKind::IrAc));
        r.worker.disconnect();
        let c = next_connection(&r.events);
        assert_eq!((c.kind, c.version), (None, None));
        assert_eq!(r.worker.kind(), None);
    }

    #[test]
    fn actions_that_restart_the_board_reconnect() {
        let r = connected_rig(|s| restarting(s, 2));
        for kind in ["reboot", "decommission", "erase_all"] {
            let before = r.shared.opens.load(Ordering::SeqCst);
            let reply = r.worker.device_action(kind, true).unwrap();
            assert_eq!(reply["rebooting"], true, "{kind}");
            assert_eq!(r.shared.opens.load(Ordering::SeqCst), before + 3, "{kind}: 2 failed opens, then 1");
            let events: Vec<Event> = r.events.try_iter().collect();
            assert!(
                !events.iter().any(|e| matches!(e, Event::Connection(c) if !c.connected)),
                "{kind}: the bar never shows the link as lost: {events:?}"
            );
            assert!(events.contains(&Event::Connection(ConnectionEvent {
                connected: true,
                port: Some("COM9".into()),
                reason: None,
                kind: Some(DeviceKind::Unknown),
                version: None
            })));
            assert_eq!(r.worker.call("ac.get", json!({}), 1000).unwrap()["echo"], "ac.get");
        }
        let before = r.shared.opens.load(Ordering::SeqCst);
        r.worker.device_action("ac_reset", true).unwrap();
        assert_eq!(r.shared.opens.load(Ordering::SeqCst), before, "ac_reset does not restart");
    }

    #[test]
    fn an_action_whose_board_does_not_return_gives_up() {
        let r = rig(reconnect_config(300), |s| restarting(s, usize::MAX / 2));
        r.worker.connect("COM9").unwrap();
        assert!(next_connection(&r.events).connected);
        assert_eq!(r.worker.device_action("reboot", true).unwrap_err(), "reconnect_failed");
        let c = next_connection(&r.events);
        assert_eq!(c.reason.as_deref(), Some("reconnect_failed"));
        assert!(!r.worker.connection().connected);
    }

    // ---- the generic call, the room call ------------------------------------------------------------------------

    /// Fake pairing codes only (never a real one).
    pub(crate) const FAKE_MANUAL: &str = "12345678901";

    fn assert_no_code(text: &str) {
        assert!(!text.contains(FAKE_MANUAL) && !text.contains("ABC.123"), "a pairing code got out: {text}");
    }

    /// The firmware compares the method with `strcmp`, so "matter.code\0..." is `matter.code` to it. A name with a
    /// character other than `[A-Za-z0-9._]` is refused before anything is written, on every board.
    #[test]
    fn generic_refuses_odd_characters() {
        let new_board = connected_rig(|s| answering(s, false));
        for r in [&new_board] {
            let before = r.shared.sent.lock().unwrap().len();
            for m in ["matter.status\u{0}", "room.commission\u{0}x", "matter .status", "matter.code\u{0}", "model.get\u{0}"] {
                let e = r.worker.generic_call(m, json!({}), 1000).unwrap_err();
                assert!(e.starts_with("generic_refused: "), "{m:?}: {e}");
            }
            assert_eq!(r.shared.sent.lock().unwrap().len(), before, "nothing was written to the port");
        }
        // Without a connection too.
        let r = rig(fast_config(), |s| answering(s, false));
        let e = r.worker.generic_call("matter.status\u{0}", json!({}), 100).unwrap_err();
        assert!(e.starts_with("generic_refused: "), "{e}");
        // Plain names (any case, digits, `_`) still go through.
        assert_eq!(new_board.worker.generic_call("System.Info", json!({}), 1000).unwrap()["echo"], "System.Info");
        assert_eq!(new_board.worker.generic_call("ir.capture_2", json!({}), 1000).unwrap()["echo"], "ir.capture_2");
    }

    #[test]
    fn ir_ac_paths_unchanged() {
        let r = connected_rig(with_info(json!({"name": IR_AC_NAME})));
        assert_eq!(r.worker.kind(), Some(DeviceKind::IrAc));
        assert_eq!(r.worker.matter_status().unwrap(), json!({"echo": "matter.status"}));
        assert!(r.worker.matter_code().is_err(), "the echo is not a code");
        assert_eq!(r.shared.methods().last().map(String::as_str), Some("matter.code"));
        assert_eq!(r.worker.generic_call("matter.status", json!({}), 1000).unwrap()["echo"], "matter.status");
        r.worker.device_action("ac_reset", true).unwrap();
        assert_eq!(r.shared.methods().last().map(String::as_str), Some("ac.reset"));
        r.worker.device_action("erase_all", true).unwrap();
        assert_eq!(r.shared.methods().last().map(String::as_str), Some("device.erase_all"));
    }

    #[test]
    fn generic_refuses_room_commission() {
        let new_board = connected_rig(|s| answering(s, false));
        for r in [&new_board] {
            let before = r.shared.sent.lock().unwrap().len();
            for m in ["room.commission", "ROOM.COMMISSION ", "room.pase", " Room.Pase"] {
                let e = r.worker.generic_call(m, json!({"code": FAKE_MANUAL}), 1000).unwrap_err();
                assert!(e.starts_with("generic_refused: "), "{m}: {e}");
                assert_no_code(&e);
            }
            assert_eq!(r.shared.sent.lock().unwrap().len(), before, "nothing was written to the port");
        }
    }

    const FAKE_THERMO: &str = "123456789012345678901";

    /// A board that answers `system.info` as the new firmware and replies to every other call with `reply(method)`:
    /// `Ok(result)` or `Err(device error text)`.
    fn ir_ac_replying(
        reply: impl Fn(&str) -> Result<Value, String> + Clone + Send + 'static,
    ) -> impl Fn(&Arc<Shared>) -> Responder + Send + 'static {
        move |_| {
            let reply = reply.clone();
            Box::new(move |req| {
                let m = req["method"].as_str().unwrap();
                if m == "system.info" {
                    return vec![ok(req, json!({"name": IR_AC_NAME}))];
                }
                match reply(m) {
                    Ok(v) => vec![ok(req, v)],
                    Err(text) => vec![failing(req, &text)],
                }
            })
        }
    }

    fn last_params(shared: &Shared, method: &str) -> Value {
        shared
            .sent
            .lock()
            .unwrap()
            .iter()
            .filter(|l| !l.is_empty())
            .map(|l| serde_json::from_str::<Value>(l).unwrap())
            .filter(|v| v["method"] == method)
            .last()
            .map(|v| v["params"].clone())
            .expect("the method was sent")
    }

    #[test]
    fn room_goes_to_new_board() {
        let r = connected_rig(with_info(json!({"name": IR_AC_NAME})));
        assert_eq!(r.worker.room(RoomCall::Get).unwrap()["echo"], "room.get");
        assert_eq!(r.shared.methods().last().map(String::as_str), Some("room.get"));
        r.worker.room(RoomCall::Set { celsius: 23.5 }).unwrap();
        assert_eq!(last_params(&r.shared, "room.set"), json!({"celsius": 23.5}));
        r.worker.room(RoomCall::Commission { code: format!("{}-{} {}", "1234", "5678", "901"), index: 2 }).unwrap();
        assert_eq!(last_params(&r.shared, "room.commission"), json!({"code": FAKE_MANUAL, "index": 2}));
    }

    #[test]
    fn room_unknown_board_refused() {
        let r = connected_rig(with_info(json!({"name": "other"})));
        let before = r.shared.sent.lock().unwrap().len();
        for call in [
            RoomCall::Get,
            RoomCall::Set { celsius: 20.0 },
            RoomCall::Forget,
            RoomCall::Commission { code: FAKE_THERMO.into(), index: 0 },
        ] {
            assert_eq!(r.worker.room(call).unwrap_err(), "room_unsupported");
        }
        assert_eq!(r.shared.sent.lock().unwrap().len(), before, "nothing was written to the port");
    }

    #[test]
    fn room_without_a_board_is_not_connected() {
        let r = rig(fast_config(), with_info(json!({"name": IR_AC_NAME})));
        assert_eq!(r.worker.room(RoomCall::Get).unwrap_err(), "not_connected");
        assert_eq!(r.worker.room(RoomCall::Forget).unwrap_err(), "not_connected");
        // A bad value is still refused before anything else.
        assert_eq!(r.worker.room(RoomCall::Set { celsius: 99.0 }).unwrap_err(), "bad_value");
    }

    #[test]
    fn room_no_matter_is_token() {
        let r = connected_rig(ir_ac_replying(|_| Err("no_matter: Matter is not set up".to_string())));
        assert_eq!(r.worker.room(RoomCall::Discover { seconds: 20 }).unwrap_err(), "NO_MATTER");
    }

    #[test]
    fn room_registered_is_token() {
        let r = connected_rig(ir_ac_replying(|_| Err("registered: a thermometer is already registered".to_string())));
        assert_eq!(r.worker.room(RoomCall::Commission { code: FAKE_THERMO.into(), index: 0 }).unwrap_err(), "room_registered");
    }

    #[test]
    fn room_busy_is_token() {
        let r = connected_rig(ir_ac_replying(|_| Err("busy: commissioning is in progress".to_string())));
        assert_eq!(r.worker.room(RoomCall::Forget).unwrap_err(), "room_busy");
    }

    #[test]
    fn room_forget_sends_confirm() {
        let r = connected_rig(ir_ac_replying(|_| Ok(json!({"forgotten": true, "rebooting": true}))));
        assert_eq!(r.worker.room(RoomCall::Forget).unwrap()["forgotten"], true);
        assert_eq!(r.shared.methods().iter().filter(|m| *m == "room.forget").count(), 1);
        assert_eq!(last_params(&r.shared, "room.forget"), json!({"confirm": true}));
    }

    #[test]
    fn room_other_errors_stay_masked() {
        let r = connected_rig(ir_ac_replying(|_| Err(format!("forget_failed: code {FAKE_THERMO} is wrong"))));
        let e = r.worker.room(RoomCall::Forget).unwrap_err();
        assert!(e.starts_with("forget_failed") && !e.contains(FAKE_THERMO), "{e}");
    }

    /// The device's error text from room.commission may hold a code-like string: it comes back masked.
    #[test]
    fn commission_error_is_masked() {
        let r = connected_rig(ir_ac_replying(|_| Err(format!("code {FAKE_THERMO} is wrong"))));
        let e = r.worker.room(RoomCall::Commission { code: FAKE_THERMO.into(), index: 0 }).unwrap_err();
        assert!(e.contains("<code>") && !e.contains(FAKE_THERMO), "{e}");
    }

    #[test]
    fn room_set_out_of_range_has_no_request() {
        for c in [-20.1, 60.1, f64::NAN, f64::INFINITY] {
            assert_eq!(RoomCall::Set { celsius: c }.to_request().unwrap_err(), "bad_value");
        }
        assert!(RoomCall::Set { celsius: -20.0 }.to_request().is_ok());
        assert!(RoomCall::Set { celsius: 60.0 }.to_request().is_ok());
    }

    #[test]
    fn room_commission_normalizes_code() {
        let (method, params) = RoomCall::Commission { code: format!("{}-{} {}", "1234", "5678", "901"), index: 2 }.to_request().unwrap();
        assert_eq!((method, params), ("room.commission", json!({"code": FAKE_MANUAL, "index": 2})));
        let (_, params) = RoomCall::Commission { code: FAKE_THERMO.into(), index: 0 }.to_request().unwrap();
        assert_eq!(params["code"], FAKE_THERMO);
    }

    #[test]
    fn room_commission_bad_code() {
        let twelve = format!("{}{}", "12345678", "9012");
        for code in [twelve.as_str(), "1234567890", "", "1234567890a", "MT:ABC.123"] {
            let e = RoomCall::Commission { code: code.into(), index: 0 }.to_request().unwrap_err();
            assert_eq!(e, "bad_code", "{code}");
        }
    }

    #[test]
    fn room_call_debug_hides_code() {
        let text = format!("{:?}", RoomCall::Commission { code: FAKE_THERMO.into(), index: 1 });
        assert!(!text.contains(FAKE_THERMO) && !text.contains("12345"), "{text}");
    }

    #[test]
    fn room_call_deserializes_from_the_screen() {
        let c: RoomCall = serde_json::from_value(json!({"kind": "commission_status"})).unwrap();
        assert_eq!(c, RoomCall::CommissionStatus);
        let c: RoomCall = serde_json::from_value(json!({"kind": "discover", "seconds": 20})).unwrap();
        assert_eq!(c, RoomCall::Discover { seconds: 20 });
    }

    #[test]
    fn discover_seconds_clamped() {
        let (_, params) = RoomCall::Discover { seconds: 500 }.to_request().unwrap();
        assert_eq!(params, json!({"seconds": 120}));
        let (_, params) = RoomCall::Discover { seconds: 1 }.to_request().unwrap();
        assert_eq!(params, json!({"seconds": 5}));
    }
}
