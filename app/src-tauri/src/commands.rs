//! The Tauri commands the screens call. The device itself is only reached through `DeviceWorker`, except by
//! `flash_firmware`, which takes the port from the worker first and gives it back afterwards.
use crate::authoring::{self, Analysis, CaptureBuffer, GuideSetup, GuideStep, Trimmed, Work};
use crate::flash::{self, FlashMode, FlashProgress};
use crate::models::{self, CheckView, ModelEntry};
use crate::settings::{self, Settings};
use crate::worker::{ConnectionEvent, DeviceWorker, Event, RoomCall};
use irdef_lib::analyze::{DraftMeta, FieldSuggestion, SettingValue};
use irdef_lib::device::PairingCode;
use irdef_lib::ffi::Model;
use irdef_lib::mask::mask_codes;
use irdef_lib::schema::{model_schema, ModelSchema};
use serde::Serialize;
use serde_json::Value;
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tauri::{AppHandle, Emitter, Manager, State};
use tauri_plugin_dialog::DialogExt;

pub struct AppState {
    pub worker: DeviceWorker,
    pub settings_dir: PathBuf,
    /// The `models/` folder that ships with the app, when it can be found.
    pub bundled_models: Option<PathBuf>,
    /// The `firmware/` folder that ships with the app, when it holds a manifest.
    pub bundled_firmware: Option<PathBuf>,
    /// The signals received while capturing, for `work_add_capture`.
    pub captured: CaptureBuffer,
    /// Held while a work file is read, changed and written, so that two commands never interleave on one file.
    pub work_lock: Arc<Mutex<()>>,
}

/// Runs a blocking job (one that waits for the device) on Tauri's blocking thread pool, so that it holds up
/// neither the main thread nor a thread of the async runtime. (A plain sync command runs on the main thread.)
async fn blocking<R: Send + 'static>(
    job: impl FnOnce() -> Result<R, String> + Send + 'static,
) -> Result<R, String> {
    tauri::async_runtime::spawn_blocking(job)
        .await
        .map_err(|e| e.to_string())?
}

/// Turns a worker event into the matching `device://...` event of the window.
pub fn emit_event(app: &AppHandle, event: Event) {
    let _ = match event {
        Event::Log(e) => app.emit("device://log", e),
        Event::Connection(e) => app.emit("device://connection", e),
        Event::Notify(e) => app.emit("device://notify", e),
        Event::Progress(e) => app.emit("device://progress", e),
    };
}

/// Port names, USB serial ports first.
#[tauri::command]
pub fn list_ports() -> Result<Vec<String>, String> {
    let mut ports = serialport::available_ports().map_err(|e| e.to_string())?;
    ports.sort_by_key(|p| {
        (
            !matches!(p.port_type, serialport::SerialPortType::UsbPort(_)),
            p.port_name.clone(),
        )
    });
    Ok(ports.into_iter().map(|p| p.port_name).collect())
}

/// Queues the connection; the outcome comes as a `device://connection` event.
#[tauri::command]
pub fn connect(state: State<'_, AppState>, port: String) -> Result<(), String> {
    state.worker.connect(&port)
}

#[tauri::command]
pub fn disconnect(state: State<'_, AppState>) {
    state.worker.disconnect();
}

/// A call to the device. `matter.code`, `ir.raw.*` and `model.*` are refused (they have their own commands).
/// It waits for the reply, so it runs on the blocking pool.
#[tauri::command]
pub async fn rpc_call(
    state: State<'_, AppState>,
    method: String,
    params: Value,
    timeout_ms: u64,
) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.generic_call(&method, params, timeout_ms)).await
}

/// A thermometer / room-temperature call (a board with the new firmware, `IrAc`, gets the call; an unknown board
/// is refused with `Err("room_unsupported")`). The thermometer's
/// pairing code goes to the board and nowhere else.
#[tauri::command]
pub async fn room_call(state: State<'_, AppState>, call: RoomCall) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.room(call)).await
}

/// The connection as it is now, for a page that loads while the worker already holds a port.
#[tauri::command]
pub fn connection_state(state: State<'_, AppState>) -> ConnectionEvent {
    state.worker.connection()
}

#[tauri::command]
pub fn get_settings(state: State<'_, AppState>) -> Result<Settings, String> {
    settings::load(&state.settings_dir)
}

#[tauri::command]
pub fn set_settings(state: State<'_, AppState>, settings: Settings) -> Result<(), String> {
    settings::save(&state.settings_dir, &settings)
}

