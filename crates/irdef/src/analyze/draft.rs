//! Turns analysis results into the three files of a model folder: `model.yaml`, `captures.txt` and
//! `expect.txt`.
use super::fields::{Encoding, FieldSuggestion, LabeledCapture, SettingValue};
use super::frames::{ChecksumGuess, ChecksumKind, FixedGuess};
use super::timing::{bits_to_bytes, split_frames, AnalyzeError, BitOrder, DetectedTiming};
use std::fmt::Write as _;

/// The words the user typed on the first screen.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
pub struct DraftMeta {
    pub model: String,
    pub maker: String,
    pub remote: String,
    pub ac: Vec<String>,
    pub author: String,
}

/// A frame of the draft: name, length in bytes, fixed bits and the checksum.
pub type FrameInput = (String, usize, Vec<FixedGuess>, Option<ChecksumGuess>);

/// A command of the draft: name, frame name and the bytes it sets.
pub type CommandInput = (String, String, Vec<(usize, u8)>);

/// A key of `model.yaml` that names a field or a command: it starts with a lowercase ASCII letter and has only
/// lowercase letters, digits and `_`, and it is not a word YAML reads as another type (`true`, `null`, `yes`,
/// `on` and so on).
pub fn key_is_valid(key: &str) -> bool {
    let mut chars = key.chars();
    chars.next().is_some_and(|c| c.is_ascii_lowercase())
        && chars.all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')
        && !matches!(key, "true" | "false" | "null" | "yes" | "no" | "on" | "off")
}

/// The one rule for a capture name and for a name value written into `expect.txt` (and, as an enum name, into
/// `model.yaml`): not empty, not starting with `#`, and no `|`, `=`, white space or control character. A name
/// that passes reads back unchanged from both files.
pub fn name_is_valid(name: &str) -> bool {
    !name.is_empty()
        && !name.starts_with('#')
        && !name
            .chars()
            .any(|c| c == '|' || c == '=' || c.is_whitespace() || c.is_control())
}

/// A frame name: a letter, then letters, digits and `_` (the hand-written models use `A`, `B`, `C`).
fn frame_name_is_valid(name: &str) -> bool {
    let mut chars = name.chars();
    chars.next().is_some_and(|c| c.is_ascii_alphabetic())
        && chars.all(|c| c.is_ascii_alphanumeric() || c == '_')
}

fn bad_name(name: &str) -> AnalyzeError {
    AnalyzeError::BadName(name.to_string())
}

fn inconsistent(why: String) -> AnalyzeError {
    AnalyzeError::Inconsistent(why)
}

/// A double-quoted YAML string (a JSON string is one).
fn quoted(s: &str) -> String {
    serde_json::to_string(s).unwrap_or_else(|_| "\"\"".to_string())
}

/// A YAML key or word: bare when plain and not read as another type, quoted otherwise.
fn scalar(s: &str) -> String {
    let plain = s.chars().next().is_some_and(|c| c.is_ascii_alphabetic())
        && s.chars().all(|c| c.is_ascii_alphanumeric() || c == '_')
        && !matches!(
            s.to_ascii_lowercase().as_str(),
            "true" | "false" | "null" | "yes" | "no" | "on" | "off" | "y" | "n"
        );
    if plain {
        s.to_string()
    } else {
        quoted(s)
    }
}

fn hex(v: u8) -> String {
    format!("0x{v:02X}")
}

/// The bits of byte `byte` of `frame` that a field uses.
fn field_mask(fields: &[FieldSuggestion], frame: &str, byte: usize) -> u8 {
    fields
        .iter()
        .filter(|f| f.frame == frame)
        .flat_map(|f| f.bit..f.bit + f.width)
        .filter(|p| p / 8 == byte)
        .fold(0u8, |m, p| m | (1 << (p % 8)))
}

