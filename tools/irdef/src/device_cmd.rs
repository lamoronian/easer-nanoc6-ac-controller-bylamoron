//! `irdef device <port> <sub>`: parses the sub-command, asks for confirmation, calls `irdef_lib::device::api` and prints.
use irdef_lib::device::{api, CallError, Rpc, Transport};
use irdef_lib::files;
use serde_json::Value;
use std::io::Write;
use std::path::Path;

pub enum Sub {
    Info,
    /// The definition text to send (JSON).
    ModelPut(String),
    ModelGet,
    ModelErase,
    Get,
    Set(Vec<(String, Value)>),
    Command(String),
    Pairing,
    Decommission,
    RegenCode,
    ResetState,
    EraseAll,
    Reboot,
}

/// Parses the words after the port. Reads the model file for `model-put`.
pub fn parse_sub(args: &[String]) -> Result<Sub, String> {
    let Some((name, rest)) = args.split_first() else {
        return Err("missing sub-command".into());
    };
    let no_args = |s: Sub| if rest.is_empty() { Ok(s) } else { Err(format!("'{name}' takes no arguments")) };
    match name.as_str() {
        "info" => no_args(Sub::Info),
        "model-get" => no_args(Sub::ModelGet),
        "model-erase" => no_args(Sub::ModelErase),
        "get" => no_args(Sub::Get),
        "pairing" => no_args(Sub::Pairing),
        "decommission" => no_args(Sub::Decommission),
        "regen-code" => no_args(Sub::RegenCode),
        "reset-state" => no_args(Sub::ResetState),
        "erase-all" => no_args(Sub::EraseAll),
        "reboot" => no_args(Sub::Reboot),
        "model-put" => match rest {
            [path] => Ok(Sub::ModelPut(load_model_text(Path::new(path))?)),
            _ => Err("usage: model-put <model.yaml|model.json>".into()),
        },
        "command" => match rest {
            [cmd] => Ok(Sub::Command(cmd.clone())),
            _ => Err("usage: command <name>".into()),
        },
        "set" => {
            if rest.is_empty() {
                return Err("usage: set <field>=<value>...".into());
            }
            let mut fields = Vec::new();
            for kv in rest {
                let (k, v) = kv.split_once('=').filter(|(k, _)| !k.is_empty()).ok_or(format!("expected <field>=<value>, got '{kv}'"))?;
                fields.push((k.to_string(), parse_value(v)));
            }
            Ok(Sub::Set(fields))
        }
        other => Err(format!("unknown sub-command '{other}'")),
    }
}

/// `true`/`false` become booleans, whole numbers become integers, anything else stays a string.
fn parse_value(s: &str) -> Value {
    match s {
        "true" => Value::Bool(true),
        "false" => Value::Bool(false),
        _ => s.parse::<i64>().map(Value::from).unwrap_or_else(|_| Value::String(s.to_string())),
    }
}

/// The definition as JSON text: YAML is converted like `irdef convert` does (compact, to keep it small).
fn load_model_text(path: &Path) -> Result<String, String> {
    let text = files::read_text(path)?;
    let is_yaml = matches!(path.extension().and_then(|e| e.to_str()), Some("yaml" | "yml"));
    if is_yaml {
        let v = files::yaml_to_json(&text)?;
        serde_json::to_string(&v).map_err(|e| format!("internal: {e}"))
    } else {
        serde_json::from_str::<Value>(&text).map_err(|e| format!("{}: not valid JSON: {e}", path.display()))?;
        Ok(text)
    }
}

pub struct Opts {
    pub verbose: bool,
}

/// The question to ask before a sub-command that destroys data or reboots, if it needs one.
fn confirm_prompt(sub: &Sub) -> Option<&'static str> {
    Some(match sub {
        Sub::ModelErase => "Erase the model definition and the saved AC state? The device reboots.",
        Sub::ResetState => "Reset the saved AC state to the defaults?",
        Sub::EraseAll => "Erase everything (AC state, model definition and the Matter registration)? The device reboots.",
        Sub::Decommission => "Remove the Matter registration? Remove the accessory from Apple Home first. The device reboots.",
        Sub::RegenCode => "Generate a new pairing code? The device reboots.",
        Sub::Reboot => "Reboot the device?",
        _ => return None,
    })
}