/// Opens a save dialog and writes the log lines (masked again here) to the chosen file.
/// Returns the path, or `None` when the dialog was cancelled. The page never gets to choose the path.
#[tauri::command(async)]
pub fn save_log(app: AppHandle, lines: Vec<String>) -> Result<Option<String>, String> {
    let Some(chosen) = app
        .dialog()
        .file()
        .set_file_name("ir-ac-remote-log.txt")
        .add_filter("Text", &["txt", "log"])
        .blocking_save_file()
    else {
        return Ok(None);
    };
    let path = chosen.into_path().map_err(|e| e.to_string())?;
    let mut text = lines
        .iter()
        .map(|l| mask_codes(l))
        .collect::<Vec<_>>()
        .join("\n");
    text.push('\n');
    std::fs::write(&path, text).map_err(|e| format!("cannot write {}: {e}", path.display()))?;
    Ok(Some(path.display().to_string()))
}

/// Where the settings live: the app data folder Tauri chooses for this app.
pub fn settings_dir(app: &AppHandle) -> Result<PathBuf, String> {
    app.path().app_data_dir().map_err(|e| e.to_string())
}

/// Where the models that ship with the app are: the resource folder `models/`; in a debug build the repository's
/// own `models/` when the resource copy is not there (`tauri dev`).
pub fn bundled_models_dir(app: &AppHandle) -> Option<PathBuf> {
    let resources = app.path().resource_dir().ok().map(|d| d.join("models"));
    let in_repo = cfg!(debug_assertions)
        .then(|| Path::new(env!("CARGO_MANIFEST_DIR")).join("../../models"));
    resources.into_iter().chain(in_repo).find(|p| p.is_dir())
}

/// Opens a folder dialog. Returns the folder, or `None` when it was cancelled.
#[tauri::command(async)]
pub fn pick_folder(app: AppHandle) -> Result<Option<String>, String> {
    let Some(chosen) = app.dialog().file().blocking_pick_folder() else {
        return Ok(None);
    };
    let path = chosen.into_path().map_err(|e| e.to_string())?;
    Ok(Some(path.display().to_string()))
}

/// The bundled models and those under the user's folders.
#[tauri::command]
pub async fn list_models(state: State<'_, AppState>) -> Result<Vec<ModelEntry>, String> {
    let dir = state.settings_dir.clone();
    let bundled = state.bundled_models.clone();
    blocking(move || {
        let s = settings::load(&dir)?;
        Ok(models::list_models(bundled.as_deref(), &s.model_folders))
    })
    .await
}

#[tauri::command]
pub fn add_model_folder(state: State<'_, AppState>, path: String) -> Result<(), String> {
    let mut s = settings::load(&state.settings_dir)?;
    models::add_folder(&mut s, Path::new(&path))?;
    settings::save(&state.settings_dir, &s)
}

#[tauri::command]
pub fn remove_model_folder(state: State<'_, AppState>, path: String) -> Result<(), String> {
    let mut s = settings::load(&state.settings_dir)?;
    models::remove_folder(&mut s, Path::new(&path));
    settings::save(&state.settings_dir, &s)
}

/// Sends the model folder's definition to the device, then waits (up to 15 s) for the board to restart and
/// answer on the same port. Progress comes as `device://progress`; `Err("reconnect_failed")` when it does not return.
#[tauri::command]
pub async fn send_model(state: State<'_, AppState>, path: String) -> Result<(), String> {
    let worker = state.worker.clone();
    blocking(move || {
        let text = models::model_json_text(Path::new(&path))?;
        // Check it with the core first, so that a broken definition never reaches the device.
        Model::load(&text).map_err(|e| mask_codes(&format!("invalid_definition: {e}")))?;
        worker.put_model(text).map(|_| ())
    })
    .await
}

/// What the screen gets for the pairing code. No `Debug`: nothing should print it.
#[derive(Serialize)]
pub struct PairingView {
    pub manual: String,
    pub qr_svg: String,
}

/// The QR string as an SVG image next to the manual code. Errors never carry the code.
pub fn pairing_view(code: &PairingCode) -> Result<PairingView, String> {
    let qr = qrcode::QrCode::new(code.qr.as_bytes())
        .map_err(|_| "qr_failed".to_string())?;
    let qr_svg = qr
        .render::<qrcode::render::svg::Color>()
        .min_dimensions(220, 220)
        .quiet_zone(true)
        .build();
    Ok(PairingView {
        manual: code.manual.clone(),
        qr_svg,
    })
}