/// Writes a draft `model.yaml`.
///
/// The frames that no command uses are the state frames, in the order given. A fixed byte loses the bits that a
/// field uses, and is dropped when it is the checksum byte or a byte a command sets (the core would reject the
/// overlap). A `Table` of the names `true` and `false` is written as a `bool` with `on` and `off`. The core has
/// no `offset` for numbers, so a `Linear` with one is an error. `min`, `max` and `default` are left out: the
/// captures cannot tell them.
pub fn draft_model(
    meta: &DraftMeta,
    timing: &DetectedTiming,
    order: BitOrder,
    frames: &[FrameInput],
    fields: &[FieldSuggestion],
    commands: &[CommandInput],
) -> Result<String, AnalyzeError> {
    if meta.model.trim().is_empty() {
        return Err(bad_name(&meta.model));
    }
    for (name, length, fixed, checksum) in frames {
        if !frame_name_is_valid(name) {
            return Err(bad_name(name));
        }
        if frames.iter().filter(|f| f.0 == *name).count() > 1 {
            return Err(inconsistent(format!("frame {name} is given twice")));
        }
        if *length == 0 || *length > 1024 {
            return Err(inconsistent(format!("frame {name} has {length} bytes")));
        }
        if fixed.iter().any(|g| g.byte >= *length)
            || checksum
                .as_ref()
                .is_some_and(|c| c.at >= *length || c.from > c.to || c.to >= *length)
        {
            return Err(inconsistent(format!(
                "a byte of frame {name} lies outside its {length} bytes"
            )));
        }
    }
    let length_of = |frame: &str| frames.iter().find(|f| f.0 == frame).map(|f| f.1);

    for (i, f) in fields.iter().enumerate() {
        if !key_is_valid(&f.name) {
            return Err(bad_name(&f.name));
        }
        if fields[..i].iter().any(|g| g.name == f.name) {
            return Err(inconsistent(format!("field {} is given twice", f.name)));
        }
        let Some(length) = length_of(&f.frame) else {
            return Err(inconsistent(format!(
                "field {} is in frame {}, which does not exist",
                f.name, f.frame
            )));
        };
        if f.width == 0
            || f.width > 32
            || f.bit
                .checked_add(f.width)
                .is_none_or(|end| end > length * 8)
        {
            return Err(inconsistent(format!(
                "field {} (bit {}, width {}) does not fit in frame {}",
                f.name, f.bit, f.width, f.frame
            )));
        }
        if let Some(r) = &f.range {
            if r.min > r.max || r.default < r.min || r.default > r.max {
                return Err(inconsistent(format!(
                    "the range of field {} is not ordered",
                    f.name
                )));
            }
        }
        match &f.encoding {
            Encoding::Bool if f.width != 1 => {
                return Err(inconsistent(format!(
                    "field {} is a plain bool but {} bits wide",
                    f.name, f.width
                )));
            }
            Encoding::Bool => {}
            Encoding::Linear { scale, offset } => {
                if *offset != 0 {
                    return Err(AnalyzeError::Unsupported(format!(
                        "field {} needs an offset of {offset}, and the core has no offset for numbers",
                        f.name
                    )));
                }
                if *scale < 1 {
                    return Err(inconsistent(format!(
                        "field {} has a scale below 1",
                        f.name
                    )));
                }
            }
            Encoding::Table(entries) => {
                if let Some((bad, _)) = entries.iter().find(|(n, _)| !name_is_valid(n)) {
                    return Err(bad_name(bad));
                }
                if entries.is_empty()
                    || entries
                        .iter()
                        .any(|(_, raw)| u64::from(*raw) >= 1u64 << f.width)
                {
                    return Err(inconsistent(format!(
                        "the table of field {} is empty or has a value that does not fit in {} bits",
                        f.name, f.width
                    )));
                }
            }
        }
    }

    for (name, frame, set) in commands {
        if !key_is_valid(name) {
            return Err(bad_name(name));
        }
        if commands.iter().filter(|c| c.0 == *name).count() > 1 {
            return Err(inconsistent(format!("command {name} is given twice")));
        }
        let Some(length) = length_of(frame) else {
            return Err(inconsistent(format!(
                "command {name} uses frame {frame}, which does not exist"
            )));
        };
        if set.iter().any(|(byte, _)| *byte >= length) {
            return Err(inconsistent(format!(
                "command {name} sets a byte outside frame {frame}"
            )));
        }
    }

    let state_frames: Vec<&str> = frames
        .iter()
        .map(|f| f.0.as_str())
        .filter(|n| !commands.iter().any(|c| c.1 == *n))
        .collect();
    if state_frames.is_empty() {
        return Err(inconsistent(
            "every frame is used by a command, so there is no state frame".to_string(),
        ));
    }

    let mut y = String::new();
    let _ = writeln!(
        y,
        "# Drafted by the guided analysis. Check every value before you use it."
    );
    let _ = writeln!(y, "schema: 1");
    let _ = writeln!(y, "model: {}", quoted(&meta.model));
    let _ = writeln!(y, "meta:");
    let _ = writeln!(y, "  maker: {}", quoted(&meta.maker));
    let _ = writeln!(y, "  remote: {}", quoted(&meta.remote));
    let ac: Vec<String> = meta.ac.iter().map(|a| quoted(a)).collect();
    let _ = writeln!(y, "  ac: [{}]", ac.join(", "));
    let _ = writeln!(y, "  author: {}", quoted(&meta.author));

    let list = |v: &[u32]| v.iter().map(u32::to_string).collect::<Vec<_>>().join(", ");
    let _ = writeln!(y, "timings:");
    let _ = writeln!(y, "  main:");
    let _ = writeln!(y, "    carrier_hz: {}", timing.carrier_hz);
    if !timing.preamble.is_empty() || timing.preamble_gap > 0 {
        let _ = writeln!(y, "    preamble: [{}]", list(&timing.preamble));
        let _ = writeln!(y, "    preamble_gap: {}", timing.preamble_gap);
    }
    let _ = writeln!(y, "    header: [{}]", list(&timing.header));
    let _ = writeln!(y, "    bit_mark: {}", timing.bit_mark);
    let _ = writeln!(y, "    zero_space: {}", timing.zero_space);
    let _ = writeln!(y, "    one_space: {}", timing.one_space);
    if timing.frame_gap > 0 {
        let _ = writeln!(y, "    frame_gap: {}", timing.frame_gap);
    }
    let _ = writeln!(
        y,
        "    bit_order: {}",
        if order == BitOrder::Msb { "msb" } else { "lsb" }
    );

    let _ = writeln!(y, "frames:");
    for (name, length, fixed, checksum) in frames {
        let _ = writeln!(y, "  {}:", scalar(name));
        let _ = writeln!(y, "    length: {length}");
        if let Some(c) = checksum {
            let kind = match c.kind {
                ChecksumKind::Sum8 => "sum8",
                ChecksumKind::Xor8 => "xor8",
            };
            let _ = writeln!(
                y,
                "    checksum: {{ type: {kind}, at: {}, from: {}, to: {} }}",
                c.at, c.from, c.to
            );
        }
        let set_bytes: Vec<usize> = commands
            .iter()
            .filter(|c| c.1 == *name)
            .flat_map(|c| c.2.iter().map(|(byte, _)| *byte))
            .collect();
        let mut lines = Vec::new();
        for g in fixed {
            if checksum.as_ref().is_some_and(|c| c.at == g.byte) || set_bytes.contains(&g.byte) {
                continue;
            }
            let mask = g.mask & !field_mask(fields, name, g.byte);
            if mask == 0 {
                continue;
            }
            let mask_text = if mask == 0xFF {
                String::new()
            } else {
                format!(", mask: {}", hex(mask))
            };
            lines.push(format!(
                "      - {{ byte: {}, value: {}{mask_text} }}",
                g.byte,
                hex(g.value & mask)
            ));
        }
        if !lines.is_empty() {
            let _ = writeln!(y, "    fixed:");
            for line in lines {
                let _ = writeln!(y, "{line}");
            }
        }
    }

    let _ = writeln!(y, "state:");
    let names: Vec<String> = state_frames.iter().map(|n| scalar(n)).collect();
    let _ = writeln!(y, "  frames: [{}]", names.join(", "));
    let _ = writeln!(y, "  protocol: {{ timing: main }}");

    if !commands.is_empty() {
        let _ = writeln!(y, "commands:");
        for (name, frame, set) in commands {
            let items: Vec<String> = set
                .iter()
                .map(|(byte, value)| format!("{{ byte: {byte}, value: {} }}", hex(*value)))
                .collect();
            let _ = writeln!(
                y,
                "  {name}: {{ frame: {}, protocol: {{ timing: main }}, set: [{}] }}",
                scalar(frame),
                items.join(", ")
            );
        }
    }

    let _ = writeln!(y, "fields:");
    for f in fields {
        let head = format!("frame: {}, bit: {}", scalar(&f.frame), f.bit);
        let _ = match &f.encoding {
            Encoding::Bool => writeln!(y, "  {}: {{ type: bool, {head} }}", f.name),
            Encoding::Linear { scale, .. } => {
                let scale_text = if *scale == 1 {
                    String::new()
                } else {
                    format!(", scale: {scale}")
                };
                let range_text = f.range.as_ref().map_or(String::new(), |r| {
                    let mut t = format!(", min: {}, max: {}", r.min, r.max);
                    if !r.per_mode.is_empty() {
                        let items: Vec<String> = r
                            .per_mode
                            .iter()
                            .map(|(m, (lo, hi))| format!("{}: [{lo}, {hi}]", scalar(m)))
                            .collect();
                        t += &format!(", ranges: {{ {} }}", items.join(", "));
                    }
                    t + &format!(", default: {}", r.default)
                });
                writeln!(
                    y,
                    "  {}: {{ type: int, {head}, width: {}{scale_text}{range_text} }}",
                    f.name, f.width
                )
            }
            Encoding::Table(entries) => {
                let raw_of = |n: &str| {
                    entries
                        .iter()
                        .find(|(name, _)| name == n)
                        .map(|(_, raw)| *raw)
                };
                let is_bool =
                    entries.len() == 2 && raw_of("true").is_some() && raw_of("false").is_some();
                if is_bool {
                    let (on, off) = (raw_of("true").unwrap_or(1), raw_of("false").unwrap_or(0));
                    let on_text = if on == 1 {
                        String::new()
                    } else {
                        format!(", on: {on}")
                    };
                    let off_text = if off == 0 {
                        String::new()
                    } else {
                        format!(", off: {off}")
                    };
                    writeln!(
                        y,
                        "  {}: {{ type: bool, {head}, width: {}{on_text}{off_text} }}",
                        f.name, f.width
                    )
                } else {
                    let values: Vec<String> = entries
                        .iter()
                        .map(|(n, raw)| format!("{}: {raw}", scalar(n)))
                        .collect();
                    let default_text = f
                        .range
                        .as_ref()
                        .filter(|r| entries.iter().any(|(n, _)| *n == r.default.to_string()))
                        .map_or(String::new(), |r| {
                            format!(", default: {}", quoted(&r.default.to_string()))
                        });
                    writeln!(
                        y,
                        "  {}: {{ type: enum, {head}, width: {}, values: {{ {} }}{default_text} }}",
                        f.name,
                        f.width,
                        values.join(", ")
                    )
                }
            }
        };
    }
    Ok(y)
}