/// Runs one sub-command. `confirm` is asked for the destructive ones and returns whether to go on.
pub fn run<T: Transport>(
    t: &mut T,
    sub: &Sub,
    opts: &Opts,
    out: &mut dyn Write,
    confirm: &mut dyn FnMut(&str) -> bool,
) -> Result<(), String> {
    if let Some(q) = confirm_prompt(sub) {
        if !confirm(q) {
            return Err("cancelled".into());
        }
    }
    let mut rpc = Rpc::new(t, opts.verbose);
    let r = match sub {
        Sub::Info => api::info(&mut rpc),
        Sub::ModelPut(text) => api::model_put(&mut rpc, text, &mut |_, _| {}),
        Sub::ModelGet => {
            let json_text = api::model_get(&mut rpc).map_err(|e| e.to_string())?;
            return writeln!(out, "{json_text}").map_err(|e| e.to_string());
        }
        Sub::ModelErase => api::model_erase(&mut rpc),
        Sub::Get => api::ac_get(&mut rpc),
        Sub::Set(fields) => {
            let params: serde_json::Map<String, Value> = fields.iter().cloned().collect();
            api::ac_set(&mut rpc, Value::Object(params))
        }
        Sub::Command(name) => api::ac_command(&mut rpc, name),
        Sub::Pairing => return pairing(&mut rpc, out),
        Sub::Decommission => api::matter_decommission(&mut rpc),
        Sub::RegenCode => api::matter_regen_code(&mut rpc),
        Sub::ResetState => api::ac_reset(&mut rpc),
        Sub::EraseAll => api::device_erase_all(&mut rpc),
        Sub::Reboot => api::reboot(&mut rpc),
    }
    .map_err(|e: CallError| e.to_string())?;
    print_json(out, &r)
}

fn print_json(out: &mut dyn Write, v: &Value) -> Result<(), String> {
    let text = serde_json::to_string_pretty(v).map_err(|e| format!("internal: {e}"))?;
    writeln!(out, "{text}").map_err(|e| e.to_string())
}

/// The one place that shows the pairing code: the user asked for it with `irdef device <port> pairing`.
fn pairing<T: Transport>(rpc: &mut Rpc<T>, out: &mut dyn Write) -> Result<(), String> {
    let code = api::matter_code(rpc).map_err(|e| e.to_string())?;
    let qr = qrcode::QrCode::new(code.qr.as_bytes()).map_err(|e| format!("cannot render the QR code: {e}"))?;
    let art = qr.render::<qrcode::render::unicode::Dense1x2>().quiet_zone(true).build();
    writeln!(out, "Manual pairing code: {}\n\n{art}\n{}", code.manual, code.qr).map_err(|e| e.to_string())
}

