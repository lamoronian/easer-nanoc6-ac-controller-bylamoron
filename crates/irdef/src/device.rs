//! JSON-RPC (one JSON object per line) to the firmware over USB serial. The transport is a trait so that the
//! callers can be tested against a fake device. `Rpc` owns its transport, so a long-lived worker can keep the port.
use serde_json::{json, Value};
use std::fmt;
use std::io::{self, Read, Write};
use std::time::{Duration, Instant};

use crate::mask::mask_codes;

/// Largest `data` (raw bytes) of one `model.chunk`; the firmware refuses more than 768.
const CHUNK_MAX: usize = 768;
/// Largest escaped `data` text we send, so that the whole request line stays under the firmware's 2048-byte line limit.
const DATA_ESCAPED_MAX: usize = 1800;
const TIMEOUT_DEFAULT: Duration = Duration::from_secs(5);
const TIMEOUT_COMMIT: Duration = Duration::from_secs(10);
/// `model.get` replies are up to ~32 KB.
const TIMEOUT_MODEL_GET: Duration = Duration::from_secs(20);

pub trait Transport {
    fn send_line(&mut self, line: &str) -> io::Result<()>;
    /// The next line without its line ending, or `None` when nothing arrived within `timeout`.
    fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>>;
}

/// A borrowed transport is a transport, so a caller can lend its port to an `Rpc` for a while.
impl<T: Transport + ?Sized> Transport for &mut T {
    fn send_line(&mut self, line: &str) -> io::Result<()> {
        (**self).send_line(line)
    }
    fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>> {
        (**self).read_line(timeout)
    }
}

#[derive(Debug)]
pub enum CallError {
    /// The device answered with an error object (or with a reply we cannot accept).
    Device(String),
    Timeout,
    Io(io::Error),
}

impl fmt::Display for CallError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            CallError::Device(m) => write!(f, "{m}"),
            CallError::Timeout => write!(f, "no reply from the device (timed out); the operation may not have happened - check with `irdef device <port> info`"),
            CallError::Io(e) => write!(f, "serial I/O error before a reply: {e}; the operation may not have happened - check with `irdef device <port> info`"),
        }
    }
}

/// A line from the device that is not the reply to a call.
#[derive(Debug, Clone, PartialEq)]
pub enum Incoming {
    /// A log line (it did not start with `{`), with pairing codes masked.
    Log(String),
    /// A notification object (`{"method": ..., "params": ...}` without an `id`).
    Notify { method: String, params: Value },
}

pub struct Rpc<T: Transport> {
    t: T,
    next_id: u64,
    verbose: bool,
    incoming: Option<Box<dyn FnMut(Incoming) + Send>>,
}

impl<T: Transport> Rpc<T> {
    pub fn new(t: T, verbose: bool) -> Self {
        Rpc { t, next_id: 1, verbose, incoming: None }
    }

    pub fn transport(&self) -> &T {
        &self.t
    }

    pub fn transport_mut(&mut self) -> &mut T {
        &mut self.t
    }

    pub fn into_transport(self) -> T {
        self.t
    }

    /// Where log lines and notifications go while a call waits and while `pump` runs.
    pub fn set_incoming(&mut self, f: Box<dyn FnMut(Incoming) + Send>) {
        self.incoming = Some(f);
    }

    /// Reads one line without waiting for a reply and hands it to the incoming callback (use it while idle).
    /// A reply line (it has an `id`) is dropped: nobody is waiting for it.
    pub fn pump(&mut self, timeout: Duration) -> io::Result<()> {
        if let Some(raw) = self.t.read_line(timeout)? {
            self.classify(raw.trim());
        }
        Ok(())
    }

    /// Passes a log line or a notification to the callback and returns `None`; returns the object of a reply.
    fn classify(&mut self, text: &str) -> Option<Value> {
        if text.is_empty() {
            return None;
        }
        let parsed = if text.starts_with('{') { serde_json::from_str::<Value>(text).ok() } else { None };
        let Some(v) = parsed else {
            self.deliver(Incoming::Log(mask_codes(text)));
            return None;
        };
        let is_reply = !v["id"].is_null() || v.get("error").is_some();
        if is_reply {
            return Some(v);
        }
        if let Some(method) = v["method"].as_str() {
            let params = v.get("params").cloned().unwrap_or(Value::Null);
            self.deliver(Incoming::Notify { method: method.to_string(), params });
        }
        None
    }

