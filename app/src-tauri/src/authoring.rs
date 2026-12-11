//! The definition maker (design 4.8): the work files in `authoring/` of the app data folder, the guide's steps,
//! and the analysis, draft, check and save of a work. The analysis itself is the library's (`irdef_lib::analyze`);
//! this module only strings its functions together the way the guided acceptance test does.
//!
//! Errors go to the screen as `code: detail`, where `code` names the `AnalyzeError` or `SaveError` variant (or one
//! of the few codes of this module), so the screen can show its own words for it. The codes about named captures
//! (`bad_capture`, `command_is_state`, `timing_outlier`) carry `names; detail`: the capture names the sentence
//! shows, then the technical part.
use crate::models::{self, CheckView};
use irdef_lib::analyze::{
    bits_to_bytes, captures_text, check_signal, choose_bit_order, command_set, detect_checksum,
    detect_fixed, detect_timing, draft_model, expect_text, group_by_shape, key_is_valid, name_is_valid,
    save_model_folder, split_frames, suggest_field, trim_fixed_under_fields, AnalyzeError,
    BitOrder, ChecksumGuess, CommandInput, DetectedTiming, DraftMeta, FieldSuggestion, FixedGuess,
    FrameInput, LabeledCapture, SaveError, SettingValue, Shape,
};
use irdef_lib::device::{parse_captured, Captured};
use irdef_lib::ffi::Model;
use irdef_lib::files;
use irdef_lib::schema::REQUIRED;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::{BTreeMap, VecDeque};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

/// The folder of the work files, inside the app data folder.
pub const FOLDER: &str = "authoring";
/// How long a capture runs unless it is stopped or renewed (the device takes 1..=3600 s). The screen renews it
/// while it is capturing, so a capture left behind (the app crashed or lost the port) ends soon and gives the
/// physical remote back to the AC.
pub const CAPTURE_SECONDS: u32 = 120;
/// Most intervals `ir.raw.*` sends in one signal. A longer capture cannot be sent again (design 4.15: the usual
/// send limit is not widened).
pub const RAW_MAX: usize = 1024;
/// The carrier when the definition names none (the receiver cannot measure it).
const DEFAULT_CARRIER_HZ: u32 = 38000;
/// The order of the modes in the guide (design 4.8). Other mode names follow in the order given.
const MODE_ORDER: [&str; 5] = ["auto", "cool", "heat", "dry", "fan"];
/// The widest temperature sweep the guide accepts for one mode.
const MAX_SWEEP: i64 = 60;
/// How many received signals are kept for `work_add_capture`.
const BUFFER_LIMIT: usize = 32;
/// The settings the guide itself asks for; an item of the model's own cannot take these names.
const GUIDE_KEYS: [&str; 5] = ["power", "mode", "temp", "fan", "swing"];

/// What the user chose on the first screen for the guide, and the step they are on.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct GuideSetup {
    pub modes: Vec<String>,
    /// `(mode, lowest, highest)` temperature.
    pub ranges: Vec<(String, i64, i64)>,
    pub fan_levels: Vec<String>,
    /// The model's own on/off items, by key.
    pub extras: Vec<String>,
    pub step: usize,
}

/// One work in progress: `authoring/<id>.json`.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct Work {
    pub id: String,
    pub meta: DraftMeta,
    pub captures: Vec<LabeledCapture>,
    /// The fields the user accepted or placed, in the order they go into the draft.
    pub names: Vec<FieldSuggestion>,
    /// The definition in the YAML editor, once there is one.
    pub yaml: Option<String>,
    #[serde(default)]
    pub guide: GuideSetup,
}

/// One step of the guide: `key` is the dictionary key of the request, `settings` what the user is asked to set
/// (and, after checking it on the remote's screen, what the capture is labeled with).
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct GuideStep {
    pub key: String,
    pub settings: BTreeMap<String, SettingValue>,
}

/// An analysis error as `code: detail`.
pub fn analyze_error(e: &AnalyzeError) -> String {
    match e {
        AnalyzeError::NotPulseDistance(why) => format!("not_pulse_distance: {why}"),
        AnalyzeError::TooFewSignals(n) => format!("too_few_signals: {n}"),
        AnalyzeError::Inconsistent(why) => format!("inconsistent: {why}"),
        AnalyzeError::BadName(name) => format!("bad_name: {name}"),
        AnalyzeError::Unsupported(why) => format!("unsupported: {why}"),
    }
}

/// A save error as `code: detail`. `exists` makes the screen ask before it saves again with `overwrite`.
pub fn save_error(e: &SaveError) -> String {
    match e {
        SaveError::AlreadyExists(dir) => format!("exists: {}", dir.display()),
        SaveError::Io(why) => format!("io: {why}"),
    }
}

fn inconsistent(why: String) -> AnalyzeError {
    AnalyzeError::Inconsistent(why)
}

// ---------------------------------------------------------------------------------------------------------------
// Work files

/// A work id is a plain file name (it comes from the screen, so it must not reach outside `authoring/`).
fn id_is_valid(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 64
        && id
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_')
}

fn work_path(dir: &Path, id: &str) -> Result<PathBuf, String> {
    if !id_is_valid(id) {
        return Err(format!("bad_id: {id}"));
    }
    Ok(dir.join(FOLDER).join(format!("{id}.json")))
}

/// Writes `dir/authoring/<id>.json` through a temporary file, so a crash leaves the old file whole.
pub fn save_work(dir: &Path, work: &Work) -> Result<(), String> {
    let path = work_path(dir, &work.id)?;
    let folder = dir.join(FOLDER);
    fs::create_dir_all(&folder)
        .map_err(|e| format!("io: cannot create {}: {e}", folder.display()))?;
    let text = serde_json::to_string_pretty(work).map_err(|e| format!("io: {e}"))?;
    let tmp = folder.join(format!("{}.json.tmp", work.id));
    fs::write(&tmp, text).map_err(|e| format!("io: cannot write {}: {e}", tmp.display()))?;
    fs::rename(&tmp, &path).map_err(|e| {
        let _ = fs::remove_file(&tmp);
        format!("io: cannot replace {}: {e}", path.display())
    })
}

pub fn load_work(dir: &Path, id: &str) -> Result<Work, String> {
    let path = work_path(dir, id)?;
    let text = match fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Err(format!("no_work: {id}")),
        Err(e) => return Err(format!("io: cannot read {}: {e}", path.display())),
    };
    let mut work: Work = serde_json::from_str(&text)
        .map_err(|e| format!("io: cannot read {}: {e}", path.display()))?;
    work.id = id.to_string();
    Ok(work)
}

/// What the list of works shows for a work: the maker and the remote, or the model name.
fn heading_of(meta: &DraftMeta) -> String {
    let parts: Vec<&str> = [meta.maker.trim(), meta.remote.trim()]
        .into_iter()
        .filter(|s| !s.is_empty())
        .collect();
    if parts.is_empty() {
        meta.model.clone()
    } else {
        parts.join(" ")
    }
}

/// The works as `(id, heading)`, newest first (ids start with the time they were made). A file that cannot be
/// read is listed with an empty heading, so the screen can still show it.
pub fn list_works(dir: &Path) -> Vec<(String, String)> {
    let Ok(read) = fs::read_dir(dir.join(FOLDER)) else {
        return Vec::new();
    };
    let mut list: Vec<(String, String)> = read
        .filter_map(|e| e.ok())
        .filter_map(|e| {
            let name = e.file_name().to_string_lossy().into_owned();
            let id = name.strip_suffix(".json")?.to_string();
            id_is_valid(&id).then_some(id)
        })
        .map(|id| {
            let heading = load_work(dir, &id)
                .map(|w| heading_of(&w.meta))
                .unwrap_or_default();
            (id, heading)
        })
        .collect();
    list.sort_by(|a, b| b.0.cmp(&a.0));
    list
}

/// Starts a work and saves it. The id is the local time; a second work in the same second gets `-2` and so on.
pub fn new_work(dir: &Path, meta: DraftMeta) -> Result<Work, String> {
    if meta.model.trim().is_empty() {
        return Err(analyze_error(&AnalyzeError::BadName(meta.model)));
    }
    folder_names(&meta)?;
    let base = chrono::Local::now().format("%Y%m%d-%H%M%S").to_string();
    let mut id = base.clone();
    let mut n = 2;
    while dir.join(FOLDER).join(format!("{id}.json")).exists() {
        id = format!("{base}-{n}");
        n += 1;
    }
    let work = Work {
        id,
        meta,
        captures: Vec::new(),
        names: Vec::new(),
        yaml: None,
        guide: GuideSetup::default(),
    };
    save_work(dir, &work)?;
    Ok(work)
}

// ---------------------------------------------------------------------------------------------------------------
// The guide

/// The modes in the guide's order: the known ones first, then the others as given; each once.
fn ordered_modes(modes: &[String]) -> Vec<String> {
    let mut out: Vec<String> = MODE_ORDER
        .iter()
        .filter(|m| modes.iter().any(|x| x == *m))
        .map(|m| m.to_string())
        .collect();
    for m in modes {
        if !out.contains(m) {
            out.push(m.clone());
        }
    }
    out
}