/// Prints the error (if any) and returns the process exit code.
pub fn report(result: Result<(), String>, err: &mut dyn Write) -> u8 {
    match result {
        Ok(()) => 0,
        Err(m) => {
            let _ = writeln!(err, "error: {m}");
            1
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::collections::VecDeque;
    use std::io;
    use std::time::Duration;

    /// A fake device: `responder` gets each request and returns the lines the device would print back.
    struct Fake<F: FnMut(&Value) -> Vec<String>> {
        responder: F,
        inbox: VecDeque<String>,
        requests: Vec<Value>,
    }

    impl<F: FnMut(&Value) -> Vec<String>> Fake<F> {
        fn new(responder: F) -> Self {
            Fake { responder, inbox: VecDeque::new(), requests: Vec::new() }
        }
    }

    impl<F: FnMut(&Value) -> Vec<String>> Transport for Fake<F> {
        fn send_line(&mut self, line: &str) -> io::Result<()> {
            let req: Value = serde_json::from_str(line).expect("request is JSON");
            self.inbox.extend((self.responder)(&req));
            self.requests.push(req);
            Ok(())
        }
        fn read_line(&mut self, _timeout: Duration) -> io::Result<Option<String>> {
            Ok(self.inbox.pop_front())
        }
    }

    fn ok(req: &Value, result: Value) -> String {
        json!({"id": req["id"], "result": result}).to_string()
    }

    fn run_sub<T: Transport>(t: &mut T, sub: Sub) -> (Result<(), String>, String) {
        let mut out = Vec::new();
        let r = run(t, &sub, &Opts { verbose: false }, &mut out, &mut |_| true);
        (r, String::from_utf8(out).unwrap())
    }

    #[test]
    fn info_prints_result() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"name": "ir_ac", "version": "0.0.1", "model": {"present": false}}))]);
        let (r, out) = run_sub(&mut dev, Sub::Info);
        r.unwrap();
        assert_eq!(dev.requests[0]["method"], "system.info");
        let shown: Value = serde_json::from_str(&out).unwrap();
        assert_eq!(shown["name"], "ir_ac");
        assert_eq!(shown["model"]["present"], false);
    }

    #[test]
    fn skips_log_lines() {
        let mut dev = Fake::new(|req| {
            vec![
                "[I] boot log line".to_string(),
                "{not json at all".to_string(),
                json!({"id": 999, "result": {"name": "someone else"}}).to_string(),
                ok(req, json!({"name": "ir_ac"})),
            ]
        });
        let (r, out) = run_sub(&mut dev, Sub::Info);
        r.unwrap();
        assert!(out.contains("ir_ac") && !out.contains("someone else"), "{out}");
    }

    #[test]
    fn model_put_sends_the_text() {
        let text = "{\"model\":\"x\"}".to_string();
        let crc = crc32fast::hash(text.as_bytes());
        let mut dev = Fake::new(|req| {
            let result = match req["method"].as_str().unwrap() {
                "model.commit" => json!({"saved": true, "size": text.len(), "crc32": crc, "rebooting": true}),
                _ => json!({}),
            };
            vec![ok(req, result)]
        });
        let (r, out) = run_sub(&mut dev, Sub::ModelPut(text.clone()));
        r.unwrap();
        assert!(out.contains("rebooting"), "{out}");
        assert_eq!(dev.requests[1]["params"]["data"], text);
    }

    #[test]
    fn error_response_is_error() {
        let mut dev = Fake::new(|req| vec![json!({"id": req["id"], "error": {"code": -32000, "message": "no_model: nothing here"}}).to_string()]);
        let (r, out) = run_sub(&mut dev, Sub::Get);
        assert!(out.is_empty());
        let mut err = Vec::new();
        assert_eq!(report(r, &mut err), 1);
        assert!(String::from_utf8(err).unwrap().contains("no_model: nothing here"));
    }

    #[test]
    fn pairing_prints_code() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"manual": "00000000000", "qr": "MT:TEST"}))]);
        let (r, out) = run_sub(&mut dev, Sub::Pairing);
        r.unwrap();
        assert!(out.contains("00000000000"), "{out}");
        assert!(out.lines().count() > 10, "the QR code should span several lines:\n{out}");
    }

    #[test]
    fn set_values_are_typed() {
        let fields = parse_sub(&["set".into(), "power=true".into(), "temp=24".into(), "mode=cool".into()]).ok().unwrap();
        let mut dev = Fake::new(|req| vec![ok(req, json!({"state": {}}))]);
        run_sub(&mut dev, fields).0.unwrap();
        assert_eq!(dev.requests[0]["params"], json!({"power": true, "temp": 24, "mode": "cool"}));
    }

    #[test]
    fn set_fan_number_goes_out_as_an_integer() {
        // The CLI does not know field types, so `fan=3` is the number 3; the firmware turns a number into the
        // enum value named "3" (and still accepts the string "3").
        let sub = parse_sub(&["set".into(), "fan=3".into()]).ok().unwrap();
        let mut dev = Fake::new(|req| vec![ok(req, json!({"state": {}}))]);
        run_sub(&mut dev, sub).0.unwrap();
        assert_eq!(dev.requests[0]["params"], json!({"fan": 3}));
    }

    #[test]
    fn missing_reply_is_failure() {
        for sub in [Sub::Reboot, Sub::EraseAll, Sub::Decommission, Sub::ModelErase, Sub::RegenCode] {
            let mut silent = Fake::new(|_| vec![]);
            let (r, out) = run_sub(&mut silent, sub);
            let mut err = Vec::new();
            assert_eq!(report(r, &mut err), 1);
            assert!(out.is_empty());
            let err = String::from_utf8(err).unwrap();
            assert!(err.contains("may not have happened") && err.contains("info"), "{err}");
        }
    }

    #[test]
    fn reboot_reply_is_success() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"rebooting": true}))]);
        let (r, out) = run_sub(&mut dev, Sub::Reboot);
        r.unwrap();
        assert_eq!(dev.requests[0]["params"], json!({"confirm": true}));
        assert!(out.contains("rebooting"));
    }

    #[test]
    fn declined_confirmation_sends_nothing() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({}))]);
        let mut out = Vec::new();
        let r = run(&mut dev, &Sub::EraseAll, &Opts { verbose: false }, &mut out, &mut |_| false);
        assert!(r.is_err());
        assert!(dev.requests.is_empty());
    }
}