/// The bytes that make a command's frame differ from the other commands' frames, as `(byte, value)` for
/// `this` command, ready for the `commands` argument of [`draft_model`]. `frames` are all the command frames
/// captured; the checksum byte is never part of the result. With only one distinct command nothing differs,
/// so the result is empty.
pub fn command_set(
    frames: &[Vec<u8>],
    this: &[u8],
    checksum: Option<&ChecksumGuess>,
) -> Vec<(usize, u8)> {
    (0..this.len())
        .filter(|&i| checksum.is_none_or(|c| c.at != i))
        .filter(|&i| frames.iter().any(|f| f.get(i) != Some(&this[i])))
        .map(|i| (i, this[i]))
        .collect()
}

/// `captures.txt`: `name|HEX;HEX|d,d,d...` for every capture, with the frames cut by `timing` and read in
/// `order`. A capture that cannot be cut into whole-byte frames is an error.
pub fn captures_text(
    caps: &[LabeledCapture],
    timing: &DetectedTiming,
    order: BitOrder,
) -> Result<String, AnalyzeError> {
    let mut out = String::new();
    for cap in caps {
        if !name_is_valid(&cap.name) {
            return Err(bad_name(&cap.name));
        }
        let frames = split_frames(timing, &cap.us).map_err(|e| match e {
            AnalyzeError::Inconsistent(why) => inconsistent(format!("capture {}: {why}", cap.name)),
            other => other,
        })?;
        let mut parts = Vec::new();
        for bits in &frames {
            let bytes = bits_to_bytes(bits, order).ok_or_else(|| {
                inconsistent(format!(
                    "capture {} has a frame that is not whole bytes",
                    cap.name
                ))
            })?;
            parts.push(bytes.iter().map(|b| format!("{b:02X}")).collect::<String>());
        }
        let us: Vec<String> = cap.us.iter().map(u32::to_string).collect();
        let _ = writeln!(out, "{}|{}|{}", cap.name, parts.join(";"), us.join(","));
    }
    Ok(out)
}