/// The steps of the guide (design 4.8, step 2): power on and off, each mode, the temperatures of each mode that
/// has a range (from the lowest to the highest), each fan level, swing on and off, each of the model's own items
/// on and off, and last the commands (named by the user, so that step has no settings). Ranges of modes that are
/// not in `modes` are left out.
pub fn guide_steps(
    modes: &[String],
    ranges: &[(String, i64, i64)],
    fan_levels: &[String],
    extras: &[String],
) -> Vec<GuideStep> {
    let step = |key: &str, pairs: Vec<(&str, SettingValue)>| GuideStep {
        key: format!("author.step.{key}"),
        settings: pairs.into_iter().map(|(k, v)| (k.to_string(), v)).collect(),
    };
    let on = || ("power", SettingValue::Bool(true));
    let mode = |m: &str| ("mode", SettingValue::Name(m.to_string()));
    let modes = ordered_modes(modes);

    let mut steps = vec![
        step("power_on", vec![on()]),
        step("power_off", vec![("power", SettingValue::Bool(false))]),
    ];
    for m in &modes {
        steps.push(step("mode", vec![on(), mode(m)]));
    }
    for m in &modes {
        for (_, lo, hi) in ranges.iter().filter(|r| &r.0 == m) {
            for t in *lo..=*hi {
                steps.push(step(
                    "temp",
                    vec![on(), mode(m), ("temp", SettingValue::Int(t))],
                ));
            }
        }
    }
    for f in fan_levels {
        steps.push(step(
            "fan",
            vec![on(), ("fan", SettingValue::Name(f.clone()))],
        ));
    }
    steps.push(step(
        "swing_on",
        vec![on(), ("swing", SettingValue::Bool(true))],
    ));
    steps.push(step(
        "swing_off",
        vec![on(), ("swing", SettingValue::Bool(false))],
    ));
    for e in extras {
        steps.push(step(
            "extra_on",
            vec![on(), (e.as_str(), SettingValue::Bool(true))],
        ));
        steps.push(step(
            "extra_off",
            vec![on(), (e.as_str(), SettingValue::Bool(false))],
        ));
    }
    steps.push(step("command", Vec::new()));
    steps
}

/// Refuses names the files cannot hold and sweeps the guide cannot run.
pub fn validate_guide(g: &GuideSetup) -> Result<(), String> {
    let bad = |n: &str| Err(analyze_error(&AnalyzeError::BadName(n.to_string())));
    if let Some(n) = g
        .modes
        .iter()
        .chain(&g.fan_levels)
        .find(|n| !name_is_valid(n))
    {
        return bad(n);
    }
    if let Some(n) = g
        .extras
        .iter()
        .find(|n| !key_is_valid(n) || GUIDE_KEYS.contains(&n.as_str()))
    {
        return bad(n);
    }
    if let Some((m, lo, hi)) = g
        .ranges
        .iter()
        .find(|(_, lo, hi)| lo > hi || hi - lo > MAX_SWEEP)
    {
        return Err(analyze_error(&inconsistent(format!(
            "the temperatures of {m} run from {lo} to {hi}"
        ))));
    }
    Ok(())
}

// ---------------------------------------------------------------------------------------------------------------
// Captures

/// The signals received while capturing (`ir.captured`), so that the screen can name one by its `seq`.
#[derive(Clone, Default)]
pub struct CaptureBuffer(Arc<Mutex<VecDeque<Captured>>>);

impl CaptureBuffer {
    /// Keeps the signal of an `ir.captured` notification; other notifications are ignored.
    pub fn observe(&self, method: &str, params: &Value) {
        if method != "ir.captured" {
            return;
        }
        let Some(c) = parse_captured(params) else {
            return;
        };
        let Ok(mut q) = self.0.lock() else { return };
        q.retain(|x| x.seq != c.seq);
        q.push_back(c);
        while q.len() > BUFFER_LIMIT {
            q.pop_front();
        }
    }

    /// Forgets what was received (a new capture numbers its signals from the start again).
    pub fn clear(&self) {
        if let Ok(mut q) = self.0.lock() {
            q.clear();
        }
    }

    pub fn get(&self, seq: u64) -> Option<Captured> {
        self.0.lock().ok()?.iter().find(|c| c.seq == seq).cloned()
    }
}

/// A label made safe for a capture name (and a file line): letters, digits, `_` and `-`.
fn clean_label(label: &str) -> String {
    let s: String = label
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '-' {
                c
            } else {
                '_'
            }
        })
        .take(48)
        .collect();
    if s.trim_matches('_').is_empty() {
        "signal".to_string()
    } else {
        s
    }
}

/// `NN_label` -> `(NN, label)`.
fn split_name(name: &str) -> (Option<usize>, &str) {
    match name.split_once('_') {
        Some((n, rest)) if !n.is_empty() && n.chars().all(|c| c.is_ascii_digit()) => {
            (n.parse().ok(), rest)
        }
        _ => (None, name),
    }
}

/// Why a command capture is a state signal: it has more than one frame. The ARC469A19 sends its whole state
/// instead of the command when "internal clean" is pressed while the AC runs. A one-frame capture is accepted even
/// when it is as long as a state frame: many remotes send one-shot commands as full frames of that length.
fn command_is_state(name: &str, frames: usize) -> Option<String> {
    (frames > 1).then(|| format!("command_is_state: {name}; the capture has {frames} frames, and a command has one"))
}

/// Adds a received signal to the work as `NN_<label>`, labeled with the settings the user confirmed or with the
/// command they named. A capture that already has the label is replaced in its place (the guide's "redo").
/// A signal the device had to cut is refused: it cannot be analysed (design 4.15). So is a signal that has no
/// pulse-distance header and bits (`bad_capture`), and a state signal recorded as a command (`command_is_state`).
pub fn add_capture(
    work: &mut Work,
    captured: &Captured,
    settings: Option<BTreeMap<String, SettingValue>>,
    command: Option<String>,
    label: &str,
) -> Result<(), String> {
    if captured.truncated {
        return Err(format!("truncated: {}", captured.us.len()));
    }
    if captured.us.is_empty() {
        return Err("no_signal: the signal is empty".to_string());
    }
    let label = clean_label(label);
    let (settings, command) = match command {
        Some(c) => (BTreeMap::new(), Some(c)),
        None => (settings.unwrap_or_default(), None),
    };
    let existing = work
        .captures
        .iter()
        .position(|c| split_name(&c.name).1 == label);
    let number = existing
        .and_then(|i| split_name(&work.captures[i].name).0)
        .unwrap_or_else(|| {
            work.captures
                .iter()
                .filter_map(|c| split_name(&c.name).0)
                .max()
                .unwrap_or(0)
                + 1
        });
    let name = format!("{number:02}_{label}");
    let frames = check_signal(&captured.us)
        .map_err(|e| format!("bad_capture: {name}; {}", analyze_error(&e)))?;
    if command.is_some() {
        if let Some(why) = command_is_state(&name, frames) {
            return Err(why);
        }
    }
    let cap = LabeledCapture {
        name,
        us: captured.us.clone(),
        settings,
        command,
    };
    // The same rules as the files: every name and value must read back unchanged.
    expect_text(std::slice::from_ref(&cap)).map_err(|e| analyze_error(&e))?;
    match existing {
        Some(i) => work.captures[i] = cap,
        None => work.captures.push(cap),
    }
    Ok(())
}

pub fn remove_capture(work: &mut Work, index: usize) -> Result<(), String> {
    if index >= work.captures.len() {
        return Err(format!("no_signal: there is no capture {index}"));
    }
    work.captures.remove(index);
    Ok(())
}

// ---------------------------------------------------------------------------------------------------------------
// Analysis

/// `A`, `B`, ... as in the hand-written models.
fn frame_name(i: usize) -> String {
    match u8::try_from(i) {
        Ok(n) if n < 26 => char::from(b'A' + n).to_string(),
        _ => format!("F{i}"),
    }
}

/// Puts the capture's name into an error about one capture.
fn about(name: &str, e: &AnalyzeError) -> AnalyzeError {
    match e {
        AnalyzeError::Inconsistent(why) => inconsistent(format!("capture {name}: {why}")),
        AnalyzeError::NotPulseDistance(why) => {
            AnalyzeError::NotPulseDistance(format!("capture {name}: {why}"))
        }
        other => other.clone(),
    }
}

fn bytes_of(name: &str, bits: &[bool], order: BitOrder) -> Result<Vec<u8>, AnalyzeError> {
    bits_to_bytes(bits, order).ok_or_else(|| {
        inconsistent(format!(
            "capture {name} has a frame that is not whole bytes"
        ))
    })
}

/// The analysis pipeline of the guide over all captures of a work.
struct Analyzed {
    timing: DetectedTiming,
    order: BitOrder,
    bits: Vec<Result<Vec<Vec<bool>>, AnalyzeError>>,
    /// The shapes of the state captures, as indices into the work's captures; the biggest group first.
    shapes: Vec<(Shape, Vec<usize>)>,
    state_names: Vec<String>,
    /// The frames (state frames, then the command frame) and the commands, or why a draft cannot be made
    /// (`code: detail`).
    inputs: Result<(Vec<FrameInput>, Vec<CommandInput>), String>,
}