/// The pairing code. It goes to the page and nowhere else: not to a log, not to an event, not to a file.
#[tauri::command]
pub async fn pairing_code(state: State<'_, AppState>) -> Result<PairingView, String> {
    let worker = state.worker.clone();
    blocking(move || pairing_view(&worker.matter_code()?)).await
}

#[tauri::command]
pub async fn matter_status(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.matter_status()).await
}

/// `kind` is "reboot", "ac_reset", "decommission" or "erase_all"; `confirm` is true only after the screen's
/// own confirmation.
#[tauri::command]
pub async fn device_action(
    state: State<'_, AppState>,
    kind: String,
    confirm: bool,
) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.device_action(&kind, confirm)).await
}

/// Checks one model folder (definition, captures, expect).
#[tauri::command]
pub async fn check_folder(path: String) -> Result<CheckView, String> {
    blocking(move || Ok(models::check_folder_view(Path::new(&path)))).await
}

/// Checks every bundled model.
#[tauri::command]
pub async fn check_all(state: State<'_, AppState>) -> Result<Vec<CheckView>, String> {
    let bundled = state.bundled_models.clone();
    blocking(move || {
        Ok(models::list_models(bundled.as_deref(), &[])
            .iter()
            .map(|e| models::check_folder_view(Path::new(&e.path)))
            .collect())
    })
    .await
}

/// The fields and commands of the model stored on the device, for the control screen. `Err` (a message, not a
/// crash) when the device holds no model or cannot be read.
#[tauri::command]
pub async fn control_schema(state: State<'_, AppState>) -> Result<ModelSchema, String> {
    let worker = state.worker.clone();
    blocking(move || {
        let text = worker.model_get()?;
        let json: Value = serde_json::from_str(&text).map_err(|e| mask_codes(&format!("stored_not_json: {e}")))?;
        model_schema(&json)
    })
    .await
}

/// `ac.get`: `{state, stats}`.
#[tauri::command]
pub async fn ac_get(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.ac_get()).await
}

/// `ac.set` with the fields the user changed.
#[tauri::command]
pub async fn ac_set(state: State<'_, AppState>, change: Value) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.ac_set(change)).await
}

/// `ac.send`: the current state again.
#[tauri::command]
pub async fn ac_send(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.ac_send()).await
}

/// `ac.command`: a one-shot command of the model, by name.
#[tauri::command]
pub async fn ac_command(state: State<'_, AppState>, name: String) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.ac_command(name)).await
}

/// Where the firmware that ships with the app is: the resource folder `firmware/`; in a debug build the crate's own
/// `firmware/` (filled by `tools/bundle_firmware.ps1`) when the resource copy has no manifest (`tauri dev`).
pub fn bundled_firmware_dir(app: &AppHandle) -> Option<PathBuf> {
    let resources = app.path().resource_dir().ok().map(|d| d.join("firmware"));
    let in_crate =
        cfg!(debug_assertions).then(|| Path::new(env!("CARGO_MANIFEST_DIR")).join("firmware"));
    resources
        .into_iter()
        .chain(in_crate)
        .find(|p| p.join(flash::MANIFEST).is_file())
}

#[derive(Serialize)]
pub struct FirmwareInfo {
    pub version: String,
}

const NO_FIRMWARE: &str = "firmware_failed: no_firmware";

/// The version of the bundled firmware. `Err` when the app has none, or its files are incomplete.
#[tauri::command]
pub async fn bundled_firmware(state: State<'_, AppState>) -> Result<FirmwareInfo, String> {
    let dir = state.bundled_firmware.clone();
    blocking(move || {
        let dir = dir.ok_or_else(|| NO_FIRMWARE.to_string())?;
        let m = flash::load_bundle(&dir).map_err(|e| format!("firmware_failed: {e}"))?;
        Ok(FirmwareInfo { version: m.version })
    })
    .await
}

/// How long to wait for the board to answer again after it was written and reset. A board that was erased
/// starts from nothing, so this is longer than the wait after a model is stored. The wait goes with the token
/// `not_verified: 30` so that the screen names the same number.
const FLASH_RECONNECT: Duration = Duration::from_secs(30);
/// The wait after a write that failed: the firmware that ran before may still run (when it failed before anything was written).
const FLASH_RECONNECT_AFTER_ERROR: Duration = Duration::from_secs(5);

/// The error of the check after a write that went through: a board that did not answer is "written but not
/// verified" (`not_verified: <seconds>`), not a failed write.
fn not_verified(e: String) -> String {
    if e == "reconnect_failed" {
        format!("not_verified: {}", FLASH_RECONNECT.as_secs())
    } else {
        e
    }
}