/// `expect.txt`: `name|item=value ...` for every capture the user said something about; a command capture gets
/// only `cmd=<name>`. Captures with nothing stated get no line. A capture name or a name value that the file
/// cannot hold (see [`name_is_valid`]), or an item or command that is not a valid key, is an error; nothing is
/// changed silently, so the file and the draft always agree.
pub fn expect_text(caps: &[LabeledCapture]) -> Result<String, AnalyzeError> {
    let mut out = String::new();
    for cap in caps {
        let mut pairs: Vec<String> = Vec::new();
        match &cap.command {
            Some(command) => {
                if !key_is_valid(command) {
                    return Err(bad_name(command));
                }
                pairs.push(format!("cmd={command}"));
            }
            None => {
                for (k, v) in &cap.settings {
                    if !key_is_valid(k) {
                        return Err(bad_name(k));
                    }
                    let value = match v {
                        SettingValue::Bool(b) => u8::from(*b).to_string(),
                        SettingValue::Int(n) => n.to_string(),
                        SettingValue::Name(s) => {
                            if !name_is_valid(s) {
                                return Err(bad_name(s));
                            }
                            s.clone()
                        }
                    };
                    pairs.push(format!("{k}={value}"));
                }
            }
        }
        if !pairs.is_empty() {
            if !name_is_valid(&cap.name) {
                return Err(bad_name(&cap.name));
            }
            let _ = writeln!(out, "{}|{}", cap.name, pairs.join(" "));
        }
    }
    Ok(out)
}

/// The bits `(frame, bit)` that a field of a parsed `model.yaml` uses: its value bits and its presence bit.
fn covered_bits(model: &serde_json::Value) -> Result<Vec<(String, usize)>, AnalyzeError> {
    let bad = || inconsistent("a field has no usable frame or bit".to_string());
    let mut bits = Vec::new();
    let fields = model["fields"].as_object().ok_or_else(bad)?;
    for def in fields.values() {
        let frame = def["frame"].as_str().ok_or_else(bad)?.to_string();
        let bit = usize::try_from(def["bit"].as_u64().ok_or_else(bad)?).map_err(|_| bad())?;
        let width = def.get("width").and_then(|w| w.as_u64()).unwrap_or(1);
        let end = usize::try_from(width)
            .ok()
            .and_then(|w| bit.checked_add(w))
            .ok_or_else(bad)?;
        bits.extend((bit..end).map(|p| (frame.clone(), p)));
        if let Some(p) = def.get("present_bit").and_then(|p| p.as_u64()) {
            bits.push((frame.clone(), usize::try_from(p).map_err(|_| bad())?));
        }
    }
    Ok(bits)
}