/// The timing of all captures. When it cannot be found, says which captures stand in the way: those that are not
/// pulse-distance signals on their own (`bad_capture`), or else those without which the rest agree
/// (`timing_outlier`, found by leaving one capture out at a time).
fn timing_of(caps: &[LabeledCapture]) -> Result<DetectedTiming, String> {
    let signals: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
    let e = match detect_timing(&signals) {
        Ok(t) => return Ok(t),
        Err(e) => e,
    };
    let bad: Vec<(&str, AnalyzeError)> = caps
        .iter()
        .filter_map(|c| check_signal(&c.us).err().map(|e| (c.name.as_str(), e)))
        .collect();
    if let Some((_, why)) = bad.first() {
        let names: Vec<&str> = bad.iter().map(|b| b.0).collect();
        return Err(format!("bad_capture: {}; {}", names.join(", "), analyze_error(why)));
    }
    if caps.len() > 1 {
        let outliers: Vec<&str> = (0..caps.len())
            .filter(|&k| {
                let rest: Vec<Vec<u32>> = signals
                    .iter()
                    .enumerate()
                    .filter(|(i, _)| *i != k)
                    .map(|(_, s)| s.clone())
                    .collect();
                detect_timing(&rest).is_ok()
            })
            .map(|k| caps[k].name.as_str())
            .collect();
        if !outliers.is_empty() {
            return Err(format!(
                "timing_outlier: {}; {}",
                outliers.join(", "),
                analyze_error(&e)
            ));
        }
    }
    Err(analyze_error(&e))
}

fn analyze_captures(caps: &[LabeledCapture]) -> Result<Analyzed, String> {
    let timing = timing_of(caps)?;
    let bits: Vec<_> = caps.iter().map(|c| split_frames(&timing, &c.us)).collect();
    let state: Vec<usize> = (0..caps.len())
        .filter(|&i| caps[i].command.is_none() && bits[i].is_ok())
        .collect();
    let state_bits: Vec<Vec<Vec<bool>>> = state
        .iter()
        .filter_map(|&i| bits[i].as_ref().ok().cloned())
        .collect();
    let shapes: Vec<(Shape, Vec<usize>)> = group_by_shape(&state_bits)
        .into_iter()
        .map(|(s, members)| (s, members.into_iter().map(|k| state[k]).collect()))
        .collect();
    let main: &[usize] = shapes.first().map_or(&[], |s| s.1.as_slice());
    let first_frames: Vec<Vec<bool>> = main
        .iter()
        .filter_map(|&i| bits[i].as_ref().ok().and_then(|f| f.first().cloned()))
        .collect();
    let order = choose_bit_order(&first_frames);
    let state_names: Vec<String> = shapes
        .first()
        .map(|s| (0..s.0.lengths.len()).map(frame_name).collect())
        .unwrap_or_default();
    let inputs = draft_inputs(caps, &bits, &shapes, &state_names, order)
        .map_err(|e| match e {
            Inputs::Analyze(e) => analyze_error(&e),
            Inputs::Token(t) => t,
        });
    Ok(Analyzed {
        timing,
        order,
        bits,
        shapes,
        state_names,
        inputs,
    })
}

/// Why `draft_inputs` cannot make the frames: an analysis error, or a token of this module.
enum Inputs {
    Analyze(AnalyzeError),
    Token(String),
}

impl From<AnalyzeError> for Inputs {
    fn from(e: AnalyzeError) -> Self {
        Inputs::Analyze(e)
    }
}

/// The frames and commands for `draft_model`, as the guided acceptance test makes them: the state frames from
/// the state captures (all of one shape), one command frame from the command captures (one frame each, all of
/// one length) and each command with the bytes that tell it apart from the others.
fn draft_inputs(
    caps: &[LabeledCapture],
    bits: &[Result<Vec<Vec<bool>>, AnalyzeError>],
    shapes: &[(Shape, Vec<usize>)],
    state_names: &[String],
    order: BitOrder,
) -> Result<(Vec<FrameInput>, Vec<CommandInput>), Inputs> {
    let all: Vec<&Vec<Vec<bool>>> = bits
        .iter()
        .enumerate()
        .map(|(i, b)| b.as_ref().map_err(|e| about(&caps[i].name, e)))
        .collect::<Result<_, _>>()?;
    let Some((_, main)) = shapes.first() else {
        return Err(inconsistent("no capture states a setting".to_string()).into());
    };
    if shapes.len() > 1 {
        let others: Vec<&str> = shapes[1..]
            .iter()
            .flat_map(|s| s.1.iter())
            .map(|&i| caps[i].name.as_str())
            .collect();
        return Err(inconsistent(format!(
            "the frames of {} differ in length from the other captures",
            others.join(", ")
        ))
        .into());
    }

    let mut frames: Vec<FrameInput> = Vec::new();
    for (fi, name) in state_names.iter().enumerate() {
        let bytes: Vec<Vec<u8>> = main
            .iter()
            .map(|&i| bytes_of(&caps[i].name, &all[i][fi], order))
            .collect::<Result<_, _>>()?;
        frames.push((
            name.clone(),
            bytes[0].len(),
            detect_fixed(&bytes),
            detect_checksum(&bytes),
        ));
    }

    let cmd: Vec<usize> = (0..caps.len())
        .filter(|&i| caps[i].command.is_some())
        .collect();
    let mut commands: Vec<CommandInput> = Vec::new();
    if !cmd.is_empty() {
        let name = frame_name(state_names.len());
        let mut bytes = Vec::new();
        for &i in &cmd {
            if all[i].len() != 1 {
                // A state signal recorded at the command step (the AC was running).
                return Err(Inputs::Token(format!(
                    "command_is_state: {}; the capture has {} frames, and a command has one",
                    caps[i].name,
                    all[i].len()
                )));
            }
            bytes.push(bytes_of(&caps[i].name, &all[i][0], order)?);
        }
        if bytes.windows(2).any(|w| w[0].len() != w[1].len()) {
            return Err(inconsistent("the command captures differ in length".to_string()).into());
        }
        let checksum = detect_checksum(&bytes);
        for (k, &i) in cmd.iter().enumerate() {
            if let Some(c) = &caps[i].command {
                if !commands.iter().any(|x| &x.0 == c) {
                    commands.push((
                        c.clone(),
                        name.clone(),
                        command_set(&bytes, &bytes[k], checksum.as_ref()),
                    ));
                }
            }
        }
        frames.push((name, bytes[0].len(), detect_fixed(&bytes), checksum));
    }
    Ok((frames, commands))
}

#[derive(Debug, Clone, Serialize)]
pub struct ShapeView {
    /// Bytes of each frame.
    pub lengths: Vec<usize>,
    /// Indices of the captures of this shape.
    pub captures: Vec<usize>,
}

#[derive(Debug, Clone, Serialize)]
pub struct FrameView {
    pub name: String,
    pub length: usize,
    /// True for the frame of the commands.
    pub command: bool,
}

/// One capture cut into frames of bytes in the chosen bit order (for the bit grid).
#[derive(Debug, Clone, Serialize)]
pub struct CaptureBytes {
    pub frames: Vec<Vec<u8>>,
    /// Why it could not be cut into whole bytes (`code: detail`).
    pub error: Option<String>,
}

/// What `analyze` returns. `fixed` and `checksums` go with `frames`, one entry each.
#[derive(Debug, Clone, Serialize)]
pub struct Analysis {
    pub timing: DetectedTiming,
    pub order: BitOrder,
    pub shapes: Vec<ShapeView>,
    pub frames: Vec<FrameView>,
    pub fixed: Vec<Vec<FixedGuess>>,
    pub checksums: Vec<Option<ChecksumGuess>>,
    pub captures: Vec<CaptureBytes>,
    /// Why no draft can be made from the captures yet (`code: detail`); `None` when it can.
    pub problem: Option<String>,
}

fn capture_bytes(
    name: &str,
    bits: &Result<Vec<Vec<bool>>, AnalyzeError>,
    order: BitOrder,
) -> CaptureBytes {
    match bits {
        Ok(frames) => {
            let mut error = None;
            let bytes = frames
                .iter()
                .map(|f| {
                    let mut padded = f.clone();
                    if padded.len() % 8 != 0 {
                        error = Some(analyze_error(&inconsistent(format!(
                            "capture {name} has a frame that is not whole bytes"
                        ))));
                        padded.resize(padded.len().div_ceil(8) * 8, false);
                    }
                    bits_to_bytes(&padded, order).unwrap_or_default()
                })
                .collect();
            CaptureBytes {
                frames: bytes,
                error,
            }
        }
        Err(e) => CaptureBytes {
            frames: Vec::new(),
            error: Some(analyze_error(&about(name, e))),
        },
    }
}