/// True while a write runs, so that a second one is refused instead of fighting over the port.
static FLASHING: AtomicBool = AtomicBool::new(false);

/// Writes the bundled firmware to the board on `port`. `mode` is "first" (erase everything, then write all images)
/// or "update" (write the app only). The device worker's connection is closed first. After a write, the worker
/// connects to the written port (whether or not it held a port before), which checks that the board starts this
/// firmware; `Err("not_verified: 30")` when it does not answer in time (the write itself went through). After a
/// failed write, a port the worker held is opened again. Whatever firmware the board runs (or none), it is written.
/// Progress comes as `flash://progress`.
#[tauri::command]
pub async fn flash_firmware(
    app: AppHandle,
    state: State<'_, AppState>,
    mode: String,
    port: String,
) -> Result<(), String> {
    let mode = FlashMode::parse(&mode)?;
    if port.trim().is_empty() {
        return Err("no_port".to_string());
    }
    let dir = state
        .bundled_firmware
        .clone()
        .ok_or_else(|| NO_FIRMWARE.to_string())?;
    if FLASHING.swap(true, Ordering::SeqCst) {
        return Err("busy".to_string());
    }
    let worker = state.worker.clone();
    let result = blocking(move || {
        let held = worker.release()?;
        let report = |p: FlashProgress| {
            let _ = app.emit("flash://progress", p);
        };
        if let Err(e) = flash::flash(&dir, &port, mode, report) {
            // The firmware that ran before may still run (when it failed before anything was written).
            if let Some(held) = held {
                let _ = worker.reopen(&held, FLASH_RECONNECT_AFTER_ERROR);
            }
            return Err(e);
        }
        report(FlashProgress {
            stage: "reconnect",
            done: 0,
            total: 0,
        });
        worker.reopen(&port, FLASH_RECONNECT).map_err(not_verified)
    })
    .await;
    FLASHING.store(false, Ordering::SeqCst);
    result
}

// ---------------------------------------------------------------------------------------------------------------
// The definition maker (design 4.8). Every change to a work is saved at once, so closing the app loses nothing.

/// Runs `job` with the work `id` under the work lock, saves the work it changed and returns it.
async fn edit_work(
    state: &State<'_, AppState>,
    id: String,
    job: impl FnOnce(&mut Work) -> Result<(), String> + Send + 'static,
) -> Result<Work, String> {
    let dir = state.settings_dir.clone();
    let lock = state.work_lock.clone();
    blocking(move || {
        let _held = lock.lock().map_err(|_| "io: the work lock is broken".to_string())?;
        let mut work = authoring::load_work(&dir, &id)?;
        job(&mut work)?;
        authoring::save_work(&dir, &work)?;
        Ok(work)
    })
    .await
}

/// Reads the work `id` (under the work lock) and runs `job` with it.
async fn with_work<R: Send + 'static>(
    state: &State<'_, AppState>,
    id: String,
    job: impl FnOnce(&Work) -> Result<R, String> + Send + 'static,
) -> Result<R, String> {
    let dir = state.settings_dir.clone();
    let lock = state.work_lock.clone();
    blocking(move || {
        let work = {
            let _held = lock.lock().map_err(|_| "io: the work lock is broken".to_string())?;
            authoring::load_work(&dir, &id)?
        };
        job(&work)
    })
    .await
}

#[tauri::command]
pub async fn work_new(state: State<'_, AppState>, meta: DraftMeta) -> Result<Work, String> {
    let dir = state.settings_dir.clone();
    let lock = state.work_lock.clone();
    blocking(move || {
        let _held = lock.lock().map_err(|_| "io: the work lock is broken".to_string())?;
        authoring::new_work(&dir, meta)
    })
    .await
}

#[tauri::command]
pub async fn work_load(state: State<'_, AppState>, id: String) -> Result<Work, String> {
    with_work(&state, id, |w| Ok(w.clone())).await
}

/// The works to resume, as `(id, heading)`, newest first.
#[tauri::command]
pub async fn work_list(state: State<'_, AppState>) -> Result<Vec<(String, String)>, String> {
    let dir = state.settings_dir.clone();
    blocking(move || Ok(authoring::list_works(&dir))).await
}