    fn deliver(&mut self, item: Incoming) {
        if self.verbose {
            if let Incoming::Log(text) = &item {
                eprintln!("[device] {text}");
            }
        }
        if let Some(f) = self.incoming.as_mut() {
            f(item);
        }
    }

    /// Sends one request and waits for the reply with the same `id`. Log lines and notifications that arrive
    /// meanwhile go to the incoming callback; replies to other ids are skipped.
    pub fn call(&mut self, method: &str, params: Value, timeout: Duration) -> Result<Value, CallError> {
        let id = self.next_id;
        self.next_id += 1;
        let line = json!({"id": id, "method": method, "params": params}).to_string();
        self.t.send_line(&line).map_err(CallError::Io)?;
        let deadline = Instant::now() + timeout;
        loop {
            let left = deadline.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return Err(CallError::Timeout);
            }
            let Some(raw) = self.t.read_line(left).map_err(CallError::Io)? else {
                return Err(CallError::Timeout);
            };
            let Some(v) = self.classify(raw.trim()) else {
                continue;
            };
            // An error without an id means the device could not even read our line (parse error, too long).
            let ours = v["id"] == json!(id) || (v["id"].is_null() && v.get("error").is_some());
            if !ours {
                continue;
            }
            if let Some(e) = v.get("error") {
                let msg = e["message"].as_str().unwrap_or("unknown error");
                return Err(CallError::Device(msg.to_string()));
            }
            return Ok(v.get("result").cloned().unwrap_or(Value::Null));
        }
    }
}

/// The Matter pairing code. `Debug` never shows it.
#[derive(Clone, PartialEq)]
pub struct PairingCode {
    pub manual: String,
    pub qr: String,
}

impl fmt::Debug for PairingCode {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "PairingCode {{ <hidden> }}")
    }
}

/// One function per firmware method. Methods that need `confirm: true` get it here.
pub mod api {
    use super::*;