pub fn analyze_work(work: &Work) -> Result<Analysis, String> {
    let a = analyze_captures(&work.captures)?;
    let captures = work
        .captures
        .iter()
        .zip(&a.bits)
        .map(|(c, b)| capture_bytes(&c.name, b, a.order))
        .collect();
    let shapes = a
        .shapes
        .iter()
        .map(|(s, m)| ShapeView {
            lengths: s.lengths.clone(),
            captures: m.clone(),
        })
        .collect();
    let (frames, fixed, checksums, problem) = match &a.inputs {
        Ok((inputs, _)) => (
            inputs
                .iter()
                .map(|f| FrameView {
                    name: f.0.clone(),
                    length: f.1,
                    command: !a.state_names.contains(&f.0),
                })
                .collect(),
            inputs.iter().map(|f| f.2.clone()).collect(),
            inputs.iter().map(|f| f.3.clone()).collect(),
            None,
        ),
        Err(e) => {
            let lengths = a
                .shapes
                .first()
                .map(|s| s.0.lengths.clone())
                .unwrap_or_default();
            (
                a.state_names
                    .iter()
                    .zip(&lengths)
                    .map(|(n, l)| FrameView {
                        name: n.clone(),
                        length: *l,
                        command: false,
                    })
                    .collect(),
                vec![Vec::new(); lengths.len()],
                vec![None; lengths.len()],
                Some(e.clone()),
            )
        }
    };
    Ok(Analysis {
        timing: a.timing,
        order: a.order,
        shapes,
        frames,
        fixed,
        checksums,
        captures,
        problem,
    })
}

/// Where the setting `name` lives, from the captures that state it.
pub fn suggest(work: &Work, name: &str) -> Result<FieldSuggestion, String> {
    let a = analyze_captures(&work.captures)?;
    suggest_field(name, &work.captures, &a.timing, &a.state_names, a.order)
        .map_err(|e| analyze_error(&e))
}

/// The draft `model.yaml` of the work's captures with the given fields.
fn draft_text(work: &Work, fields: &[FieldSuggestion]) -> Result<String, String> {
    let a = analyze_captures(&work.captures)?;
    let (frames, commands) = a.inputs?;
    draft_model(&work.meta, &a.timing, a.order, &frames, fields, &commands)
        .map_err(|e| analyze_error(&e))
}

/// `missing_fields: power, mode, ...` when a required field is in none of `have`.
fn missing_fields<'a>(have: impl Iterator<Item = &'a str> + Clone) -> Result<(), String> {
    let missing: Vec<&str> = REQUIRED
        .iter()
        .copied()
        .filter(|r| !have.clone().any(|h| h == *r))
        .collect();
    if missing.is_empty() {
        Ok(())
    } else {
        Err(format!("missing_fields: {}", missing.join(", ")))
    }
}

/// Drafts the YAML from the kept fields. The core requires power, mode, temp and fan, so a draft without one of
/// them is refused here (`missing_fields`) rather than by the check with "missing key 'fields'".
pub fn draft_work(work: &Work) -> Result<String, String> {
    missing_fields(work.names.iter().map(|f| f.name.as_str()))?;
    draft_text(work, &work.names)
}

fn check_field(f: &FieldSuggestion) -> Result<(), String> {
    if !key_is_valid(&f.name) {
        return Err(analyze_error(&AnalyzeError::BadName(f.name.clone())));
    }
    if let Some(r) = &f.range {
        let unordered = r.min > r.max
            || r.default < r.min
            || r.default > r.max
            || r.per_mode.iter().any(|(_, (lo, hi))| lo > hi);
        if unordered {
            return Err(analyze_error(&inconsistent(format!(
                "the range of field {} is not ordered",
                f.name
            ))));
        }
    }
    Ok(())
}

/// The field's entry of `fields:` as the draft writes it.
fn field_def(work: &Work, field: &FieldSuggestion) -> Result<Value, String> {
    let yaml = draft_text(work, std::slice::from_ref(field))?;
    let json = files::yaml_to_json(&yaml).map_err(|e| analyze_error(&inconsistent(e)))?;
    Ok(json["fields"][field.name.as_str()].clone())
}

fn yaml_text(model: &Value) -> Result<String, String> {
    serde_yaml::to_string(model).map_err(|e| format!("yaml: {e}"))
}

/// Adds or replaces a field (by its name, or by `replaces` when it is renamed). A rename also renames the item
/// in the captures' labels, so `expect.txt` keeps matching. When the work already has a YAML draft, the field is
/// written into it and the fixed bits under it are removed (`trim_fixed_under_fields`); the YAML is then written
/// out again, which drops its comments. Returns the changed work; nothing changes on an error.
pub fn set_field(
    work: &Work,
    field: FieldSuggestion,
    replaces: Option<&str>,
) -> Result<Work, String> {
    check_field(&field)?;
    let mut next = work.clone();
    let old = replaces.unwrap_or(&field.name).to_string();
    if old != field.name {
        if next.names.iter().any(|f| f.name == field.name) {
            return Err(analyze_error(&inconsistent(format!(
                "field {} is given twice",
                field.name
            ))));
        }
        for cap in &mut next.captures {
            if let Some(v) = cap.settings.remove(&old) {
                if cap.settings.insert(field.name.clone(), v).is_some() {
                    return Err(analyze_error(&inconsistent(format!(
                        "capture {} states both {old} and {}",
                        cap.name, field.name
                    ))));
                }
            }
        }
    }
    match next.names.iter().position(|f| f.name == old) {
        Some(i) => next.names[i] = field.clone(),
        None => next.names.push(field.clone()),
    }
    if let Some(yaml) = &work.yaml {
        let mut model = files::yaml_to_json(yaml)?;
        let def = field_def(&next, &field)?;
        if !model["fields"].is_object() {
            model["fields"] = Value::Object(Default::default());
        }
        if let Some(fields) = model["fields"].as_object_mut() {
            fields.remove(&old);
            fields.insert(field.name.clone(), def);
        }
        trim_fixed_under_fields(&mut model).map_err(|e| analyze_error(&e))?;
        next.yaml = Some(yaml_text(&model)?);
    }
    Ok(next)
}

/// Removes a field from the work, and from its YAML draft when that can be read.
pub fn remove_field(work: &mut Work, name: &str) -> Result<(), String> {
    work.names.retain(|f| f.name != name);
    if let Some(yaml) = &work.yaml {
        if let Ok(mut model) = files::yaml_to_json(yaml) {
            if let Some(fields) = model["fields"].as_object_mut() {
                if fields.remove(name).is_some() {
                    work.yaml = Some(yaml_text(&model)?);
                }
            }
        }
    }
    Ok(())
}

/// What `trim_draft` returns.
#[derive(Debug, Clone, Serialize)]
pub struct Trimmed {
    pub yaml: String,
    /// How many fixed entries lost bits.
    pub trimmed: usize,
}

/// Removes the fixed bits under the fields of a hand-edited YAML (for fields typed into the editor).
pub fn trim_yaml(yaml: &str) -> Result<Trimmed, String> {
    let mut model = files::yaml_to_json(yaml)?;
    let trimmed = trim_fixed_under_fields(&mut model).map_err(|e| analyze_error(&e))?;
    Ok(Trimmed {
        yaml: yaml_text(&model)?,
        trimmed,
    })
}

// ---------------------------------------------------------------------------------------------------------------
// Check, try, replay and save

/// The timing the definition's state uses (or its first timing), when the YAML can be read.
fn state_timing(yaml: &str) -> Option<Value> {
    let model = files::yaml_to_json(yaml).ok()?;
    let timings = model.get("timings")?.as_object()?;
    let named = model
        .pointer("/state/protocol/timing")
        .and_then(Value::as_str)
        .and_then(|n| timings.get(n));
    named.or_else(|| timings.values().next()).cloned()
}

/// `captures.txt` and `expect.txt` of the work. The frames are written in the bit order of the definition, so
/// the check compares like with like after the user changed it.
fn data_files(work: &Work, yaml: &str) -> Result<(String, String), String> {
    let a = analyze_captures(&work.captures)?;
    let order = match state_timing(yaml)
        .as_ref()
        .and_then(|t| t.get("bit_order"))
        .and_then(Value::as_str)
    {
        Some("msb") => BitOrder::Msb,
        Some(_) => BitOrder::Lsb,
        None => a.order,
    };
    let captures =
        captures_text(&work.captures, &a.timing, order).map_err(|e| analyze_error(&e))?;
    let expect = expect_text(&work.captures).map_err(|e| analyze_error(&e))?;
    Ok((captures, expect))
}

/// A folder name from what the user typed: lowercase letters, digits, `-` and `_`.
fn slug(text: &str) -> Option<String> {
    let mut s = String::new();
    for c in text.trim().to_lowercase().chars() {
        if c.is_ascii_alphanumeric() || c == '_' {
            s.push(c);
        } else if !s.ends_with('-') {
            s.push('-');
        }
    }
    let s = s.trim_matches('-').to_string();
    (!s.is_empty()).then_some(s)
}