/// Stores what the user chose for the guide (and the step they are on).
#[tauri::command]
pub async fn work_set_guide(state: State<'_, AppState>, id: String, guide: GuideSetup) -> Result<Work, String> {
    authoring::validate_guide(&guide)?;
    edit_work(&state, id, move |w| {
        w.guide = guide;
        Ok(())
    })
    .await
}

#[tauri::command]
pub fn guide_steps(
    modes: Vec<String>,
    ranges: Vec<(String, i64, i64)>,
    fan_levels: Vec<String>,
    extras: Vec<String>,
) -> Vec<GuideStep> {
    authoring::guide_steps(&modes, &ranges, &fan_levels, &extras)
}

/// Starts capturing through the worker. The signals come as `device://notify` (`ir.captured`).
#[tauri::command]
pub async fn capture_begin(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    let captured = state.captured.clone();
    blocking(move || {
        captured.clear();
        worker.capture_start(authoring::CAPTURE_SECONDS)
    })
    .await
}

/// Extends the running capture by `authoring::CAPTURE_SECONDS` from now. The screen calls it every minute while it
/// is capturing; the signals received so far stay in the buffer.
#[tauri::command]
pub async fn capture_renew(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.capture_renew(authoring::CAPTURE_SECONDS)).await
}

#[tauri::command]
pub async fn capture_end(state: State<'_, AppState>) -> Result<Value, String> {
    let worker = state.worker.clone();
    blocking(move || worker.capture_stop()).await
}

/// Adds the received signal `seq` to the work, labeled with `settings` or as the command `command`.
/// `label` names the capture (a guide step or the command); a capture of the same label is replaced.
#[tauri::command]
pub async fn work_add_capture(
    state: State<'_, AppState>,
    id: String,
    seq: u64,
    settings: Option<BTreeMap<String, SettingValue>>,
    command: Option<String>,
    label: String,
) -> Result<Work, String> {
    let signal = state
        .captured
        .get(seq)
        .ok_or_else(|| format!("no_signal: {seq}"))?;
    edit_work(&state, id, move |w| authoring::add_capture(w, &signal, settings, command, &label)).await
}

#[tauri::command]
pub async fn work_remove_capture(state: State<'_, AppState>, id: String, index: usize) -> Result<Work, String> {
    edit_work(&state, id, move |w| authoring::remove_capture(w, index)).await
}

/// The timing, bit order, frame shapes, fixed bits and checksums of the work's captures, and each capture as bytes.
#[tauri::command]
pub async fn analyze(state: State<'_, AppState>, id: String) -> Result<Analysis, String> {
    with_work(&state, id, authoring::analyze_work).await
}

#[tauri::command]
pub async fn suggest(state: State<'_, AppState>, id: String, name: String) -> Result<FieldSuggestion, String> {
    with_work(&state, id, move |w| authoring::suggest(w, &name)).await
}

/// Adds or replaces (`replaces`: the old name of a renamed field) a field of the work.
#[tauri::command]
pub async fn work_set_field(
    state: State<'_, AppState>,
    id: String,
    field: FieldSuggestion,
    replaces: Option<String>,
    yaml: Option<String>,
) -> Result<Work, String> {
    edit_work(&state, id, move |w| {
        // The editor's text is the YAML the field goes into, so edits not yet checked are kept.
        if let Some(y) = yaml {
            w.yaml = Some(y);
        }
        *w = authoring::set_field(w, field, replaces.as_deref())?;
        Ok(())
    })
    .await
}

#[tauri::command]
pub async fn work_remove_field(
    state: State<'_, AppState>,
    id: String,
    name: String,
    yaml: Option<String>,
) -> Result<Work, String> {
    edit_work(&state, id, move |w| {
        // As in `work_set_field`: the editor's text is the YAML the field is removed from.
        if let Some(y) = yaml {
            w.yaml = Some(y);
        }
        authoring::remove_field(w, &name)
    })
    .await
}

/// Drafts `model.yaml` from the analysis and the fields, and keeps it as the work's YAML.
#[tauri::command]
pub async fn draft(state: State<'_, AppState>, id: String) -> Result<String, String> {
    let work = edit_work(&state, id, |w| {
        w.yaml = Some(authoring::draft_work(w)?);
        Ok(())
    })
    .await?;
    Ok(work.yaml.unwrap_or_default())
}

/// Keeps `yaml` as the work's YAML, then checks it against the captures (in a temporary folder).
#[tauri::command]
pub async fn check_draft(state: State<'_, AppState>, id: String, yaml: String) -> Result<CheckView, String> {
    let work = edit_work(&state, id, move |w| {
        w.yaml = Some(yaml);
        Ok(())
    })
    .await?;
    blocking(move || authoring::check_work(&work, work.yaml.as_deref().unwrap_or_default())).await
}