/// Removes from the plain fixed entries (those without `when`) of a parsed `model.yaml` the bits that a field
/// uses, and drops an entry that has no bit left. The captures can leave bits looking fixed that belong to a
/// field they never exercised (the timers of ARC469A19), and a field added by hand then overlaps them in the
/// core. [`draft_model`] already does this for the fields it writes; call this after adding fields to the
/// parsed model. Returns the number of entries changed. Parse with `files::yaml_to_json` and write back with
/// `serde_yaml`, which drops comments and writes numbers in decimal.
pub fn trim_fixed_under_fields(model: &mut serde_json::Value) -> Result<usize, AnalyzeError> {
    let covered = covered_bits(model)?;
    let bad = || inconsistent("a fixed entry has no usable byte or value".to_string());
    let mut trimmed = 0;
    let Some(frames) = model.get_mut("frames").and_then(|f| f.as_object_mut()) else {
        return Ok(0);
    };
    for (frame, def) in frames {
        let Some(fixed) = def.get_mut("fixed").and_then(|f| f.as_array_mut()) else {
            continue;
        };
        let mut kept = Vec::new();
        for mut e in std::mem::take(fixed) {
            if e.get("when").is_none() {
                let byte = e["byte"].as_u64().ok_or_else(bad)? as usize;
                let value = e["value"].as_u64().ok_or_else(bad)? as u8;
                let mask = e
                    .get("mask")
                    .and_then(|m| m.as_u64())
                    .map_or(0xFF, |m| m as u8);
                let under = covered
                    .iter()
                    .filter(|(f, p)| f == frame && p / 8 == byte)
                    .fold(0u8, |m, (_, p)| m | (1 << (p % 8)));
                let new_mask = mask & !under;
                if new_mask != mask {
                    trimmed += 1;
                    e["value"] = (value & new_mask).into();
                    e["mask"] = new_mask.into();
                }
                if new_mask == 0 {
                    continue;
                }
            }
            kept.push(e);
        }
        *fixed = kept;
    }
    Ok(trimmed)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    use crate::analyze::timing::{detect_timing, split_frames};
    use crate::ffi::Model;
    use crate::files;

    fn meta() -> DraftMeta {
        DraftMeta {
            model: "test-model".to_string(),
            maker: "Maker".to_string(),
            remote: "R-1".to_string(),
            ac: vec!["AC-1".to_string()],
            author: "someone".to_string(),
        }
    }

    fn timing() -> DetectedTiming {
        DetectedTiming {
            carrier_hz: 38000,
            preamble: Vec::new(),
            preamble_gap: 0,
            header: vec![3000, 1500],
            bit_mark: 400,
            zero_space: 400,
            one_space: 1200,
            frame_gap: 0,
        }
    }

    fn fixed(byte: usize, value: u8, mask: u8) -> FixedGuess {
        FixedGuess { byte, value, mask }
    }

    fn sum8(at: usize, from: usize, to: usize) -> Option<ChecksumGuess> {
        Some(ChecksumGuess {
            kind: ChecksumKind::Sum8,
            at,
            from,
            to,
        })
    }

    fn table(pairs: &[(&str, u32)]) -> Encoding {
        Encoding::Table(pairs.iter().map(|(n, r)| (n.to_string(), *r)).collect())
    }

    fn field(name: &str, bit: usize, width: usize, encoding: Encoding) -> FieldSuggestion {
        FieldSuggestion {
            name: name.to_string(),
            frame: "A".to_string(),
            bit,
            width,
            encoding,
            range: None,
        }
    }

    /// Frame A of 8 bytes: bytes 0 and 1 fixed, bytes 2..=5 hold the four required fields, byte 7 the checksum.
    fn minimal_frames() -> Vec<FrameInput> {
        vec![(
            "A".to_string(),
            8,
            vec![fixed(0, 0x11, 0xFF), fixed(1, 0xDA, 0xFF)],
            sum8(7, 0, 6),
        )]
    }

    fn minimal_fields() -> Vec<FieldSuggestion> {
        vec![
            field("power", 16, 1, Encoding::Bool),
            field(
                "mode",
                24,
                4,
                table(&[
                    ("auto", 0),
                    ("dry", 2),
                    ("cool", 3),
                    ("heat", 4),
                    ("fan", 6),
                ]),
            ),
            field(
                "temp",
                32,
                8,
                Encoding::Linear {
                    scale: 1,
                    offset: 0,
                },
            ),
            field("fan", 40, 4, table(&[("1", 3), ("auto", 10)])),
        ]
    }

    fn load(yaml: &str) -> Model {
        let json = files::yaml_to_json(yaml).unwrap_or_else(|e| panic!("{e}\n{yaml}"));
        Model::load(&json.to_string()).unwrap_or_else(|e| panic!("{e}\n{yaml}"))
    }

    const STATE: &str = r#"{"power":true,"mode":"cool","temp":25,"fan":"auto"}"#;

    #[test]
    fn draft_loads_in_core() {
        let yaml = draft_model(
            &meta(),
            &timing(),
            BitOrder::Lsb,
            &minimal_frames(),
            &minimal_fields(),
            &[],
        )
        .expect("draft");
        let model = load(&yaml);
        // 11 DA, power 1, mode 3, temp 25, fan 0x0A, 00, sum 0x12.
        assert_eq!(
            model.encode_state(STATE).expect("encode"),
            "11DA0103190A0012"
        );
        let json = files::yaml_to_json(&yaml).unwrap();
        assert_eq!(json["model"], "test-model");
        assert_eq!(json["meta"]["ac"][0], "AC-1");
        assert_eq!(json["timings"]["main"]["bit_mark"], 400);
        // No preamble and no measured frame gap: neither key is written.
        assert!(json["timings"]["main"].get("preamble").is_none());
        assert!(json["timings"]["main"].get("preamble_gap").is_none());
        assert!(json["timings"]["main"].get("frame_gap").is_none());
        assert_eq!(json["frames"]["A"]["checksum"]["from"], 0);
        assert_eq!(json["frames"]["A"]["checksum"]["to"], 6);
    }

    #[test]
    fn preamble_gap_order_and_extra_encodings_are_written() {
        let mut t = timing();
        t.preamble = vec![441, 429, 441];
        t.preamble_gap = 25000;
        t.frame_gap = 34000;
        let mut fields = minimal_fields();
        fields.push(field("swing", 48, 4, table(&[("false", 0), ("true", 15)])));
        fields.push(field("quiet", 52, 1, table(&[("false", 1), ("true", 0)])));
        let yaml = draft_model(&meta(), &t, BitOrder::Msb, &minimal_frames(), &fields, &[])
            .expect("draft");
        let model = load(&yaml);
        let json = files::yaml_to_json(&yaml).unwrap();
        assert_eq!(json["timings"]["main"]["bit_order"], "msb");
        assert_eq!(json["timings"]["main"]["preamble"][2], 441);
        assert_eq!(json["timings"]["main"]["preamble_gap"], 25000);
        assert_eq!(json["timings"]["main"]["frame_gap"], 34000);
        assert_eq!(json["fields"]["swing"]["type"], "bool");
        assert_eq!(json["fields"]["swing"]["on"], 15);
        // An inverted one-bit setting is a bool whose true is 0 and whose false is 1.
        assert_eq!(json["fields"]["quiet"]["on"], 0);
        assert_eq!(json["fields"]["quiet"]["off"], 1);
        let on = model
            .encode_state(
                r#"{"power":true,"mode":"cool","temp":25,"fan":"auto","swing":true,"quiet":true}"#,
            )
            .unwrap();
        let off = model
            .encode_state(
                r#"{"power":true,"mode":"cool","temp":25,"fan":"auto","swing":false,"quiet":true}"#,
            )
            .unwrap();
        assert_ne!(on, off);
        // The wave of a draft with a preamble and two frames' worth of timing is built by the core.
        assert!(model.encode_wave(&on).is_ok());
    }

    #[test]
    fn fixed_bits_under_fields_and_checksum_are_dropped() {
        let mut frames = minimal_frames();
        // Bit 16 is the power field, the whole of byte 7 is the checksum, and byte 3 is partly the mode.
        frames[0].2.extend([
            fixed(2, 0x00, 0xFF),
            fixed(3, 0x00, 0xF8),
            fixed(7, 0x12, 0xFF),
        ]);
        let yaml = draft_model(
            &meta(),
            &timing(),
            BitOrder::Lsb,
            &frames,
            &minimal_fields(),
            &[],
        )
        .expect("draft");
        let json = files::yaml_to_json(&yaml).unwrap();
        let entries = json["frames"]["A"]["fixed"].as_array().unwrap();
        let on_byte = |b: u64| entries.iter().find(|e| e["byte"] == b);
        // Byte 2 keeps only the bits the power field does not use; byte 3 keeps only the bits above the 4 mode bits.
        assert_eq!(on_byte(2).unwrap()["mask"], 0xFE);
        assert_eq!(on_byte(3).unwrap()["mask"], 0xF0);
        assert!(on_byte(7).is_none());
        load(&yaml);
    }

    #[test]
    fn commands_and_state_frames_are_separated() {
        let mut frames = minimal_frames();
        frames.push((
            "C".to_string(),
            8,
            vec![
                fixed(0, 0x11, 0xFF),
                fixed(4, 0x84, 0xFF),
                fixed(5, 0x08, 0xD8),
                fixed(7, 0x00, 0x01),
            ],
            sum8(7, 0, 6),
        ));
        let commands = vec![
            ("clean".to_string(), "C".to_string(), vec![(5usize, 0x0Cu8)]),
            ("sign".to_string(), "C".to_string(), vec![(5usize, 0x2Bu8)]),
        ];
        let yaml = draft_model(
            &meta(),
            &timing(),
            BitOrder::Lsb,
            &frames,
            &minimal_fields(),
            &commands,
        )
        .expect("draft");
        let json = files::yaml_to_json(&yaml).unwrap();
        assert_eq!(json["state"]["frames"], serde_json::json!(["A"]));
        assert_eq!(json["commands"]["clean"]["set"][0]["value"], 12);
        let c_fixed = json["frames"]["C"]["fixed"].as_array().unwrap();
        assert!(
            c_fixed.iter().all(|e| e["byte"] != 5 && e["byte"] != 7),
            "{c_fixed:?}"
        );
        let model = load(&yaml);
        let hex = model.encode_command("clean").expect("command");
        assert_eq!(&hex[..10], "1100000084");
        assert_eq!(&hex[10..12], "0C");
        assert_ne!(hex, model.encode_command("sign").unwrap());
    }

    #[test]
    fn draft_rejects_bad_key() {
        for bad in ["温度", "Temp", "1fan"] {
            let mut fields = minimal_fields();
            fields.push(field(bad, 48, 4, Encoding::Bool));
            let e = draft_model(
                &meta(),
                &timing(),
                BitOrder::Lsb,
                &minimal_frames(),
                &fields,
                &[],
            )
            .expect_err(bad);
            assert_eq!(e, AnalyzeError::BadName(bad.to_string()));
        }
        let commands = vec![("Clean".to_string(), "A".to_string(), vec![])];
        let e = draft_model(
            &meta(),
            &timing(),
            BitOrder::Lsb,
            &minimal_frames(),
            &minimal_fields(),
            &commands,
        )
        .expect_err("command name");
        assert_eq!(e, AnalyzeError::BadName("Clean".to_string()));
    }

    #[test]
    fn draft_rejects_unexpressible_input() {
        let draft = |fields: Vec<FieldSuggestion>| {
            draft_model(
                &meta(),
                &timing(),
                BitOrder::Lsb,
                &minimal_frames(),
                &fields,
                &[],
            )
        };
        let mut f = minimal_fields();
        f[2].encoding = Encoding::Linear {
            scale: 1,
            offset: 3,
        };
        assert!(matches!(draft(f), Err(AnalyzeError::Unsupported(_))));
        let mut f = minimal_fields();
        f[0].frame = "Z".to_string();
        assert!(matches!(draft(f), Err(AnalyzeError::Inconsistent(_))));
        let mut f = minimal_fields();
        f[1].bit = 62;
        assert!(matches!(draft(f), Err(AnalyzeError::Inconsistent(_))));
        let mut f = minimal_fields();
        f[1].encoding = table(&[("auto", 0), ("big", 99)]);
        assert!(matches!(draft(f), Err(AnalyzeError::Inconsistent(_))));
        let mut m = meta();
        m.model = "  ".to_string();
        let e = draft_model(
            &m,
            &timing(),
            BitOrder::Lsb,
            &minimal_frames(),
            &minimal_fields(),
            &[],
        );
        assert!(matches!(e, Err(AnalyzeError::BadName(_))));
        // Frames that only commands use leave no state frame.
        let frames = minimal_frames();
        let commands = vec![("go".to_string(), "A".to_string(), vec![(2usize, 1u8)])];
        let e = draft_model(&meta(), &timing(), BitOrder::Lsb, &frames, &[], &commands);
        assert!(matches!(e, Err(AnalyzeError::Inconsistent(_))));
    }

    #[test]
    fn key_rules() {
        for ok in ["temp", "a", "on_timer", "fan2", "x_1", "yes_no", "offset"] {
            assert!(key_is_valid(ok), "{ok}");
        }
        for bad in [
            "",
            "Temp",
            "1fan",
            "_x",
            "温度",
            "fan-speed",
            "a b",
            "tEmp",
            "true",
            "false",
            "null",
            "yes",
            "no",
            "on",
            "off",
        ] {
            assert!(!key_is_valid(bad), "{bad}");
        }
    }

    /// Signals made by the core from three states of the minimal definition.
    fn minimal_caps() -> (Vec<LabeledCapture>, DetectedTiming) {
        let model = load(
            &draft_model(
                &meta(),
                &timing(),
                BitOrder::Lsb,
                &minimal_frames(),
                &minimal_fields(),
                &[],
            )
            .unwrap(),
        );
        let states = [
            r#"{"power":true,"mode":"cool","temp":25,"fan":"auto"}"#,
            r#"{"power":false,"mode":"heat","temp":22,"fan":"1"}"#,
            r#"{"power":true,"mode":"dry","temp":28,"fan":"auto"}"#,
        ];
        let caps: Vec<LabeledCapture> = states
            .iter()
            .enumerate()
            .map(|(i, s)| {
                let hex = model.encode_state(s).unwrap();
                let mut settings = BTreeMap::new();
                settings.insert("temp".to_string(), SettingValue::Int(25 + i as i64));
                settings.insert("power".to_string(), SettingValue::Bool(i != 1));
                settings.insert("mode".to_string(), SettingValue::Name("cool".to_string()));
                LabeledCapture {
                    name: format!("cap_{i}"),
                    us: model.encode_wave(&hex).unwrap(),
                    settings,
                    command: None,
                }
            })
            .collect();
        let signals: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
        let t = detect_timing(&signals).expect("detect");
        (caps, t)
    }

    #[test]
    fn captures_text_is_read_back_by_the_checker_parser() {
        let (caps, t) = minimal_caps();
        let text = captures_text(&caps, &t, BitOrder::Lsb).expect("text");
        let parsed = files::parse_captures(&text).expect("parse");
        assert_eq!(parsed.len(), 3);
        for (cap, p) in caps.iter().zip(&parsed) {
            assert_eq!(p.name, cap.name);
            assert_eq!(p.us, cap.us);
            let bits = split_frames(&t, &cap.us).unwrap();
            assert_eq!(p.frames_hex.split(';').count(), bits.len());
        }
        assert_eq!(parsed[0].frames_hex, "11DA0103190A0012");
    }

    #[test]
    fn captures_text_rejects_unusable_names_and_bad_signals() {
        let (mut caps, t) = minimal_caps();
        caps[0].name = "a|b".to_string();
        assert!(matches!(
            captures_text(&caps, &t, BitOrder::Lsb),
            Err(AnalyzeError::BadName(_))
        ));
        let (mut caps, t) = minimal_caps();
        caps[1].us.truncate(30);
        assert!(captures_text(&caps, &t, BitOrder::Lsb).is_err());
    }

    #[test]
    fn expect_text_is_read_back_by_the_checker_parser() {
        let (mut caps, _) = minimal_caps();
        caps[2].settings.clear();
        caps[2].command = Some("clean".to_string());
        caps.push(LabeledCapture {
            name: "nothing_stated".to_string(),
            us: vec![1],
            settings: BTreeMap::new(),
            command: None,
        });
        let text = expect_text(&caps).expect("text");
        let lines = files::parse_expect(&text).expect("parse");
        assert_eq!(lines.len(), 3, "{text}");
        assert_eq!(lines[0].name, "cap_0");
        assert!(lines[0]
            .pairs
            .contains(&("power".to_string(), "1".to_string())));
        assert!(lines[0]
            .pairs
            .contains(&("temp".to_string(), "25".to_string())));
        assert!(lines[0]
            .pairs
            .contains(&("mode".to_string(), "cool".to_string())));
        assert!(lines[1]
            .pairs
            .contains(&("power".to_string(), "0".to_string())));
        assert_eq!(
            lines[2].pairs,
            vec![("cmd".to_string(), "clean".to_string())]
        );
    }

    #[test]
    fn names_that_the_files_cannot_hold_are_rejected() {
        let (caps, t) = minimal_caps();
        for bad in ["a b", "#x", "", "a=b", "a|b", "a\tb", "a\nb"] {
            let mut c = caps.clone();
            c[0].name = bad.to_string();
            assert_eq!(
                captures_text(&c, &t, BitOrder::Lsb),
                Err(AnalyzeError::BadName(bad.to_string())),
                "captures {bad:?}"
            );
            assert_eq!(
                expect_text(&c),
                Err(AnalyzeError::BadName(bad.to_string())),
                "expect {bad:?}"
            );
        }
        // A name value that the file cannot hold is refused too, not rewritten.
        let mut c = caps.clone();
        c[0].settings.insert(
            "mode".to_string(),
            SettingValue::Name("very cool".to_string()),
        );
        assert_eq!(
            expect_text(&c),
            Err(AnalyzeError::BadName("very cool".to_string()))
        );
        let mut c = caps;
        c[0].command = Some("Clean".to_string());
        assert!(expect_text(&c).is_err());
        assert!(name_is_valid("01_power_on_1") && name_is_valid("62_kaimin_8h"));
    }

    #[test]
    fn command_set_finds_the_changing_bytes() {
        let clean = vec![0x11, 0xDA, 0x27, 0x00, 0x84, 0x0C, 0x00, 0xA2];
        let sign = vec![0x11, 0xDA, 0x27, 0x00, 0x84, 0x2B, 0x00, 0xC1];
        let all = vec![clean.clone(), clean.clone(), sign.clone()];
        let cs = ChecksumGuess {
            kind: ChecksumKind::Sum8,
            at: 7,
            from: 0,
            to: 6,
        };
        assert_eq!(command_set(&all, &clean, Some(&cs)), vec![(5, 0x0C)]);
        assert_eq!(command_set(&all, &sign, Some(&cs)), vec![(5, 0x2B)]);
        // One command only: nothing changes, so nothing can be named.
        assert!(command_set(std::slice::from_ref(&clean), &clean, Some(&cs)).is_empty());
    }
}