/// Checks the YAML against the work's captures and labels, the same check as for a model folder (design 4.11):
/// the three files go into a temporary folder for `check_dir`. A definition that does not load is a result with
/// a problem; only captures that cannot be written out are an error, and a readable YAML whose required fields
/// are neither kept nor written in it (`missing_fields`).
pub fn check_work(work: &Work, yaml: &str) -> Result<CheckView, String> {
    static N: AtomicUsize = AtomicUsize::new(0);
    if let Ok(model) = files::yaml_to_json(yaml) {
        let typed: Vec<String> = model["fields"]
            .as_object()
            .map(|f| f.keys().cloned().collect())
            .unwrap_or_default();
        let kept = work.names.iter().map(|f| f.name.as_str());
        missing_fields(kept.chain(typed.iter().map(String::as_str)))?;
    }
    let (captures, expect) = data_files(work, yaml)?;
    let root = std::env::temp_dir().join(format!(
        "ir-ac-remote-check-{}-{}",
        std::process::id(),
        N.fetch_add(1, Ordering::SeqCst)
    ));
    let dir = root.join(slug(&work.meta.model).unwrap_or_else(|| "model".to_string()));
    let saved =
        save_model_folder(&dir, yaml, &captures, &expect, false).map_err(|e| save_error(&e));
    let view = saved.map(|_| models::check_folder_view(&dir));
    let _ = fs::remove_dir_all(&root);
    let mut view = view?;
    view.folder = work.id.clone();
    Ok(view)
}

/// The definition as the JSON text the device takes, after the core has loaded it.
pub fn model_text(yaml: &str) -> Result<String, String> {
    let json = files::yaml_to_json(yaml)?;
    let text = json.to_string();
    Model::load(&text).map_err(|e| format!("invalid: {e}"))?;
    Ok(text)
}

/// The intervals and carrier to send capture `index` again. A capture over `RAW_MAX` intervals cannot be sent.
pub fn replay_signal(work: &Work, index: usize) -> Result<(Vec<u32>, u32), String> {
    let cap = work
        .captures
        .get(index)
        .ok_or_else(|| format!("no_signal: there is no capture {index}"))?;
    if cap.us.len() > RAW_MAX {
        return Err(format!("too_long: {}", cap.us.len()));
    }
    let carrier = work
        .yaml
        .as_deref()
        .and_then(state_timing)
        .and_then(|t| t.get("carrier_hz").and_then(Value::as_u64))
        .and_then(|n| u32::try_from(n).ok())
        .unwrap_or(DEFAULT_CARRIER_HZ);
    Ok((cap.us.clone(), carrier))
}

/// The two folder names of a model, from the maker and the remote. Each needs a letter or a digit (A-Z, 0-9):
/// `folder_name: maker`, `folder_name: remote` or `folder_name: maker, remote` names the ones without.
pub fn folder_names(meta: &DraftMeta) -> Result<(String, String), String> {
    let name = |text: &str| slug(text).filter(|s| s.chars().any(|c| c.is_ascii_alphanumeric()));
    match (name(&meta.maker), name(&meta.remote)) {
        (Some(m), Some(r)) => Ok((m, r)),
        (None, Some(_)) => Err("folder_name: maker".to_string()),
        (Some(_), None) => Err("folder_name: remote".to_string()),
        (None, None) => Err("folder_name: maker, remote".to_string()),
    }
}

/// Where the model folder of the work goes under `dir`: `<maker>/<remote>` (design 4.8, step 7). `dir` must be an
/// absolute path (`not_absolute: <dir>`), so it never depends on the app's working folder.
pub fn save_target(dir: &Path, meta: &DraftMeta) -> Result<PathBuf, String> {
    if !dir.is_absolute() {
        return Err(format!("not_absolute: {}", dir.display()));
    }
    let (maker, remote) = folder_names(meta)?;
    Ok(dir.join(maker).join(remote))
}

/// Changes the maker and the remote of a work (they name its folder). Both must give a folder name.
pub fn set_names(work: &mut Work, maker: &str, remote: &str) -> Result<(), String> {
    let meta = DraftMeta {
        maker: maker.trim().to_string(),
        remote: remote.trim().to_string(),
        ..work.meta.clone()
    };
    folder_names(&meta)?;
    work.meta = meta;
    Ok(())
}

/// Writes `model.yaml`, `captures.txt` and `expect.txt` of the work under `dir`. An existing folder is refused
/// with `exists: <folder>` unless `overwrite`. Returns the folder.
pub fn save_work_model(work: &Work, dir: &Path, overwrite: bool) -> Result<PathBuf, String> {
    let target = save_target(dir, &work.meta)?;
    let yaml = work
        .yaml
        .as_deref()
        .ok_or_else(|| "no_draft: there is no YAML draft yet".to_string())?;
    let (captures, expect) = data_files(work, yaml)?;
    save_model_folder(&target, yaml, &captures, &expect, overwrite).map_err(|e| save_error(&e))?;
    Ok(target)
}

/// Saves the work `id` (in the app data folder `dir`) as a model folder under `root`. `yaml` is the editor's text
/// at the moment the user pressed "save": it becomes the work's YAML first, so a check that wrote an older text
/// late (two checks in reverse order, or a check after a field was kept) cannot change what is saved.
pub fn save_current(
    dir: &Path,
    id: &str,
    yaml: Option<String>,
    root: &Path,
    overwrite: bool,
) -> Result<PathBuf, String> {
    let mut work = load_work(dir, id)?;
    if let Some(y) = yaml.filter(|y| !y.trim().is_empty()) {
        if work.yaml.as_deref() != Some(y.as_str()) {
            work.yaml = Some(y);
            save_work(dir, &work)?;
        }
    }
    save_work_model(&work, root, overwrite)
}