    pub fn info<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("system.info", json!({}), TIMEOUT_DEFAULT)
    }

    /// Sends a model definition (JSON text) in chunks and checks the device's commit reply. `progress` gets
    /// (bytes sent, total bytes) after each chunk.
    pub fn model_put<T: Transport>(rpc: &mut Rpc<T>, text: &str, progress: &mut dyn FnMut(usize, usize)) -> Result<Value, CallError> {
        let crc = crc32fast::hash(text.as_bytes());
        rpc.call("model.begin", json!({"size": text.len(), "crc32": crc}), TIMEOUT_DEFAULT)?;
        let mut offset = 0;
        for chunk in split_chunks(text) {
            rpc.call("model.chunk", json!({"offset": offset, "data": chunk}), TIMEOUT_DEFAULT)?;
            offset += chunk.len();
            progress(offset, text.len());
        }
        let r = rpc.call("model.commit", json!({}), TIMEOUT_COMMIT)?;
        if r["saved"] != json!(true) || r["crc32"] != json!(crc) || r["size"] != json!(text.len()) {
            return Err(CallError::Device(format!(
                "the device did not confirm the stored definition (reply: {r}); check with `irdef device <port> info`"
            )));
        }
        Ok(r)
    }

    /// The stored definition as JSON text, checked against the CRC32 the device reported.
    pub fn model_get<T: Transport>(rpc: &mut Rpc<T>) -> Result<String, CallError> {
        let r = rpc.call("model.get", json!({}), TIMEOUT_MODEL_GET)?;
        let json_text = r["json"].as_str().ok_or_else(|| CallError::Device("bad reply: no 'json' string".into()))?;
        if r["crc32"].as_u64() != Some(crc32fast::hash(json_text.as_bytes()) as u64) {
            return Err(CallError::Device("the received definition does not match the CRC32 the device reported".into()));
        }
        Ok(json_text.to_string())
    }

    pub fn model_erase<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("model.erase", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    pub fn ac_get<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("ac.get", json!({}), TIMEOUT_DEFAULT)
    }

    /// `change` is a JSON object of fields to change.
    pub fn ac_set<T: Transport>(rpc: &mut Rpc<T>, change: Value) -> Result<Value, CallError> {
        rpc.call("ac.set", change, TIMEOUT_DEFAULT)
    }

    pub fn ac_send<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("ac.send", json!({}), TIMEOUT_DEFAULT)
    }

    pub fn ac_command<T: Transport>(rpc: &mut Rpc<T>, name: &str) -> Result<Value, CallError> {
        rpc.call("ac.command", json!({"name": name}), TIMEOUT_DEFAULT)
    }

    pub fn ac_reset<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("ac.reset", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    pub fn matter_status<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("matter.status", json!({}), TIMEOUT_DEFAULT)
    }

    pub fn matter_code<T: Transport>(rpc: &mut Rpc<T>) -> Result<PairingCode, CallError> {
        let r = rpc.call("matter.code", json!({}), TIMEOUT_DEFAULT)?;
        let manual = r["manual"].as_str().ok_or_else(|| CallError::Device("bad reply: no 'manual' code".into()))?;
        let qr = r["qr"].as_str().ok_or_else(|| CallError::Device("bad reply: no 'qr' string".into()))?;
        Ok(PairingCode { manual: manual.to_string(), qr: qr.to_string() })
    }

    pub fn matter_decommission<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("matter.decommission", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    pub fn matter_regen_code<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("matter.regen_code", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    pub fn device_erase_all<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("device.erase_all", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    pub fn reboot<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("system.reboot", json!({"confirm": true}), TIMEOUT_DEFAULT)
    }

    /// Starts capturing raw signals (works with or without a model on the device). The device then sends
    /// `ir.captured` notifications and, at the end, `ir.capture.ended`. `timeout_s` is 1..=3600.
    pub fn capture_start<T: Transport>(rpc: &mut Rpc<T>, timeout_s: u32) -> Result<Value, CallError> {
        rpc.call("ir.capture.start", json!({"timeout_s": timeout_s}), TIMEOUT_DEFAULT)
    }

    /// Stops the capture. The reply is `{active: false, count}`.
    pub fn capture_stop<T: Transport>(rpc: &mut Rpc<T>) -> Result<Value, CallError> {
        rpc.call("ir.capture.stop", json!({}), TIMEOUT_DEFAULT)
    }

    /// Sends one raw signal (`us` starts with a mark and alternates mark / space, 1..=1024 values) with the
    /// given carrier: `ir.raw.begin`, then `ir.raw.chunk` pieces that keep every request line within the
    /// firmware's 2048-byte limit, then `ir.raw.send`. The reply must say that all values were sent.
    pub fn send_raw<T: Transport>(rpc: &mut Rpc<T>, us: &[u32], carrier_hz: u32) -> Result<Value, CallError> {
        if us.is_empty() || us.len() > RAW_MAX {
            return Err(CallError::Device(format!("a raw signal has 1 to {RAW_MAX} intervals (got {})", us.len())));
        }
        rpc.call("ir.raw.begin", json!({"count": us.len(), "carrier_hz": carrier_hz}), TIMEOUT_DEFAULT)?;
        let mut offset = 0;
        for piece in split_raw(us) {
            rpc.call("ir.raw.chunk", json!({"offset": offset, "us": piece}), TIMEOUT_DEFAULT)?;
            offset += piece.len();
        }
        let r = rpc.call("ir.raw.send", json!({}), TIMEOUT_DEFAULT)?;
        if r["sent"] != json!(us.len()) {
            return Err(CallError::Device(format!("the device did not confirm that it sent {} intervals (reply: {r})", us.len())));
        }
        Ok(r)
    }
}

/// Most intervals the firmware takes in one raw signal.
const RAW_MAX: usize = 1024;
/// Largest text of one `us` array we send (digits and commas), so that the whole request line stays under 2048 bytes.
const RAW_ARRAY_MAX: usize = 1800;

/// One signal from an `ir.captured` notification.
#[derive(Debug, Clone, PartialEq)]
pub struct Captured {
    pub seq: u64,
    /// Microseconds, starting with a mark and alternating mark / space.
    pub us: Vec<u32>,
    /// The device cut the signal because it was too long.
    pub truncated: bool,
}

/// Reads the `params` of an `ir.captured` notification. `None` if `seq` or `us` is missing or not made of
/// whole numbers that fit in 32 bits.
pub fn parse_captured(params: &Value) -> Option<Captured> {
    let seq = params["seq"].as_u64()?;
    let us = params["us"]
        .as_array()?
        .iter()
        .map(|v| v.as_u64().and_then(|n| u32::try_from(n).ok()))
        .collect::<Option<Vec<u32>>>()?;
    let truncated = params["truncated"].as_bool().unwrap_or(false);
    Some(Captured { seq, us, truncated })
}

/// Cuts `us` into pieces whose JSON array text is at most `RAW_ARRAY_MAX` bytes.
fn split_raw(us: &[u32]) -> Vec<&[u32]> {
    let mut pieces = Vec::new();
    let (mut start, mut size) = (0, 2); // the brackets
    for (i, v) in us.iter().enumerate() {
        let w = v.to_string().len() + 1; // digits and a comma
        if size + w > RAW_ARRAY_MAX && i > start {
            pieces.push(&us[start..i]);
            start = i;
            size = 2;
        }
        size += w;
    }
    if start < us.len() {
        pieces.push(&us[start..]);
    }
    pieces
}

/// Cuts `text` into pieces of at most `CHUNK_MAX` bytes whose escaped form is at most `DATA_ESCAPED_MAX`
/// bytes, always between characters (a multi-byte character is never split).
fn split_chunks(text: &str) -> Vec<&str> {
    let mut chunks = Vec::new();
    let (mut start, mut escaped) = (0, 0);
    for (i, c) in text.char_indices() {
        let raw = c.len_utf8();
        let esc = match c {
            '"' | '\\' | '\n' | '\r' | '\t' | '\u{8}' | '\u{c}' => 2,
            c if (c as u32) < 0x20 => 6,
            _ => raw,
        };
        if i - start + raw > CHUNK_MAX || escaped + esc > DATA_ESCAPED_MAX {
            chunks.push(&text[start..i]);
            start = i;
            escaped = 0;
        }
        escaped += esc;
    }
    if start < text.len() {
        chunks.push(&text[start..]);
    }
    chunks
}

/// USB serial port at 115200 bps. DTR and RTS are forced low before and after opening, because raising them
/// resets the board (D-034).
pub struct SerialTransport {
    port: Box<dyn serialport::SerialPort>,
    buf: Vec<u8>,
}

impl SerialTransport {
    pub fn open(name: &str) -> Result<Self, String> {
        let mut port = serialport::new(name, 115_200)
            .dtr_on_open(false)
            .timeout(Duration::from_millis(100))
            .open()
            .map_err(|e| format!("cannot open {name}: {e}"))?;
        let _ = port.write_data_terminal_ready(false);
        let _ = port.write_request_to_send(false);
        Ok(SerialTransport { port, buf: Vec::new() })
    }
}

impl Transport for SerialTransport {
    fn send_line(&mut self, line: &str) -> io::Result<()> {
        self.port.write_all(line.as_bytes())?;
        self.port.write_all(b"\n")?;
        self.port.flush()
    }

    fn read_line(&mut self, timeout: Duration) -> io::Result<Option<String>> {
        let deadline = Instant::now() + timeout;
        loop {
            if let Some(pos) = self.buf.iter().position(|&b| b == b'\n') {
                let line: Vec<u8> = self.buf.drain(..=pos).collect();
                return Ok(Some(String::from_utf8_lossy(&line).trim_end_matches(['\r', '\n']).to_string()));
            }
            if Instant::now() >= deadline {
                return Ok(None);
            }
            let mut tmp = [0u8; 4096];
            match self.port.read(&mut tmp) {
                Ok(n) => self.buf.extend_from_slice(&tmp[..n]),
                Err(e) if e.kind() == io::ErrorKind::TimedOut => {}
                Err(e) => return Err(e),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::VecDeque;
    use std::sync::{Arc, Mutex};

    /// A fake device: `responder` gets each request and returns the lines the device would print back.
    struct Fake<F: FnMut(&Value) -> Vec<String>> {
        responder: F,
        inbox: VecDeque<String>,
        requests: Vec<Value>,
        max_line: usize,
    }

    impl<F: FnMut(&Value) -> Vec<String>> Fake<F> {
        fn new(responder: F) -> Self {
            Fake { responder, inbox: VecDeque::new(), requests: Vec::new(), max_line: 0 }
        }
    }

    impl<F: FnMut(&Value) -> Vec<String>> Transport for Fake<F> {
        fn send_line(&mut self, line: &str) -> io::Result<()> {
            self.max_line = self.max_line.max(line.len());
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

    fn collector(rpc: &mut Rpc<impl Transport>) -> Arc<Mutex<Vec<Incoming>>> {
        let seen = Arc::new(Mutex::new(Vec::new()));
        let sink = seen.clone();
        rpc.set_incoming(Box::new(move |i| sink.lock().unwrap().push(i)));
        seen
    }

    #[test]
    fn info_parses_result() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"name": "ir_ac", "version": "0.0.1", "model": {"present": false}}))]);
        let r = api::info(&mut Rpc::new(&mut dev, false)).unwrap();
        assert_eq!(dev.requests[0]["method"], "system.info");
        assert_eq!(r["name"], "ir_ac");
        assert_eq!(r["model"]["present"], false);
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
        let r = api::info(&mut Rpc::new(&mut dev, false)).unwrap();
        assert_eq!(r["name"], "ir_ac");
    }

    #[test]
    fn log_lines_go_to_incoming_masked() {
        let mut dev = Fake::new(|req| vec!["[MATTER] 34970112332".to_string(), ok(req, json!({}))]);
        let mut rpc = Rpc::new(&mut dev, false);
        let seen = collector(&mut rpc);
        api::info(&mut rpc).unwrap();
        assert_eq!(*seen.lock().unwrap(), vec![Incoming::Log("[MATTER] <code>".to_string())]);
    }

    #[test]
    fn replies_never_go_to_incoming() {
        let mut dev = Fake::new(|req| vec![json!({"id": 999, "result": {}}).to_string(), ok(req, json!({}))]);
        let mut rpc = Rpc::new(&mut dev, false);
        let seen = collector(&mut rpc);
        api::info(&mut rpc).unwrap();
        assert!(seen.lock().unwrap().is_empty());
    }

    #[test]
    fn notification_goes_to_incoming() {
        let mut dev = Fake::new(|req| vec![json!({"method": "ir.captured", "params": {"seq": 1}}).to_string(), ok(req, json!({}))]);
        let mut rpc = Rpc::new(&mut dev, false);
        let seen = collector(&mut rpc);
        api::info(&mut rpc).unwrap();
        assert_eq!(*seen.lock().unwrap(), vec![Incoming::Notify { method: "ir.captured".into(), params: json!({"seq": 1}) }]);
    }

    #[test]
    fn pump_delivers_one_line_without_a_call() {
        let mut dev = Fake::new(|_| vec![]);
        dev.inbox.push_back("hello 34970112332".to_string());
        dev.inbox.push_back(json!({"method": "ir.captured", "params": {}}).to_string());
        let mut rpc = Rpc::new(&mut dev, false);
        let seen = collector(&mut rpc);
        rpc.pump(Duration::from_millis(1)).unwrap();
        assert_eq!(*seen.lock().unwrap(), vec![Incoming::Log("hello <code>".to_string())]);
        rpc.pump(Duration::from_millis(1)).unwrap();
        rpc.pump(Duration::from_millis(1)).unwrap(); // nothing left: not an error
        assert_eq!(seen.lock().unwrap().len(), 2);
    }

    #[test]
    fn pairing_code_debug_hides_digits() {
        let code = PairingCode { manual: "34970112332".into(), qr: "MT:Y.K9042C00KA0648G00".into() };
        let shown = format!("{:?}", code);
        assert!(!shown.chars().any(|c| c.is_ascii_digit()), "{shown}");
        assert!(!shown.contains("MT:"), "{shown}");
    }

    #[test]
    fn matter_code_returns_both_forms() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"manual": "34970112332", "qr": "MT:TEST"}))]);
        let code = api::matter_code(&mut Rpc::new(&mut dev, false)).unwrap();
        assert_eq!((code.manual.as_str(), code.qr.as_str()), ("34970112332", "MT:TEST"));
    }

    #[test]
    fn model_put_chunks_and_crc() {
        // Multi-byte text and characters that escape to 6 bytes, long enough for several chunks.
        let text = format!("{{\"model\":\"{}\",\"x\":\"{}\"}}", "あいうえお".repeat(300), "\u{1}".repeat(900));
        let want_crc = crc32fast::hash(text.as_bytes());
        let mut got = String::new();
        let mut crc_announced = None;
        let mut committed = false;
        let mut dev = Fake::new(|req| {
            let p = &req["params"];
            let result = match req["method"].as_str().unwrap() {
                "model.begin" => {
                    assert_eq!(p["size"], text.len());
                    crc_announced = p["crc32"].as_u64();
                    json!({"size": text.len(), "max_chunk": 768})
                }
                "model.chunk" => {
                    let data = p["data"].as_str().unwrap();
                    assert!(data.len() <= 768, "chunk of {} bytes", data.len());
                    assert_eq!(p["offset"].as_u64().unwrap() as usize, got.len());
                    got.push_str(data);
                    json!({"received": got.len()})
                }
                "model.commit" => {
                    committed = true;
                    json!({"saved": true, "size": text.len(), "crc32": want_crc, "rebooting": true})
                }
                m => panic!("unexpected method {m}"),
            };
            vec![ok(req, result)]
        });
        let mut steps = Vec::new();
        api::model_put(&mut Rpc::new(&mut dev, false), &text, &mut |sent, total| steps.push((sent, total))).unwrap();
        let max_line = dev.max_line;
        drop(dev);
        assert!(committed);
        assert_eq!(got, text);
        assert_eq!(crc_announced, Some(want_crc as u64));
        assert!(max_line < 2048, "longest request line is {max_line} bytes");
        assert!(steps.len() > 1 && steps.windows(2).all(|w| w[0].0 < w[1].0), "{steps:?}");
        assert_eq!(steps.last(), Some(&(text.len(), text.len())));
    }

    #[test]
    fn commit_reply_mismatch_is_error() {
        let text = "{\"model\":\"x\"}".to_string();
        let good_crc = crc32fast::hash(text.as_bytes());
        for (saved, crc, size) in [(true, good_crc ^ 1, text.len()), (false, good_crc, text.len()), (true, good_crc, text.len() + 1)] {
            let mut dev = Fake::new(|req| {
                let result = match req["method"].as_str().unwrap() {
                    "model.commit" => json!({"saved": saved, "size": size, "crc32": crc, "rebooting": true}),
                    _ => json!({}),
                };
                vec![ok(req, result)]
            });
            let r = api::model_put(&mut Rpc::new(&mut dev, false), &text, &mut |_, _| {});
            assert!(r.is_err(), "saved={saved} crc={crc} size={size} should fail");
        }
    }

    #[test]
    fn model_get_checks_crc() {
        let text = "{\"model\":\"x\"}";
        let crc = crc32fast::hash(text.as_bytes());
        let mut good = Fake::new(|req| vec![ok(req, json!({"json": text, "crc32": crc}))]);
        assert_eq!(api::model_get(&mut Rpc::new(&mut good, false)).unwrap(), text);
        let mut bad = Fake::new(|req| vec![ok(req, json!({"json": text, "crc32": crc ^ 1}))]);
        assert!(api::model_get(&mut Rpc::new(&mut bad, false)).is_err());
    }

    #[test]
    fn error_response_is_device_error() {
        let mut dev = Fake::new(|req| vec![json!({"id": req["id"], "error": {"code": -32000, "message": "no_model: nothing here"}}).to_string()]);
        match api::ac_get(&mut Rpc::new(&mut dev, false)) {
            Err(CallError::Device(m)) => assert_eq!(m, "no_model: nothing here"),
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn confirm_is_added_for_destructive_methods() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({}))]);
        let mut rpc = Rpc::new(&mut dev, false);
        api::model_erase(&mut rpc).unwrap();
        api::ac_reset(&mut rpc).unwrap();
        api::matter_decommission(&mut rpc).unwrap();
        api::matter_regen_code(&mut rpc).unwrap();
        api::device_erase_all(&mut rpc).unwrap();
        api::reboot(&mut rpc).unwrap();
        for req in &dev.requests {
            assert_eq!(req["params"], json!({"confirm": true}), "{}", req["method"]);
        }
    }

    #[test]
    fn send_raw_chunks_fit_line_limit() {
        // 1000 intervals, some with many digits so that the chunks are cut by their size, not by a fixed count.
        let us: Vec<u32> = (0..1000u32).map(|i| if i % 7 == 0 { 4_000_000_000 + i } else { 560 + i }).collect();
        let mut got: Vec<u32> = Vec::new();
        let mut begin = None;
        let mut dev = Fake::new(|req| {
            let p = &req["params"];
            let result = match req["method"].as_str().unwrap() {
                "ir.raw.begin" => {
                    begin = Some((p["count"].as_u64().unwrap(), p["carrier_hz"].as_u64().unwrap()));
                    json!({})
                }
                "ir.raw.chunk" => {
                    assert_eq!(p["offset"].as_u64().unwrap() as usize, got.len(), "offsets are in order");
                    got.extend(p["us"].as_array().unwrap().iter().map(|v| v.as_u64().unwrap() as u32));
                    json!({"received": got.len()})
                }
                "ir.raw.send" => json!({"sent": got.len()}),
                m => panic!("unexpected method {m}"),
            };
            vec![ok(req, result)]
        });
        let r = api::send_raw(&mut Rpc::new(&mut dev, false), &us, 38000).unwrap();
        assert_eq!(r["sent"], 1000);
        let max_line = dev.max_line;
        let methods: Vec<String> = dev.requests.iter().map(|r| r["method"].as_str().unwrap().to_string()).collect();
        drop(dev);
        assert!(max_line <= 2048, "longest request line is {max_line} bytes");
        assert_eq!(begin, Some((1000, 38000)));
        assert_eq!(got, us);
        assert_eq!(methods.first().map(String::as_str), Some("ir.raw.begin"));
        assert_eq!(methods.last().map(String::as_str), Some("ir.raw.send"));
        assert!(methods[1..methods.len() - 1].iter().all(|m| m == "ir.raw.chunk") && methods.len() > 3);
    }

    #[test]
    fn send_raw_checks_reply_and_size() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"sent": 3}))]);
        assert!(api::send_raw(&mut Rpc::new(&mut dev, false), &[1, 2, 3, 4], 38000).is_err(), "sent count differs");
        assert!(api::send_raw(&mut Rpc::new(&mut dev, false), &[], 38000).is_err(), "nothing to send");
        assert!(api::send_raw(&mut Rpc::new(&mut dev, false), &vec![1; 1025], 38000).is_err(), "over 1024");
    }

    #[test]
    fn capture_start_stop_calls() {
        let mut dev = Fake::new(|req| vec![ok(req, json!({"active": req["method"] == "ir.capture.start", "count": 2}))]);
        let mut rpc = Rpc::new(&mut dev, false);
        assert_eq!(api::capture_start(&mut rpc, 120).unwrap()["active"], true);
        assert_eq!(api::capture_stop(&mut rpc).unwrap()["count"], 2);
        drop(rpc);
        assert_eq!(dev.requests[0]["method"], "ir.capture.start");
        assert_eq!(dev.requests[0]["params"], json!({"timeout_s": 120}));
        assert_eq!(dev.requests[1]["method"], "ir.capture.stop");
    }

    #[test]
    fn captured_notification_parses() {
        let p = json!({"seq": 3, "us": [9000, 4500, 560], "truncated": true});
        let c = parse_captured(&p).unwrap();
        assert_eq!((c.seq, c.us.as_slice(), c.truncated), (3, &[9000u32, 4500, 560][..], true));
        // A missing `truncated` is false; a notification without intervals or with bad numbers is refused.
        assert!(!parse_captured(&json!({"seq": 1, "us": [1]})).unwrap().truncated);
        assert!(parse_captured(&json!({"seq": 1})).is_none());
        assert!(parse_captured(&json!({"seq": 1, "us": [1, "x"]})).is_none());
        assert!(parse_captured(&json!({"seq": 1, "us": [1, -5]})).is_none());
        assert!(parse_captured(&json!({"us": [1]})).is_none());
        assert!(parse_captured(&Value::Null).is_none());
    }

    #[test]
    fn missing_reply_is_timeout() {
        let mut silent = Fake::new(|_| vec![]);
        assert!(matches!(api::reboot(&mut Rpc::new(&mut silent, false)), Err(CallError::Timeout)));
    }
}