#[cfg(test)]
mod fix_round_tests {
    use super::*;
    use crate::analyze::fields::NumericRange;
    use crate::analyze::frames::ChecksumKind;
    use crate::ffi::Model;
    use crate::files;

    fn meta() -> DraftMeta {
        DraftMeta {
            model: "m".to_string(),
            maker: "M".to_string(),
            remote: "R".to_string(),
            ac: vec![],
            author: "a".to_string(),
        }
    }

    fn timing() -> DetectedTiming {
        DetectedTiming {
            carrier_hz: 38000,
            preamble: vec![],
            preamble_gap: 0,
            header: vec![3000, 1500],
            bit_mark: 400,
            zero_space: 400,
            one_space: 1200,
            frame_gap: 0,
        }
    }

    fn frames() -> Vec<FrameInput> {
        vec![(
            "A".to_string(),
            8,
            vec![],
            Some(ChecksumGuess {
                kind: ChecksumKind::Sum8,
                at: 7,
                from: 0,
                to: 6,
            }),
        )]
    }

    fn fld(name: &str, bit: usize, width: usize, enc: Encoding) -> FieldSuggestion {
        FieldSuggestion {
            name: name.to_string(),
            frame: "A".to_string(),
            bit,
            width,
            encoding: enc,
            range: None,
        }
    }