#[cfg(test)]
mod tests {
    use super::*;
    use irdef_lib::analyze::{Encoding, NumericRange};
    use irdef_lib::files;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicUsize, Ordering};

    const ROOT: &str = env!("CARGO_MANIFEST_DIR");

    /// A fresh folder under the system temp folder (never the real app data folder).
    fn temp_dir() -> PathBuf {
        static N: AtomicUsize = AtomicUsize::new(0);
        let dir = std::env::temp_dir().join(format!(
            "ir-ac-authoring-test-{}-{}",
            std::process::id(),
            N.fetch_add(1, Ordering::SeqCst)
        ));
        let _ = fs::remove_dir_all(&dir);
        dir
    }

    fn strings(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    fn meta() -> DraftMeta {
        DraftMeta {
            model: "daikin-arc469a19".to_string(),
            maker: "Daikin".to_string(),
            remote: "ARC469A19".to_string(),
            ac: strings(&["AN22NKS-W"]),
            author: "test".to_string(),
        }
    }

    fn reference(file: &str) -> String {
        fs::read_to_string(format!("{ROOT}/../../models/daikin/arc469a19/{file}")).expect(file)
    }

    /// The ARC469A19 captures labeled from `expect.txt`, as the guide would have labeled them.
    fn arc_work() -> Work {
        let expects = files::parse_expect(&reference("expect.txt")).expect("expect");
        let captures = files::parse_captures(&reference("captures.txt"))
            .expect("captures")
            .into_iter()
            .map(|c| {
                let mut cap = LabeledCapture {
                    name: c.name.clone(),
                    us: c.us,
                    settings: BTreeMap::new(),
                    command: None,
                };
                for line in expects.iter().filter(|l| l.name == c.name) {
                    for (k, v) in &line.pairs {
                        let value = match k.as_str() {
                            "cmd" => {
                                cap.command = Some(v.clone());
                                continue;
                            }
                            "power" | "swing" | "odekake" | "streamer" | "kazenaisu" => {
                                SettingValue::Bool(v == "1")
                            }
                            "mode" | "fan" => SettingValue::Name(v.clone()),
                            _ => SettingValue::Int(v.parse().expect("number")),
                        };
                        cap.settings.insert(k.clone(), value);
                    }
                }
                cap
            })
            .collect();
        Work {
            id: "arc".to_string(),
            meta: meta(),
            captures,
            names: Vec::new(),
            yaml: None,
            guide: GuideSetup::default(),
        }
    }

    #[test]
    fn work_roundtrip() {
        let dir = temp_dir();
        let mut settings = BTreeMap::new();
        settings.insert("power".to_string(), SettingValue::Bool(true));
        settings.insert("mode".to_string(), SettingValue::Name("cool".to_string()));
        settings.insert("temp".to_string(), SettingValue::Int(26));
        let work = Work {
            id: "20261209-101500".to_string(),
            meta: meta(),
            captures: vec![
                LabeledCapture {
                    name: "01_power_on".to_string(),
                    us: vec![3400, 1700, 430, 1300, 430],
                    settings,
                    command: None,
                },
                LabeledCapture {
                    name: "02_cmd_clean".to_string(),
                    us: vec![3400, 1700, 430, 430, 430],
                    settings: BTreeMap::new(),
                    command: Some("clean".to_string()),
                },
            ],
            names: vec![FieldSuggestion {
                name: "temp".to_string(),
                frame: "B".to_string(),
                bit: 49,
                width: 7,
                encoding: Encoding::Linear {
                    scale: 2,
                    offset: 0,
                },
                range: Some(NumericRange {
                    min: 18,
                    max: 32,
                    per_mode: vec![("heat".to_string(), (14, 30))],
                    default: 26,
                }),
            }],
            yaml: Some("schema: 1\nmodel: x\n".to_string()),
            guide: GuideSetup {
                modes: strings(&["cool", "heat"]),
                ranges: vec![("cool".to_string(), 18, 32)],
                fan_levels: strings(&["auto", "1"]),
                extras: strings(&["streamer"]),
                step: 4,
            },
        };
        save_work(&dir, &work).expect("save");
        assert_eq!(load_work(&dir, &work.id).expect("load"), work);

        // Saving again replaces the file and leaves no temporary file behind.
        let mut second = work.clone();
        second.yaml = None;
        save_work(&dir, &second).expect("save again");
        assert_eq!(load_work(&dir, &work.id).expect("load"), second);
        let names: Vec<String> = fs::read_dir(dir.join("authoring"))
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names, vec![format!("{}.json", work.id)]);

        let list = list_works(&dir);
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].0, work.id);
        assert!(
            list[0].1.contains("Daikin") && list[0].1.contains("ARC469A19"),
            "{:?}",
            list[0]
        );

        // An id that is not a plain file name is refused, so nothing outside `authoring/` is read or written.
        assert!(load_work(&dir, "../settings").is_err());
        let mut bad = work.clone();
        bad.id = "../x".to_string();
        assert!(save_work(&dir, &bad).is_err());
        assert!(load_work(&dir, "missing").is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    fn count(steps: &[GuideStep], mode: &str) -> Vec<i64> {
        steps
            .iter()
            .filter(|s| s.settings.get("mode") == Some(&SettingValue::Name(mode.to_string())))
            .filter_map(|s| match s.settings.get("temp") {
                Some(SettingValue::Int(t)) => Some(*t),
                _ => None,
            })
            .collect()
    }

    #[test]
    fn guide_covers_temp_range() {
        let steps = guide_steps(
            &strings(&["auto", "cool", "heat", "dry", "fan"]),
            &[("cool".to_string(), 18, 32), ("heat".to_string(), 14, 30)],
            &strings(&["auto", "quiet", "1", "2"]),
            &strings(&["streamer"]),
        );
        let cool = count(&steps, "cool");
        let heat = count(&steps, "heat");
        assert_eq!(cool.len(), 15, "{cool:?}");
        assert_eq!(heat.len(), 17, "{heat:?}");
        assert_eq!(
            cool,
            (18..=32).collect::<Vec<_>>(),
            "from the lowest to the highest"
        );
        assert_eq!(heat, (14..=30).collect::<Vec<_>>());

        // The order of design 4.8: power, modes, temperatures, fan, swing, the model's own items, commands.
        let keys: Vec<&str> = steps.iter().map(|s| s.key.as_str()).collect();
        let first = |k: &str| {
            keys.iter()
                .position(|x| *x == k)
                .unwrap_or_else(|| panic!("{k} missing: {keys:?}"))
        };
        assert_eq!(keys[0], "author.step.power_on");
        assert_eq!(keys[1], "author.step.power_off");
        assert!(first("author.step.power_off") < first("author.step.mode"));
        assert!(first("author.step.mode") < first("author.step.temp"));
        assert!(first("author.step.temp") < first("author.step.fan"));
        assert!(first("author.step.fan") < first("author.step.swing_on"));
        assert!(first("author.step.swing_off") < first("author.step.extra_on"));
        assert_eq!(*keys.last().unwrap(), "author.step.command");
        assert_eq!(keys.iter().filter(|k| **k == "author.step.mode").count(), 5);
        assert_eq!(keys.iter().filter(|k| **k == "author.step.fan").count(), 4);
        // Every key is a dictionary key of the screen.
        assert!(keys.iter().all(|k| k.starts_with("author.step.")));
    }

    #[test]
    fn guide_skips_missing_modes() {
        let steps = guide_steps(
            &strings(&["cool", "dry"]),
            &[("cool".to_string(), 18, 20), ("heat".to_string(), 14, 30)],
            &[],
            &[],
        );
        let modes: Vec<&SettingValue> = steps
            .iter()
            .filter(|s| s.key == "author.step.mode")
            .map(|s| &s.settings["mode"])
            .collect();
        assert_eq!(
            modes,
            vec![
                &SettingValue::Name("cool".into()),
                &SettingValue::Name("dry".into())
            ]
        );
        let mentions = |m: &str| {
            steps
                .iter()
                .any(|s| s.settings.get("mode") == Some(&SettingValue::Name(m.to_string())))
        };
        assert!(
            !mentions("heat"),
            "heat is not a mode of this AC, so its range is ignored"
        );
        assert!(!mentions("auto") && !mentions("fan"));
        assert_eq!(count(&steps, "cool"), vec![18, 19, 20]);
        assert!(steps
            .iter()
            .all(|s| s.key != "author.step.fan" && s.key != "author.step.extra_on"));
    }

    #[test]
    fn check_draft_reports_rows() {
        let work = arc_work();
        let view = check_work(&work, &reference("model.yaml")).expect("check");
        assert_eq!(view.rows.len(), 73, "{:?}", view.problems);
        assert_eq!(view.captures, 73);
        assert!(view.passed && view.failures == 0, "{:?}", view.problems);
        assert!(view
            .rows
            .iter()
            .all(|r| r.wave.status == "ok" && r.rebuild.status == "ok"));
        assert_eq!(view.folder, work.id, "the temporary folder is not shown");

        // A definition that does not load is a check result with a problem, not an error of the command.
        let broken = check_work(&work, "model: [unclosed\n").expect("check");
        assert!(!broken.passed && !broken.problems.is_empty());
    }

    /// The ARC469A19 work with the five fields the guide finds, drafted.
    fn drafted_arc_work() -> Work {
        let mut work = arc_work();
        for name in ["power", "mode", "temp", "fan", "swing"] {
            let field = suggest(&work, name).unwrap_or_else(|e| panic!("{name}: {e}"));
            work = set_field(&work, field, None).expect("set");
        }
        work.yaml = Some(draft_work(&work).expect("draft"));
        work
    }

    #[test]
    fn draft_of_the_guided_fields_loads_and_shows_the_captured_range() {
        let work = drafted_arc_work();
        let yaml = work.yaml.clone().unwrap();
        model_text(&yaml).expect("the draft loads in the core");
        let temp = work.names.iter().find(|f| f.name == "temp").unwrap();
        let r = temp.range.as_ref().expect("a range to show the user");
        assert_eq!(
            (r.min, r.max, r.default),
            (25, 32, 26),
            "what the captures showed"
        );
        let a = analyze_work(&work).expect("analyze");
        assert!(a.problem.is_none(), "{:?}", a.problem);
        assert_eq!(
            a.frames.iter().map(|f| f.name.as_str()).collect::<Vec<_>>(),
            vec!["A", "B", "C"]
        );
        assert!(a.frames[2].command && !a.frames[0].command);
        assert_eq!(a.captures.len(), 73);
        assert_eq!(a.fixed.len(), 3);
        assert_eq!(a.checksums.len(), 3);

        // Widening the range (RT6c) goes into the YAML draft.
        let mut wide = temp.clone();
        wide.range = Some(NumericRange {
            min: 18,
            max: 32,
            per_mode: vec![("heat".into(), (14, 30))],
            default: 26,
        });
        let next = set_field(&work, wide, None).expect("widen");
        let json = files::yaml_to_json(next.yaml.as_deref().unwrap()).unwrap();
        assert_eq!(json["fields"]["temp"]["min"], 18);
        assert_eq!(
            json["fields"]["temp"]["ranges"]["heat"],
            serde_json::json!([14, 30])
        );
        let mut bad = temp.clone();
        bad.range = Some(NumericRange {
            min: 30,
            max: 18,
            per_mode: vec![],
            default: 26,
        });
        assert!(set_field(&work, bad, None)
            .unwrap_err()
            .starts_with("inconsistent:"));
    }

    #[test]
    fn a_suggestion_renamed_before_its_first_keep_renames_the_labels() {
        let mut base = arc_work();
        for name in ["power", "mode", "temp", "fan"] {
            let field = suggest(&base, name).unwrap_or_else(|e| panic!("{name}: {e}"));
            base = set_field(&base, field, None).expect("set");
        }
        let suggested = suggest(&base, "swing").expect("suggest swing");
        // The core requires power, mode, temp and fan by name, so an optional field is renamed.
        let mut renamed = suggested.clone();
        renamed.name = "louver".to_string();

        // The ARC469A19 captures also state items the guide does not ask for (kaimin, streamer, ...), so a draft
        // of the guided fields alone does not pass every row. The renamed work must check exactly like the one
        // that kept the suggested name.
        let kept = set_field(&base, suggested, None).expect("keep");
        let expected = check_work(&kept, &draft_work(&kept).expect("draft")).expect("check");
        let mentions = |v: &CheckView, name: &str| {
            v.rows.iter().any(|r| {
                r.expect
                    .message
                    .as_deref()
                    .is_some_and(|m| m.contains(&format!("{name}:")))
            })
        };
        assert!(!mentions(&expected, "swing"));

        // Without the setting key it was suggested for, the captures keep saying `swing`, which the model lacks.
        let lost = set_field(&base, renamed.clone(), None).expect("set");
        let lost_view = check_work(&lost, &draft_work(&lost).expect("draft")).expect("check");
        assert!(mentions(&lost_view, "swing"), "the bug the screen avoids");

        // The screen passes the suggested key as `replaces`: the labels follow the new name.
        let work = set_field(&base, renamed, Some("swing")).expect("rename");
        assert!(work
            .captures
            .iter()
            .all(|c| !c.settings.contains_key("swing")));
        assert!(work
            .captures
            .iter()
            .any(|c| c.settings.contains_key("louver")));
        assert!(work.names.iter().any(|f| f.name == "louver"));
        assert!(work.names.iter().all(|f| f.name != "swing"));
        let view = check_work(&work, &draft_work(&work).expect("draft")).expect("check");
        assert!(!mentions(&view, "louver") && !mentions(&view, "swing"));
        assert_eq!(
            (view.passed, view.failures, view.rows.len()),
            (expected.passed, expected.failures, expected.rows.len())
        );
        let status = |v: &CheckView| {
            v.rows
                .iter()
                .map(|r| {
                    (
                        r.wave.status.clone(),
                        r.rebuild.status.clone(),
                        r.expect.status.clone(),
                    )
                })
                .collect::<Vec<_>>()
        };
        assert_eq!(status(&view), status(&expected));
    }

    #[test]
    fn a_field_placed_on_fixed_bits_trims_them() {
        let work = drafted_arc_work();
        let json = files::yaml_to_json(work.yaml.as_deref().unwrap()).unwrap();
        // A bit the draft pins as fixed in frame B.
        let entry = json["frames"]["B"]["fixed"].as_array().unwrap()[0].clone();
        let byte = entry["byte"].as_u64().unwrap() as usize;
        let mask = entry.get("mask").and_then(|m| m.as_u64()).unwrap_or(0xFF) as u8;
        let bit = (0..8).find(|b| mask & (1 << b) != 0).unwrap();
        let field = FieldSuggestion {
            name: "my_flag".to_string(),
            frame: "B".to_string(),
            bit: byte * 8 + bit,
            width: 1,
            encoding: Encoding::Bool,
            range: None,
        };

        // Without the trim the core refuses the overlap.
        let mut raw = json.clone();
        raw["fields"]["my_flag"] =
            serde_json::json!({"type": "bool", "frame": "B", "bit": field.bit});
        assert!(
            Model::load(&raw.to_string()).is_err(),
            "the fixed bit overlaps the new field"
        );

        let next = set_field(&work, field.clone(), None).expect("place");
        let yaml = next.yaml.as_deref().unwrap();
        model_text(yaml).expect("the trimmed draft loads");
        let json = files::yaml_to_json(yaml).unwrap();
        let after = json["frames"]["B"]["fixed"]
            .as_array()
            .unwrap()
            .iter()
            .find(|e| e["byte"].as_u64() == Some(byte as u64))
            .map_or(0, |e| {
                e.get("mask").and_then(|m| m.as_u64()).unwrap_or(0xFF) as u8
            });
        assert_eq!(
            after & (1 << bit),
            0,
            "the bit under the field is no longer fixed"
        );

        // A rename moves the field, in the YAML and in the labels.
        let renamed = FieldSuggestion {
            name: "your_flag".to_string(),
            ..field
        };
        let next = set_field(&next, renamed, Some("my_flag")).expect("rename");
        let json = files::yaml_to_json(next.yaml.as_deref().unwrap()).unwrap();
        assert!(
            json["fields"].get("my_flag").is_none() && json["fields"].get("your_flag").is_some()
        );
        let mut renamed_temp = next
            .names
            .iter()
            .find(|f| f.name == "temp")
            .unwrap()
            .clone();
        renamed_temp.name = "temperature".to_string();
        let next = set_field(&next, renamed_temp, Some("temp")).expect("rename temp");
        assert!(next
            .captures
            .iter()
            .all(|c| !c.settings.contains_key("temp")));
        assert!(next
            .captures
            .iter()
            .any(|c| c.settings.contains_key("temperature")));

        // Trimming a hand-edited YAML does the same for fields typed into the editor.
        let t = trim_yaml(&serde_yaml::to_string(&raw).unwrap()).expect("trim");
        assert!(t.trimmed >= 1);
        model_text(&t.yaml).expect("loads after the trim");
    }

    /// A one-frame pulse-distance signal of `n` intervals: a header, then bits 0 and 1 in turn.
    fn pulses(n: usize) -> Vec<u32> {
        let mut us = vec![3400, 1700];
        while us.len() < n {
            let one = (us.len() / 2) % 2 == 0;
            us.push(430);
            if us.len() < n {
                us.push(if one { 1300 } else { 430 });
            }
        }
        us
    }

    fn signal(seq: u64, n: usize, truncated: bool) -> Captured {
        Captured {
            seq,
            us: pulses(n),
            truncated,
        }
    }

    #[test]
    fn captures_are_numbered_redone_by_label_and_cut_signals_refused() {
        let mut work = arc_work();
        work.captures.clear();
        let on: BTreeMap<String, SettingValue> =
            [("power".to_string(), SettingValue::Bool(true))].into();
        add_capture(
            &mut work,
            &signal(1, 9, false),
            Some(on.clone()),
            None,
            "power_on",
        )
        .unwrap();
        add_capture(
            &mut work,
            // Not the length of the state capture, so it is not taken for one.
            &signal(2, 13, false),
            None,
            Some("clean".to_string()),
            "cmd clean",
        )
        .unwrap();
        let names: Vec<&str> = work.captures.iter().map(|c| c.name.as_str()).collect();
        assert_eq!(names, vec!["01_power_on", "02_cmd_clean"]);
        assert_eq!(work.captures[1].command.as_deref(), Some("clean"));
        assert!(work.captures[1].settings.is_empty());

        // The same label again replaces the capture in its place.
        add_capture(
            &mut work,
            &signal(3, 11, false),
            Some(on.clone()),
            None,
            "power_on",
        )
        .unwrap();
        assert_eq!(work.captures.len(), 2);
        assert_eq!(
            (work.captures[0].name.as_str(), work.captures[0].us.len()),
            ("01_power_on", 11)
        );

        assert!(add_capture(
            &mut work,
            &signal(4, 4096, true),
            Some(on.clone()),
            None,
            "x"
        )
        .unwrap_err()
        .starts_with("truncated:"));
        let bad: BTreeMap<String, SettingValue> =
            [("Power".to_string(), SettingValue::Bool(true))].into();
        assert!(
            add_capture(&mut work, &signal(5, 9, false), Some(bad), None, "y")
                .unwrap_err()
                .starts_with("bad_name:")
        );
        assert_eq!(work.captures.len(), 2, "refused signals are not added");

        remove_capture(&mut work, 0).unwrap();
        add_capture(&mut work, &signal(6, 9, false), Some(on), None, "power_off").unwrap();
        assert_eq!(
            work.captures[1].name, "03_power_off",
            "numbers are not reused"
        );
        assert!(remove_capture(&mut work, 9).is_err());
    }

    #[test]
    fn replay_refuses_signals_over_the_raw_limit() {
        let mut work = arc_work();
        let (us, carrier) = replay_signal(&work, 0).expect("a normal capture");
        assert_eq!((us.len(), carrier), (work.captures[0].us.len(), 38000));
        work.captures[0].us = vec![500; RAW_MAX + 1];
        assert_eq!(
            replay_signal(&work, 0).unwrap_err(),
            format!("too_long: {}", RAW_MAX + 1)
        );
        assert!(replay_signal(&work, 999)
            .unwrap_err()
            .starts_with("no_signal:"));
    }

    #[test]
    fn buffer_keeps_received_signals_by_seq() {
        let b = CaptureBuffer::default();
        b.observe(
            "ir.captured",
            &serde_json::json!({"seq": 7, "us": [1, 2, 3], "truncated": false}),
        );
        b.observe(
            "ir.capture.ended",
            &serde_json::json!({"reason": "timeout"}),
        );
        b.observe("ir.captured", &serde_json::json!({"seq": 8}));
        assert_eq!(b.get(7).map(|c| c.us), Some(vec![1, 2, 3]));
        assert!(
            b.get(8).is_none(),
            "a notification without intervals is ignored"
        );
        for seq in 100..200 {
            b.observe("ir.captured", &serde_json::json!({"seq": seq, "us": [1]}));
        }
        assert!(
            b.get(7).is_none() && b.get(199).is_some(),
            "only the latest are kept"
        );
        b.clear();
        assert!(b.get(199).is_none());
    }

    #[test]
    fn save_target_and_errors_use_stable_codes() {
        let dir = temp_dir();
        let mut work = drafted_arc_work();
        work.meta.maker = "Daikin Industries".to_string();
        let folder = save_work_model(&work, &dir, false).expect("save");
        assert_eq!(folder, dir.join("daikin-industries").join("arc469a19"));
        assert!(folder.join("model.yaml").is_file() && folder.join("expect.txt").is_file());
        let again = save_work_model(&work, &dir, false).unwrap_err();
        assert!(again.starts_with("exists: "), "{again}");
        save_work_model(&work, &dir, true).expect("overwrite when asked");
        work.yaml = None;
        assert!(save_work_model(&work, &dir, true)
            .unwrap_err()
            .starts_with("no_draft:"));
        assert_eq!(
            analyze_error(&AnalyzeError::TooFewSignals(0)),
            "too_few_signals: 0"
        );
        let _ = fs::remove_dir_all(&dir);
    }

    fn named(code: &str, names: &str) -> String {
        format!("{code}: {names}; ")
    }

    #[test]
    fn a_capture_that_is_not_pulse_distance_is_refused_with_its_name() {
        let mut work = arc_work();
        work.captures.clear();
        let noise = Captured {
            seq: 1,
            us: vec![500; 41],
            truncated: false,
        };
        let e = add_capture(&mut work, &noise, Some(BTreeMap::new()), None, "power_on").unwrap_err();
        assert!(e.starts_with(&named("bad_capture", "01_power_on")), "{e}");
        assert!(e.contains("not_pulse_distance:"), "the English stays as the detail: {e}");
        assert!(work.captures.is_empty());
    }

    /// A two-frame state capture of the ARC469A19 (the remote sends one when "internal clean" is pressed while
    /// the AC runs).
    fn state_signal(work: &Work) -> Vec<u32> {
        work.captures
            .iter()
            .find(|c| c.command.is_none() && check_signal(&c.us) == Ok(2))
            .expect("a state capture of two frames")
            .us
            .clone()
    }

    #[test]
    fn a_state_signal_at_the_command_step_names_the_capture() {
        let mut work = arc_work();
        let n = work.captures.len();
        let state = Captured {
            seq: 1,
            us: state_signal(&work),
            truncated: false,
        };
        let e = add_capture(&mut work, &state, None, Some("clean".into()), "cmd_clean").unwrap_err();
        let next = work.captures.iter().filter_map(|c| split_name(&c.name).0).max().unwrap() + 1;
        assert!(e.starts_with(&named("command_is_state", &format!("{next:02}_cmd_clean"))), "{e}");
        assert!(e.contains("2 frames"), "{e}");
        assert_eq!(work.captures.len(), n, "the state signal is not added");

        // A one-frame command as long as a one-frame state is a real command (many remotes send full frames).
        let mut one = arc_work();
        one.captures.clear();
        let on: BTreeMap<String, SettingValue> = [("power".to_string(), SettingValue::Bool(true))].into();
        add_capture(&mut one, &signal(1, 33, false), Some(on), None, "power_on").unwrap();
        add_capture(&mut one, &signal(2, 33, false), None, Some("clean".into()), "cmd_clean")
            .expect("a one-frame command of the state's length is accepted");
        assert_eq!(one.captures.len(), 2);
        assert_eq!(one.captures[1].command.as_deref(), Some("clean"));

        // A work that already holds such a capture (recorded before this check) names it in the analysis.
        let mut old = arc_work();
        old.captures.push(LabeledCapture {
            name: "99_cmd_clean".to_string(),
            us: state_signal(&old),
            settings: BTreeMap::new(),
            command: Some("clean".to_string()),
        });
        let a = analyze_work(&old).expect("the rest still analyses");
        let problem = a.problem.expect("no draft from a state signal as a command");
        assert!(problem.starts_with(&named("command_is_state", "99_cmd_clean")), "{problem}");
        assert!(draft_text(&old, &[]).unwrap_err().starts_with("command_is_state: 99_cmd_clean;"));
    }

    #[test]
    fn one_bad_capture_is_named_instead_of_blocking_the_analysis_silently() {
        // Not a pulse-distance signal on its own.
        let mut work = arc_work();
        work.captures.push(LabeledCapture {
            name: "99_noise".to_string(),
            us: vec![500; 41],
            settings: BTreeMap::new(),
            command: None,
        });
        let e = analyze_work(&work).unwrap_err();
        assert!(e.starts_with(&named("bad_capture", "99_noise")), "{e}");
        assert!(suggest(&work, "temp").unwrap_err().starts_with("bad_capture: 99_noise;"));

        // A good signal on its own whose timing does not agree with the others: left out, the rest agree.
        let mut work = arc_work();
        let slow: Vec<u32> = work.captures[0].us.iter().map(|&u| u * 16 / 10).collect();
        work.captures.push(LabeledCapture {
            name: "99_slow".to_string(),
            us: slow,
            settings: BTreeMap::new(),
            command: None,
        });
        let e = analyze_work(&work).unwrap_err();
        assert!(e.starts_with(&named("timing_outlier", "99_slow")), "{e}");
        assert!(e.contains("not_pulse_distance:"), "{e}");
        work.captures.pop();
        analyze_work(&work).expect("without it the analysis works");
    }

    #[test]
    fn a_draft_or_check_without_the_required_fields_says_which() {
        let mut work = arc_work();
        assert_eq!(draft_work(&work).unwrap_err(), "missing_fields: power, mode, temp, fan");
        for name in ["power", "mode"] {
            let field = suggest(&work, name).unwrap();
            work = set_field(&work, field, None).unwrap();
        }
        assert_eq!(draft_work(&work).unwrap_err(), "missing_fields: temp, fan");

        // The check looks at the kept fields and at the fields written in the YAML.
        let mut model = files::yaml_to_json(&reference("model.yaml")).unwrap();
        model["fields"] = serde_json::json!({});
        let empty = serde_yaml::to_string(&model).unwrap();
        assert_eq!(check_work(&work, &empty).unwrap_err(), "missing_fields: temp, fan");
        assert_eq!(
            check_work(&arc_work(), &empty).unwrap_err(),
            "missing_fields: power, mode, temp, fan"
        );
        // Fields typed into the editor count, though they were never kept.
        assert!(check_work(&arc_work(), &reference("model.yaml")).is_ok());
    }

    #[test]
    fn folder_names_need_a_letter_or_a_digit() {
        assert_eq!(slug("Daikin Industries").as_deref(), Some("daikin-industries"));
        assert_eq!(slug("ダイキン Daikin").as_deref(), Some("daikin"));
        assert_eq!(slug("ARC469A19").as_deref(), Some("arc469a19"));
        assert_eq!(slug("ダイキン"), None);
        assert_eq!(slug("  -- "), None);
        assert_eq!(slug(""), None);

        let with = |maker: &str, remote: &str| DraftMeta {
            maker: maker.to_string(),
            remote: remote.to_string(),
            ..meta()
        };
        assert_eq!(folder_names(&with("ダイキン", "ARC469A19")).unwrap_err(), "folder_name: maker");
        assert_eq!(folder_names(&with("Daikin", "")).unwrap_err(), "folder_name: remote");
        assert_eq!(folder_names(&with("", "リモコン")).unwrap_err(), "folder_name: maker, remote");
        assert_eq!(folder_names(&with("__", "R-1")).unwrap_err(), "folder_name: maker");

        let dir = temp_dir();
        assert_eq!(
            save_target(&dir, &with("Daikin", "ARC469A19")).unwrap(),
            dir.join("daikin").join("arc469a19")
        );
        assert_eq!(
            save_target(Path::new("models"), &with("Daikin", "ARC469A19")).unwrap_err(),
            format!("not_absolute: {}", Path::new("models").display())
        );
        // No meaningless fallback folder any more.
        let mut work = drafted_arc_work();
        work.meta.maker = "ダイキン".to_string();
        assert_eq!(save_work_model(&work, &dir, false).unwrap_err(), "folder_name: maker");
        assert!(!dir.join("maker").exists());

        // A new work needs both names; an old one can have them changed.
        assert_eq!(new_work(&dir, with("ダイキン", "ARC469A19")).unwrap_err(), "folder_name: maker");
        assert_eq!(set_names(&mut work, "ダイキン", " ").unwrap_err(), "folder_name: maker, remote");
        assert_eq!(work.meta.maker, "ダイキン", "unchanged after a refusal");
        set_names(&mut work, " ダイキン Daikin ", "ARC469A19").unwrap();
        assert_eq!(work.meta.maker, "ダイキン Daikin");
        assert_eq!(
            save_work_model(&work, &dir, false).unwrap(),
            dir.join("daikin").join("arc469a19")
        );
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn save_writes_the_editors_yaml_not_an_older_check() {
        let dir = temp_dir();
        let root = temp_dir();
        let work = drafted_arc_work();
        let current = format!("{}\n# the editor's text\n", work.yaml.as_deref().unwrap());
        // A late check left an older text in the work file.
        save_work(&dir, &work).unwrap();
        let folder = save_current(&dir, &work.id, Some(current.clone()), &root, false).expect("save");
        assert_eq!(fs::read_to_string(folder.join("model.yaml")).unwrap(), current);
        assert_eq!(load_work(&dir, &work.id).unwrap().yaml.as_deref(), Some(current.as_str()));
        // Without the editor's text the work's own YAML is saved.
        let again = save_current(&dir, &work.id, None, &root, true).expect("save");
        assert_eq!(fs::read_to_string(again.join("model.yaml")).unwrap(), current);
        let _ = fs::remove_dir_all(&dir);
        let _ = fs::remove_dir_all(&root);
    }
}
