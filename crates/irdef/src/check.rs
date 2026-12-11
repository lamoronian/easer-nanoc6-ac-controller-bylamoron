//! The checks of design section 5.5 for one model folder (model.yaml + captures.txt + expect.txt).
use crate::ffi::Model;
use crate::files::{self, Capture, ExpectLine};
use serde_json::Value;
use std::collections::HashMap;
use std::fmt::Write as _;
use std::path::Path;

pub enum Outcome {
    Ok,
    Fail(String),
    Skip,
}

impl Outcome {
    fn cell(&self) -> &'static str {
        match self {
            Outcome::Ok => "ok",
            Outcome::Fail(_) => "FAIL",
            Outcome::Skip => "-",
        }
    }
    fn message(&self) -> Option<&str> {
        match self {
            Outcome::Fail(m) => Some(m),
            _ => None,
        }
    }
}

/// One capture: the result of each check.
pub struct Row {
    pub name: String,
    /// 2: the wave reads back to the capture's bytes.
    pub wave: Outcome,
    /// 3 (and 5 for commands): bytes -> state or command -> bytes.
    pub rebuild: Outcome,
    /// 3/5 on the wave side: bytes -> wave -> bytes.
    pub rewave: Outcome,
    /// 4: the state matches expect.txt (only the keys written).
    pub expect: Outcome,
}

impl Row {
    fn outcomes(&self) -> [(&'static str, &Outcome); 4] {
        [("wave", &self.wave), ("rebuild", &self.rebuild), ("rewave", &self.rewave), ("expect", &self.expect)]
    }
}

pub struct Report {
    pub model: String,
    pub captures: usize,
    pub expect: usize,
    pub rows: Vec<Row>,
    /// Failures that belong to no single capture (definition, files, expect lines naming no capture).
    pub problems: Vec<String>,
}

impl Report {
    pub fn failures(&self) -> usize {
        let in_rows = self.rows.iter().flat_map(|r| r.outcomes()).filter(|(_, o)| matches!(o, Outcome::Fail(_))).count();
        in_rows + self.problems.len()
    }

    pub fn passed(&self) -> bool {
        self.failures() == 0
    }