/// Removes the fixed bits under the fields of the YAML (for fields typed in by hand).
#[tauri::command]
pub async fn trim_draft(yaml: String) -> Result<Trimmed, String> {
    blocking(move || authoring::trim_yaml(&yaml)).await
}

/// Sends the YAML to the device like `send_model`: the core loads it first, then the worker sends it and waits
/// for the board to come back. The YAML is kept as the work's YAML first.
#[tauri::command]
pub async fn try_draft(state: State<'_, AppState>, id: String, yaml: String) -> Result<(), String> {
    let text = authoring::model_text(&yaml)?;
    edit_work(&state, id, move |w| {
        w.yaml = Some(yaml);
        Ok(())
    })
    .await?;
    let worker = state.worker.clone();
    blocking(move || worker.put_model(text).map(|_| ())).await
}

/// Sends capture `index` of the work again as it was received. `too_long: <n>` over 1024 intervals.
#[tauri::command]
pub async fn replay(state: State<'_, AppState>, id: String, index: usize) -> Result<Value, String> {
    let (us, carrier) = with_work(&state, id, move |w| authoring::replay_signal(w, index)).await?;
    let worker = state.worker.clone();
    blocking(move || worker.send_raw(us, carrier)).await
}

/// Where a made model is saved unless the user picks another folder: `Easer NanoC6 AC Controller/models` in the Documents folder.
#[tauri::command]
pub fn default_model_dir(app: AppHandle) -> Result<String, String> {
    let docs = app.path().document_dir().map_err(|e| e.to_string())?;
    Ok(docs.join("Easer NanoC6 AC Controller").join("models").display().to_string())
}

/// Writes the work's model folder under `dir` (`<dir>/<maker>/<remote>`) and adds `dir` to the model folders.
/// `yaml` is the editor's text, which is what is saved (and kept as the work's YAML). `dir` must be absolute.
/// `Err("exists: <folder>")` when the folder is there and `overwrite` is false; the screen asks, then calls again.
#[tauri::command]
pub async fn save_draft(
    state: State<'_, AppState>,
    id: String,
    dir: String,
    overwrite: bool,
    yaml: Option<String>,
) -> Result<String, String> {
    let settings_dir = state.settings_dir.clone();
    let lock = state.work_lock.clone();
    blocking(move || {
        let root = PathBuf::from(&dir);
        let folder = {
            let _held = lock.lock().map_err(|_| "io: the work lock is broken".to_string())?;
            authoring::save_current(&settings_dir, &id, yaml, &root, overwrite)?
        };
        let mut s = settings::load(&settings_dir)?;
        models::add_folder(&mut s, &root)?;
        settings::save(&settings_dir, &s)?;
        Ok(folder.display().to_string())
    })
    .await
}

/// The folder `save_draft` would write for the work under `dir`, so the screen can show it before saving.
/// `Err("not_absolute: ...")` or `Err("folder_name: ...")` when it cannot be saved there.
#[tauri::command]
pub async fn save_folder(state: State<'_, AppState>, id: String, dir: String) -> Result<String, String> {
    with_work(&state, id, move |w| {
        Ok(authoring::save_target(Path::new(&dir), &w.meta)?.display().to_string())
    })
    .await
}

/// Changes the maker and the remote of a work, which name its folder (for a work started before they had to).
#[tauri::command]
pub async fn work_set_names(state: State<'_, AppState>, id: String, maker: String, remote: String) -> Result<Work, String> {
    edit_work(&state, id, move |w| authoring::set_names(w, &maker, &remote)).await
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pairing_view_draws_an_svg_and_keeps_the_manual_code() {
        let code = PairingCode {
            manual: "34970112332".to_string(),
            qr: "MT:Y.K9042C00KA0648G00".to_string(),
        };
        let v = pairing_view(&code).unwrap();
        assert!(v.qr_svg.contains("<svg"), "{}", v.qr_svg);
        assert_eq!(v.manual, "34970112332");
        assert!(!v.qr_svg.contains("Y.K9042C00KA0648G00"), "the SVG draws the code, it does not print it");
    }

    #[test]
    fn a_board_that_does_not_answer_after_a_write_is_not_verified() {
        assert_eq!(not_verified("reconnect_failed".to_string()), "not_verified: 30");
        assert_eq!(not_verified("worker_stopped".to_string()), "worker_stopped");
    }
}