    fn base_fields() -> Vec<FieldSuggestion> {
        let t = |p: &[(&str, u32)]| {
            Encoding::Table(p.iter().map(|(n, r)| (n.to_string(), *r)).collect())
        };
        vec![
            fld("power", 16, 1, Encoding::Bool),
            fld("mode", 24, 4, t(&[("auto", 0), ("cool", 3), ("heat", 4)])),
            fld(
                "temp",
                32,
                8,
                Encoding::Linear {
                    scale: 2,
                    offset: 0,
                },
            ),
            fld("fan", 40, 4, t(&[("1", 3), ("auto", 10)])),
        ]
    }

    #[test]
    fn draft_writes_the_range_of_a_number() {
        let mut fields = base_fields();
        fields[2].range = Some(NumericRange {
            min: 18,
            max: 32,
            per_mode: vec![("heat".to_string(), (14, 30))],
            default: 26,
        });
        let yaml = draft_model(&meta(), &timing(), BitOrder::Lsb, &frames(), &fields, &[]).unwrap();
        let json = files::yaml_to_json(&yaml).unwrap();
        let temp = &json["fields"]["temp"];
        assert_eq!(
            (temp["min"].as_i64(), temp["max"].as_i64()),
            (Some(18), Some(32))
        );
        assert_eq!(temp["ranges"]["heat"], serde_json::json!([14, 30]));
        assert_eq!(temp["default"], 26);
        let model = Model::load(&json.to_string()).expect("loads");
        let state = |t: i64| format!(r#"{{"power":true,"mode":"cool","temp":{t},"fan":"auto"}}"#);
        assert!(model.encode_state(&state(18)).is_ok());
        assert!(model.encode_state(&state(33)).is_err());
        // A range that is not ordered is refused.
        fields[2].range = Some(NumericRange {
            min: 30,
            max: 18,
            per_mode: vec![],
            default: 20,
        });
        assert!(draft_model(&meta(), &timing(), BitOrder::Lsb, &frames(), &fields, &[]).is_err());
    }

    #[test]
    fn huge_bit_numbers_are_errors_not_panics() {
        let mut fields = base_fields();
        fields[0].bit = usize::MAX;
        assert!(draft_model(&meta(), &timing(), BitOrder::Lsb, &frames(), &fields, &[]).is_err());
        let mut fields = base_fields();
        fields[0].bit = usize::MAX - 1;
        fields[0].width = 3;
        assert!(draft_model(&meta(), &timing(), BitOrder::Lsb, &frames(), &fields, &[]).is_err());
    }

    #[test]
    fn duplicate_command_names_are_an_analysis_error() {
        let mut fr = frames();
        fr.push(("C".to_string(), 8, vec![], None));
        let commands = vec![
            ("go".to_string(), "C".to_string(), vec![(2usize, 1u8)]),
            ("go".to_string(), "C".to_string(), vec![(2usize, 2u8)]),
        ];
        let e = draft_model(
            &meta(),
            &timing(),
            BitOrder::Lsb,
            &fr,
            &base_fields(),
            &commands,
        )
        .expect_err("duplicate");
        assert!(matches!(e, AnalyzeError::Inconsistent(_)), "{e:?}");
    }

    #[test]
    fn trim_fixed_under_fields_removes_only_the_bits_fields_use() {
        let mut model = serde_json::json!({
            "frames": { "B": { "fixed": [
                { "byte": 10, "value": 0, "mask": 3 },
                { "byte": 11, "value": 8, "mask": 8 },
                { "byte": 4, "value": 1 },
                { "byte": 12, "value": 0, "mask": 0x90, "when": { "mode": ["cool"] } }
            ] } },
            "fields": {
                "on_timer": { "type": "int", "frame": "B", "bit": 80, "width": 12 },
                "flag": { "type": "bool", "frame": "B", "bit": 99 }
            }
        });
        let n = trim_fixed_under_fields(&mut model).expect("trim");
        assert_eq!(n, 2);
        let fixed = model["frames"]["B"]["fixed"].as_array().unwrap();
        // Byte 10 is all timer: gone. Byte 11 mask 8 lies in the timer (bits 88..91): gone.
        assert_eq!(fixed.len(), 2, "{fixed:?}");
        assert_eq!(fixed[0]["byte"], 4);
        // Entries with `when` are left alone.
        assert_eq!(fixed[1]["mask"], 0x90);
        // A model without fields cannot be trimmed.
        assert!(trim_fixed_under_fields(&mut serde_json::json!({})).is_err());
    }
}