    /// The table and the final PASS/FAIL line.
    pub fn render(&self) -> String {
        let mut s = String::new();
        let _ = writeln!(s, "model {}", self.model);
        if !self.rows.is_empty() {
            let w = self.rows.iter().map(|r| r.name.chars().count()).max().unwrap_or(0).max("capture".len());
            let _ = writeln!(s, "{:<w$}  {:<5} {:<7} {:<6} expect", "capture", "wave", "rebuild", "rewave", w = w);
            for r in &self.rows {
                let _ = writeln!(
                    s,
                    "{:<w$}  {:<5} {:<7} {:<6} {}",
                    r.name,
                    r.wave.cell(),
                    r.rebuild.cell(),
                    r.rewave.cell(),
                    r.expect.cell(),
                    w = w
                );
            }
        }
        for r in &self.rows {
            for (check, o) in r.outcomes() {
                if let Some(m) = o.message() {
                    let _ = writeln!(s, "  {}: {check}: {m}", r.name);
                }
            }
        }
        for p in &self.problems {
            let _ = writeln!(s, "  {p}");
        }
        if self.passed() {
            let _ = writeln!(s, "PASS {} captures={} expect={}", self.model, self.captures, self.expect);
        } else {
            let _ = writeln!(s, "FAIL {} {} failures", self.model, self.failures());
        }
        s
    }
}

fn same_hex(a: &str, b: &str) -> bool {
    a.eq_ignore_ascii_case(b)
}

/// Check 4 for one expected key. `decoded` is the JSON the core returned for the capture.
fn expect_one(decoded: &Value, key: &str, want: &str) -> Result<(), String> {
    let command = decoded.get("command").and_then(Value::as_str);
    if key == "cmd" {
        return match command {
            Some(c) if c == want => Ok(()),
            Some(c) => Err(format!("cmd: expected {want}, got {c}")),
            None => Err(format!("cmd: expected {want}, but the capture decodes as a state")),
        };
    }
    if command.is_some() {
        return Err(format!("{key}: expected {want}, but the capture decodes as a command"));
    }
    let Some(actual) = decoded.get(key) else {
        return Err(format!("{key}: expected {want}, but the state has no such item"));
    };
    let ok = match actual {
        Value::Bool(b) => match want {
            "1" | "true" => *b,
            "0" | "false" => !*b,
            _ => false,
        },
        Value::Number(n) => want.parse::<i64>().ok().map_or(false, |w| n.as_i64() == Some(w)),
        Value::String(s) => s == want,
        _ => false,
    };
    if ok {
        Ok(())
    } else {
        Err(format!("{key}: expected {want}, got {actual}"))
    }
}

fn check_capture(model: &Model, cap: &Capture, expects: &[&ExpectLine]) -> Row {
    // 2: wave -> bytes, compared with the capture's bytes.
    let wave = match model.decode_wave(&cap.us) {
        Ok(hex) if same_hex(&hex, &cap.frames_hex) => Outcome::Ok,
        Ok(hex) => Outcome::Fail(format!("bytes differ: wave={hex} capture={}", cap.frames_hex)),
        Err(e) => Outcome::Fail(e),
    };

    // 3 (state) / 5 (command): bytes -> state or command -> bytes.
    let mut decoded: Option<Value> = None;
    let rebuild = match model.decode_frames(&cap.frames_hex) {
        Err(e) => Outcome::Fail(e),
        Ok(json) => match serde_json::from_str::<Value>(&json) {
            Err(e) => Outcome::Fail(format!("internal: core returned invalid JSON: {e}")),
            Ok(v) => {
                let rebuilt = match v.get("command").and_then(Value::as_str) {
                    Some(name) => model.encode_command(name),
                    None => model.encode_state(&json),
                };
                decoded = Some(v);
                match rebuilt {
                    Ok(hex) if same_hex(&hex, &cap.frames_hex) => Outcome::Ok,
                    Ok(hex) => Outcome::Fail(format!("bytes differ: rebuilt={hex} capture={}", cap.frames_hex)),
                    Err(e) => Outcome::Fail(e),
                }
            }
        },
    };

    // bytes -> wave -> bytes.
    let rewave = match model.encode_wave(&cap.frames_hex).and_then(|us| model.decode_wave(&us)) {
        Ok(hex) if same_hex(&hex, &cap.frames_hex) => Outcome::Ok,
        Ok(hex) => Outcome::Fail(format!("bytes differ: rewave={hex} capture={}", cap.frames_hex)),
        Err(e) => Outcome::Fail(e),
    };

    // 4: expected values (only the keys written).
    let expect = if expects.is_empty() {
        Outcome::Skip
    } else if let Some(v) = &decoded {
        let errs: Vec<String> = expects
            .iter()
            .flat_map(|l| l.pairs.iter())
            .filter_map(|(k, want)| expect_one(v, k, want).err())
            .collect();
        if errs.is_empty() {
            Outcome::Ok
        } else {
            Outcome::Fail(errs.join("; "))
        }
    } else {
        Outcome::Fail("the capture could not be decoded".to_string())
    };

    Row { name: cap.name.clone(), wave, rebuild, rewave, expect }
}

fn folder_name(dir: &Path) -> String {
    let abs = std::fs::canonicalize(dir).unwrap_or_else(|_| dir.to_path_buf());
    abs.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "model".to_string())
}

/// Checks the model folder `dir` (check 1, then 2-5 for every capture).
pub fn check_dir(dir: &Path) -> Report {
    let mut report =
        Report { model: folder_name(dir), captures: 0, expect: 0, rows: Vec::new(), problems: Vec::new() };

    // 1: the definition loads without errors.
    let json = match files::read_text(&dir.join("model.yaml")).and_then(|t| files::yaml_to_json(&t)) {
        Ok(v) => v,
        Err(e) => {
            report.problems.push(format!("definition: {e}"));
            return report;
        }
    };
    if let Some(name) = json.get("model").and_then(Value::as_str) {
        report.model = name.to_string();
    }
    let model = match Model::load(&json.to_string()) {
        Ok(m) => m,
        Err(e) => {
            report.problems.push(format!("definition: {e}"));
            return report;
        }
    };

    let captures = match files::read_text(&dir.join("captures.txt")).and_then(|t| files::parse_captures(&t)) {
        Ok(c) => c,
        Err(e) => {
            report.problems.push(e);
            return report;
        }
    };
    let expect_path = dir.join("expect.txt");
    let expect_lines = if expect_path.is_file() {
        match files::read_text(&expect_path).and_then(|t| files::parse_expect(&t)) {
            Ok(l) => l,
            Err(e) => {
                report.problems.push(e);
                return report;
            }
        }
    } else {
        Vec::new()
    };
    report.captures = captures.len();
    report.expect = expect_lines.len();

    let mut by_name: HashMap<&str, Vec<&ExpectLine>> = HashMap::new();
    for l in &expect_lines {
        by_name.entry(l.name.as_str()).or_default().push(l);
    }
    for l in &expect_lines {
        if !captures.iter().any(|c| c.name == l.name) {
            report.problems.push(format!("expect: no capture is named '{}'", l.name));
        }
    }
    for cap in &captures {
        let expects = by_name.get(cap.name.as_str()).map(Vec::as_slice).unwrap_or(&[]);
        report.rows.push(check_capture(&model, cap, expects));
    }
    report
}
