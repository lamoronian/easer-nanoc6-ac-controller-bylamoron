//! Field suggestions: finds the bits a setting lives in, from captures labeled with what the user had set.
use super::draft::{key_is_valid, name_is_valid};
use super::frames::detect_checksum;
use super::timing::{bits_to_bytes, split_frames, AnalyzeError, BitOrder, DetectedTiming};
use std::cmp::Reverse;
use std::collections::{BTreeMap, BTreeSet};

/// What the user told the app one setting was.
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Hash, serde::Serialize, serde::Deserialize)]
#[serde(untagged)]
pub enum SettingValue {
    Bool(bool),
    Int(i64),
    Name(String),
}

impl SettingValue {
    /// The name this value gets in a table encoding (and in `expect.txt` for `Int` and `Name`).
    fn table_name(&self) -> String {
        match self {
            SettingValue::Bool(b) => b.to_string(),
            SettingValue::Int(n) => n.to_string(),
            SettingValue::Name(s) => s.clone(),
        }
    }
}

/// One captured signal and what the user said about it: the settings they had on the remote's screen
/// (only the ones they stated), or the command they pressed.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
pub struct LabeledCapture {
    pub name: String,
    pub us: Vec<u32>,
    pub settings: BTreeMap<String, SettingValue>,
    pub command: Option<String>,
}

/// How a setting's values are written into its bits.
///
/// `Linear`: the bits hold `value * scale + offset` (the core's `scale`; it has no `offset`, so
/// `suggest_field` only returns `offset == 0`). `Table`: a name for each raw value; a `Bool` setting that
/// is not a plain 0/1 bit is a table with the names `true` and `false`.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Encoding {
    Bool,
    Linear { scale: i64, offset: i64 },
    Table(Vec<(String, u32)>),
}

/// What the captures showed about a numeric setting: the extremes, the extremes in each mode that was stated
/// in the same captures when narrower than the overall ones (the shape of `ranges` in `model.yaml`; a capture
/// that states no mode counts for every mode) and the value stated most often.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
pub struct NumericRange {
    pub min: i64,
    pub max: i64,
    /// `(mode name, (min, max))`, sorted by mode name.
    pub per_mode: Vec<(String, (i64, i64))>,
    /// The most frequently stated value; on a tie the smaller one.
    pub default: i64,
}

/// Where a setting lives. `bit` counts from the start of the frame as `byte * 8 + bit` (bit 0 = the least
/// significant bit of the byte), the same numbering as `model.yaml`.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize, serde::Deserialize)]
pub struct FieldSuggestion {
    pub name: String,
    pub frame: String,
    pub bit: usize,
    pub width: usize,
    pub encoding: Encoding,
    /// `Some` only for numbers (`Linear`, or a `Table` of integers).
    pub range: Option<NumericRange>,
}

/// The widest value the core accepts.
const MAX_WIDTH: usize = 32;

/// A run inside one byte that fills at least this many of its bits is widened to the whole byte.
const BYTE_SNAP_MIN: usize = 5;

/// A capture that states the setting, cut into frames of bytes.
struct Row<'a> {
    value: &'a SettingValue,
    settings: &'a BTreeMap<String, SettingValue>,
    frames: Vec<Vec<u8>>,
}

fn bit_at(frame: &[u8], p: usize) -> bool {
    (frame[p / 8] >> (p % 8)) & 1 == 1
}

fn inconsistent(why: String) -> AnalyzeError {
    AnalyzeError::Inconsistent(why)
}

/// Suggests where the setting `name` lives, from the captures that state it.
///
/// Per bit, a bit is *informative* when it differs between captures and every value of the setting always
/// shows the same bit there (the checksum byte is left out). Adjacent informative bits form a run. A run is a
/// candidate when it tells every value of the setting apart. Among candidates the one that differs in most
/// "clean pairs" (two captures whose stated settings differ only in this one) wins, then the shortest, then
/// the lowest. A run inside one byte that fills most of it is widened to the whole byte (a `scale` shows up as
/// low bits that never change).
pub fn suggest_field(
    name: &str,
    caps: &[LabeledCapture],
    timing: &DetectedTiming,
    frame_names: &[String],
    order: BitOrder,
) -> Result<FieldSuggestion, AnalyzeError> {
    if !key_is_valid(name) {
        return Err(AnalyzeError::BadName(name.to_string()));
    }
    if frame_names.is_empty() {
        return Err(inconsistent("no frame name was given".to_string()));
    }

    // Cut every capture that states the setting into frames of bytes.
    let mut rows: Vec<Row> = Vec::new();
    for cap in caps.iter().filter(|c| c.command.is_none()) {
        let Some(value) = cap.settings.get(name) else {
            continue;
        };
        let bits = split_frames(timing, &cap.us).map_err(|e| match e {
            AnalyzeError::Inconsistent(why) => inconsistent(format!("capture {}: {why}", cap.name)),
            other => other,
        })?;
        let frames: Option<Vec<Vec<u8>>> = bits.iter().map(|b| bits_to_bytes(b, order)).collect();
        let frames = frames.ok_or_else(|| {
            inconsistent(format!(
                "capture {} has a frame that is not whole bytes",
                cap.name
            ))
        })?;
        rows.push(Row {
            value,
            settings: &cap.settings,
            frames,
        });
    }
    if rows.is_empty() {
        return Err(AnalyzeError::TooFewSignals(0));
    }
    // A name that the data files cannot hold would make `expect.txt` and the draft disagree.
    for r in &rows {
        if let SettingValue::Name(s) = r.value {
            if !name_is_valid(s) {
                return Err(AnalyzeError::BadName(s.clone()));
            }
        }
    }

    // Keep the largest group of captures that have the expected frames.
    let mut groups: Vec<(Vec<usize>, Vec<Row>)> = Vec::new();
    for row in rows
        .into_iter()
        .filter(|r| r.frames.len() == frame_names.len())
    {
        let lens: Vec<usize> = row.frames.iter().map(Vec::len).collect();
        match groups.iter_mut().find(|(l, _)| *l == lens) {
            Some((_, members)) => members.push(row),
            None => groups.push((lens, vec![row])),
        }
    }
    groups.sort_by_key(|(_, members)| Reverse(members.len()));
    let Some((lens, rows)) = groups.into_iter().next() else {
        return Err(inconsistent(format!(
            "no capture that states '{name}' has {} frames",
            frame_names.len()
        )));
    };

    let distinct: BTreeSet<&SettingValue> = rows.iter().map(|r| r.value).collect();
    if distinct.len() < 2 {
        return Err(inconsistent(format!(
            "'{name}' has the same value in every capture, so no bit can be tied to it"
        )));
    }

    // Per frame and bit: does each value of the setting always show the same bit?
    let mut consistent: Vec<Vec<bool>> = Vec::new();
    let mut informative: Vec<Vec<bool>> = Vec::new();
    for (fi, &len) in lens.iter().enumerate() {
        let checksum_at = detect_checksum(
            &rows
                .iter()
                .map(|r| r.frames[fi].clone())
                .collect::<Vec<_>>(),
        )
        .map(|g| g.at);
        let mut cons = vec![false; len * 8];
        let mut info = vec![false; len * 8];
        for p in 0..len * 8 {
            let mut seen: BTreeMap<&SettingValue, bool> = BTreeMap::new();
            let (mut any0, mut any1, mut ok) = (false, false, true);
            for r in &rows {
                let b = bit_at(&r.frames[fi], p);
                any0 |= !b;
                any1 |= b;
                if *seen.entry(r.value).or_insert(b) != b {
                    ok = false;
                }
            }
            let on_checksum = checksum_at == Some(p / 8);
            cons[p] = ok;
            info[p] = ok && any0 && any1 && !on_checksum;
        }
        consistent.push(cons);
        informative.push(info);
    }
    if !informative.iter().flatten().any(|&b| b) {
        return Err(inconsistent(format!(
            "no bit depends on '{name}' alone: the same value shows different bits, or no bit changes"
        )));
    }

    // Pairs of captures whose stated settings differ only in this setting.
    let clean_pairs: Vec<(usize, usize)> = (0..rows.len())
        .flat_map(|i| (i + 1..rows.len()).map(move |j| (i, j)))
        .filter(|&(i, j)| {
            rows[i].value != rows[j].value
                && rows[i]
                    .settings
                    .iter()
                    .all(|(k, v)| k == name || rows[j].settings.get(k).is_none_or(|w| w == v))
        })
        .collect();

    // Candidate runs: (frame, low bit, high bit).
    let raw_of = |r: &Row, fi: usize, lo: usize, hi: usize| -> u64 {
        (lo..=hi).fold(0u64, |acc, p| {
            acc | (u64::from(bit_at(&r.frames[fi], p)) << (p - lo))
        })
    };
    // The best run so far: its ranking key and (frame, low bit, high bit).
    type Key = (usize, Reverse<usize>, Reverse<usize>, Reverse<usize>);
    let mut best: Option<(Key, (usize, usize, usize))> = None;
    for (fi, info) in informative.iter().enumerate() {
        let mut p = 0;
        while p < info.len() {
            if !info[p] {
                p += 1;
                continue;
            }
            let lo = p;
            while p < info.len() && info[p] {
                p += 1;
            }
            let hi = p - 1;
            let width = hi - lo + 1;
            if width > MAX_WIDTH {
                continue;
            }
            let mut by_value: BTreeMap<&SettingValue, u64> = BTreeMap::new();
            for r in &rows {
                by_value.insert(r.value, raw_of(r, fi, lo, hi));
            }
            let raws: BTreeSet<u64> = by_value.values().copied().collect();
            if raws.len() != by_value.len() {
                continue;
            }
            let support = clean_pairs
                .iter()
                .filter(|&&(i, j)| raw_of(&rows[i], fi, lo, hi) != raw_of(&rows[j], fi, lo, hi))
                .count();
            let key = (support, Reverse(width), Reverse(fi), Reverse(lo));
            if best.as_ref().is_none_or(|(k, _)| key > *k) {
                best = Some((key, (fi, lo, hi)));
            }
        }
    }
    let Some((_, (fi, mut lo, mut hi))) = best else {
        return Err(inconsistent(format!(
            "no bit range gives each of the {} values of '{name}' a different number",
            distinct.len()
        )));
    };

    // A value that fills most of one byte is taken to be the whole byte. Low bits that never change are
    // what a `scale` looks like: a temperature times 2 has bit 0 always 0.
    let width = hi - lo + 1;
    let byte_lo = lo / 8 * 8;
    if lo / 8 == hi / 8
        && (BYTE_SNAP_MIN..8).contains(&width)
        && (byte_lo..byte_lo + 8)
            .filter(|p| !(lo..=hi).contains(p))
            .all(|p| rows.iter().all(|r| !bit_at(&r.frames[fi], p)))
    {
        lo = byte_lo;
        hi = byte_lo + 7;
    }
    let width = hi - lo + 1;

    let mut pairs: BTreeMap<&SettingValue, u32> = BTreeMap::new();
    for r in &rows {
        pairs.insert(r.value, raw_of(r, fi, lo, hi) as u32);
    }
    let encoding = choose_encoding(name, width, &pairs)?;
    let range = numeric_range(&rows);
    Ok(FieldSuggestion {
        name: name.to_string(),
        frame: frame_names[fi].clone(),
        bit: lo,
        width,
        encoding,
        range,
    })
}

/// The range of a numeric setting, or `None` when any stated value is not an integer.
fn numeric_range(rows: &[Row]) -> Option<NumericRange> {
    let mut values: Vec<(i64, Option<&str>)> = Vec::new();
    for r in rows {
        let SettingValue::Int(n) = r.value else {
            return None;
        };
        let mode = match r.settings.get("mode") {
            Some(SettingValue::Name(m)) => Some(m.as_str()),
            _ => None,
        };
        values.push((*n, mode));
    }
    let min = values.iter().map(|v| v.0).min()?;
    let max = values.iter().map(|v| v.0).max()?;
    // A capture that does not state its mode could be in any mode, so its value counts for every mode; a
    // mode keeps a range of its own only when that is narrower than the overall one.
    let unstated = values.iter().filter(|v| v.1.is_none()).map(|v| v.0);
    let (u_min, u_max) = (unstated.clone().min(), unstated.max());
    let mut per_mode: BTreeMap<String, (i64, i64)> = BTreeMap::new();
    for (n, mode) in &values {
        if let Some(m) = mode {
            let e = per_mode.entry((*m).to_string()).or_insert((*n, *n));
            e.0 = e.0.min(*n);
            e.1 = e.1.max(*n);
        }
    }
    for e in per_mode.values_mut() {
        e.0 = e.0.min(u_min.unwrap_or(e.0));
        e.1 = e.1.max(u_max.unwrap_or(e.1));
    }
    per_mode.retain(|_, r| *r != (min, max));
    let mut counts: BTreeMap<i64, usize> = BTreeMap::new();
    for (n, _) in &values {
        *counts.entry(*n).or_insert(0) += 1;
    }
    // Ascending order with a strict comparison keeps the smaller value on a tie.
    let mut default = min;
    let mut best = 0;
    for (n, c) in &counts {
        if *c > best {
            best = *c;
            default = *n;
        }
    }
    Some(NumericRange {
        min,
        max,
        per_mode: per_mode.into_iter().collect(),
        default,
    })
}

/// `raw = value * scale` for every pair, with an integer `scale` of at least 1.
fn linear_scale(pairs: &[(i64, u32)]) -> Option<i64> {
    let mut scale: Option<i64> = None;
    for &(v, raw) in pairs {
        let raw = i64::from(raw);
        if v == 0 {
            if raw != 0 {
                return None;
            }
            continue;
        }
        if v < 0 || raw % v != 0 || raw / v < 1 {
            return None;
        }
        let s = raw / v;
        if scale.is_some_and(|t| t != s) {
            return None;
        }
        scale = Some(s);
    }
    scale
}

fn choose_encoding(
    name: &str,
    width: usize,
    pairs: &BTreeMap<&SettingValue, u32>,
) -> Result<Encoding, AnalyzeError> {
    let all_bool = pairs.keys().all(|v| matches!(v, SettingValue::Bool(_)));
    let all_int = pairs.keys().all(|v| matches!(v, SettingValue::Int(_)));
    let all_name = pairs.keys().all(|v| matches!(v, SettingValue::Name(_)));
    if !(all_bool || all_int || all_name) {
        return Err(inconsistent(format!(
            "'{name}' has values of different kinds (yes/no, number and name)"
        )));
    }
    if all_bool {
        let raw = |b: bool| pairs.get(&SettingValue::Bool(b)).copied();
        if width == 1 && raw(false) == Some(0) && raw(true) == Some(1) {
            return Ok(Encoding::Bool);
        }
    }
    if all_int {
        let ints: Vec<(i64, u32)> = pairs
            .iter()
            .filter_map(|(v, &raw)| match v {
                SettingValue::Int(n) => Some((*n, raw)),
                _ => None,
            })
            .collect();
        if let Some(scale) = linear_scale(&ints) {
            return Ok(Encoding::Linear { scale, offset: 0 });
        }
    }
    let mut table: Vec<(String, u32)> = pairs
        .iter()
        .map(|(v, &raw)| (v.table_name(), raw))
        .collect();
    table.sort_by(|a, b| (a.1, &a.0).cmp(&(b.1, &b.0)));
    Ok(Encoding::Table(table))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::analyze::timing::detect_timing;
    use crate::files;
    use serde_json::Value;

    const ROOT: &str = env!("CARGO_MANIFEST_DIR");

    fn read(file: &str) -> String {
        let path = format!("{ROOT}/../../models/daikin/arc469a19/{file}");
        std::fs::read_to_string(path).expect(file)
    }

    /// The kind each ARC469A19 item has, as the app's screen would know it.
    fn setting(key: &str, text: &str) -> SettingValue {
        match key {
            "power" | "swing" | "odekake" | "streamer" | "kazenaisu" => {
                SettingValue::Bool(text == "1")
            }
            "mode" | "fan" => SettingValue::Name(text.to_string()),
            _ => SettingValue::Int(text.parse().expect("number")),
        }
    }

    /// Every ARC469A19 capture labeled from `expect.txt` (the items written there are what the user told).
    fn arc_caps() -> Vec<LabeledCapture> {
        let expects = files::parse_expect(&read("expect.txt")).expect("expect");
        files::parse_captures(&read("captures.txt"))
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
                        if k == "cmd" {
                            cap.command = Some(v.clone());
                        } else {
                            cap.settings.insert(k.clone(), setting(k, v));
                        }
                    }
                }
                cap
            })
            .collect()
    }

    fn arc_timing(caps: &[LabeledCapture]) -> DetectedTiming {
        let signals: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
        detect_timing(&signals).expect("detect")
    }

    fn frame_names() -> Vec<String> {
        vec!["A".to_string(), "B".to_string()]
    }

    fn suggest(name: &str, caps: &[LabeledCapture]) -> Result<FieldSuggestion, AnalyzeError> {
        suggest_field(
            name,
            caps,
            &arc_timing(&arc_caps()),
            &frame_names(),
            BitOrder::Lsb,
        )
    }

    fn hand_field(name: &str) -> Value {
        files::yaml_to_json(&read("model.yaml")).expect("model")["fields"][name].clone()
    }

    /// The hand-written `values` of an enum as `(name, raw)` sorted by raw value.
    fn hand_table(name: &str) -> Vec<(String, u32)> {
        let mut table: Vec<(String, u32)> = hand_field(name)["values"]
            .as_object()
            .expect("values")
            .iter()
            .map(|(k, v)| (k.clone(), v.as_u64().expect("raw") as u32))
            .collect();
        table.sort_by(|a, b| (a.1, &a.0).cmp(&(b.1, &b.0)));
        table
    }

    #[test]
    fn arc469a19_temp_location() {
        let s = suggest("temp", &arc_caps()).expect("suggest");
        let hand = hand_field("temp");
        assert_eq!(s.frame, hand["frame"].as_str().unwrap());
        assert_eq!(s.bit as u64, hand["bit"].as_u64().unwrap());
        assert_eq!(s.width as u64, hand["width"].as_u64().unwrap());
        assert_eq!(
            s.encoding,
            Encoding::Linear {
                scale: 2,
                offset: 0
            }
        );
    }

    #[test]
    fn arc469a19_mode_table() {
        let s = suggest("mode", &arc_caps()).expect("suggest");
        let hand = hand_field("mode");
        assert_eq!(
            (s.frame.as_str(), s.bit as u64),
            ("B", hand["bit"].as_u64().unwrap())
        );
        // The top bit of the hand-written nibble never changes in the captures, so 3 bits are enough.
        assert!((3..=4).contains(&s.width), "{s:?}");
        assert_eq!(s.encoding, Encoding::Table(hand_table("mode")));
    }

    #[test]
    fn arc469a19_power_bool() {
        let s = suggest("power", &arc_caps()).expect("suggest");
        let hand = hand_field("power");
        assert_eq!((s.frame.as_str(), s.width), ("B", 1));
        assert_eq!(s.bit as u64, hand["bit"].as_u64().unwrap());
        assert_eq!(s.encoding, Encoding::Bool);
    }

    #[test]
    fn arc469a19_fan_table() {
        let s = suggest("fan", &arc_caps()).expect("suggest");
        let hand = hand_field("fan");
        assert_eq!((s.frame.as_str(), s.width), ("B", 4));
        assert_eq!(s.bit as u64, hand["bit"].as_u64().unwrap());
        assert_eq!(s.encoding, Encoding::Table(hand_table("fan")));
    }

    #[test]
    fn arc469a19_swing_is_a_wide_bool_table() {
        let s = suggest("swing", &arc_caps()).expect("suggest");
        let hand = hand_field("swing");
        assert_eq!((s.frame.as_str(), s.width), ("B", 4));
        assert_eq!(s.bit as u64, hand["bit"].as_u64().unwrap());
        assert_eq!(
            s.encoding,
            Encoding::Table(vec![("false".to_string(), 0), ("true".to_string(), 15)])
        );
    }

    #[test]
    fn same_value_with_different_bits_is_inconsistent() {
        // Claim that the "power off" capture was power on as well: the value 1 then shows two different bits.
        let mut caps = arc_caps();
        let off = caps
            .iter_mut()
            .find(|c| c.name == "02_power_off")
            .expect("capture");
        off.settings
            .insert("power".to_string(), SettingValue::Bool(true));
        let e = suggest("power", &caps).expect_err("must fail");
        assert!(matches!(e, AnalyzeError::Inconsistent(_)), "{e:?}");
        assert!(e.to_string().ends_with('.'), "{e}");
    }

    #[test]
    fn one_value_only_is_inconsistent() {
        let caps: Vec<LabeledCapture> = arc_caps()
            .into_iter()
            .filter(|c| c.settings.get("power") == Some(&SettingValue::Bool(true)))
            .collect();
        let e = suggest("power", &caps).expect_err("must fail");
        assert!(matches!(e, AnalyzeError::Inconsistent(_)), "{e:?}");
    }

    #[test]
    fn unknown_setting_and_bad_names_are_errors() {
        assert_eq!(
            suggest("nosuch", &arc_caps()),
            Err(AnalyzeError::TooFewSignals(0))
        );
        assert_eq!(
            suggest("Temp", &arc_caps()),
            Err(AnalyzeError::BadName("Temp".to_string()))
        );
        let t = arc_timing(&arc_caps());
        assert!(suggest_field("power", &arc_caps(), &t, &[], BitOrder::Lsb).is_err());
    }

    #[test]
    fn commands_are_not_used_as_state() {
        // A command capture that wrongly states a setting must not disturb the result.
        let mut caps = arc_caps();
        let clean = caps
            .iter_mut()
            .find(|c| c.command.is_some())
            .expect("command");
        clean
            .settings
            .insert("power".to_string(), SettingValue::Bool(true));
        assert_eq!(
            suggest("power", &caps).expect("suggest").encoding,
            Encoding::Bool
        );
    }
}

#[cfg(test)]
mod fix_round_tests {
    use super::*;
    use crate::analyze::timing::detect_timing;
    use crate::ffi::Model;
    use crate::files;

    const ROOT: &str = env!("CARGO_MANIFEST_DIR");

    fn arc_caps() -> Vec<LabeledCapture> {
        let read = |f: &str| {
            std::fs::read_to_string(format!("{ROOT}/../../models/daikin/arc469a19/{f}")).unwrap()
        };
        let expects = files::parse_expect(&read("expect.txt")).unwrap();
        files::parse_captures(&read("captures.txt"))
            .unwrap()
            .into_iter()
            .map(|c| {
                let mut settings = BTreeMap::new();
                for l in expects.iter().filter(|l| l.name == c.name) {
                    for (k, v) in &l.pairs {
                        let value = match k.as_str() {
                            "power" | "swing" | "odekake" | "streamer" | "kazenaisu" => {
                                SettingValue::Bool(v == "1")
                            }
                            "mode" | "fan" => SettingValue::Name(v.clone()),
                            "cmd" => continue,
                            _ => SettingValue::Int(v.parse().unwrap()),
                        };
                        settings.insert(k.clone(), value);
                    }
                }
                LabeledCapture {
                    name: c.name,
                    us: c.us,
                    settings,
                    command: None,
                }
            })
            .collect()
    }

    fn suggest(name: &str, caps: &[LabeledCapture]) -> Result<FieldSuggestion, AnalyzeError> {
        let all = arc_caps();
        let signals: Vec<Vec<u32>> = all.iter().map(|c| c.us.clone()).collect();
        let t = detect_timing(&signals).unwrap();
        let frames = vec!["A".to_string(), "B".to_string()];
        suggest_field(name, caps, &t, &frames, BitOrder::Lsb)
    }

    #[test]
    fn temp_range_has_extremes_and_most_stated_default() {
        let r = suggest("temp", &arc_caps())
            .unwrap()
            .range
            .expect("a range");
        assert_eq!((r.min, r.max, r.default), (25, 32, 26));
        // Captures that state a temperature but no mode could be in any mode, so no mode is narrower.
        assert!(r.per_mode.is_empty(), "{:?}", r.per_mode);
    }

    #[test]
    fn per_mode_ranges_come_from_captures_that_state_the_mode() {
        let caps: Vec<LabeledCapture> = arc_caps()
            .into_iter()
            .filter(|c| c.settings.contains_key("temp") && c.settings.contains_key("mode"))
            .collect();
        let r = suggest("temp", &caps).unwrap().range.expect("a range");
        assert_eq!((r.min, r.max, r.default), (25, 30, 26));
        let per_mode: BTreeMap<&str, (i64, i64)> =
            r.per_mode.iter().map(|m| (m.0.as_str(), m.1)).collect();
        assert_eq!(per_mode.get("cool"), Some(&(26, 26)));
        assert_eq!(per_mode.get("heat"), Some(&(30, 30)));
        assert_eq!(per_mode.get("fan"), Some(&(25, 25)));
        assert_eq!(per_mode.len(), 3);
    }

    #[test]
    fn default_tie_goes_to_the_smaller_value() {
        let caps: Vec<LabeledCapture> = arc_caps()
            .into_iter()
            .filter(|c| c.name == "10_cool_temp_up" || c.name == "12_cool_temp_down2")
            .collect();
        let r = suggest("temp", &caps).unwrap().range.expect("a range");
        assert_eq!((r.min, r.max, r.default), (25, 27, 25));
        assert!(r.per_mode.is_empty());
    }

    #[test]
    fn bool_and_name_fields_have_no_range() {
        for name in ["power", "mode", "fan", "swing"] {
            assert_eq!(suggest(name, &arc_caps()).unwrap().range, None, "{name}");
        }
    }

    #[test]
    fn name_values_the_files_cannot_hold_are_refused() {
        let mut caps = arc_caps();
        let c = caps.iter_mut().find(|c| c.name == "04_mode_1").unwrap();
        c.settings.insert(
            "mode".to_string(),
            SettingValue::Name("very hot".to_string()),
        );
        assert_eq!(
            suggest("mode", &caps),
            Err(AnalyzeError::BadName("very hot".to_string()))
        );
    }

    /// A temperature in bits 16..=20 of a byte whose bit 7 is a constant 1 (a fixed flag).
    #[test]
    fn byte_snap_never_absorbs_a_constant_one_bit() {
        let model = Model::load(
            &serde_json::json!({
                "schema": 1, "model": "snap",
                "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                                    "zero_space": 400, "one_space": 1200 } },
                "frames": { "A": { "length": 8, "checksum": { "type": "sum8" }, "fixed": [
                    { "byte": 0, "value": 17 }, { "byte": 2, "value": 128, "mask": 128 } ] } },
                "state": { "frames": ["A"], "protocol": { "timing": "t" } },
                "fields": {
                    "power": { "type": "bool", "frame": "A", "bit": 24 },
                    "mode": { "type": "enum", "frame": "A", "bit": 32, "width": 4,
                              "values": { "auto": 0, "cool": 3 } },
                    "temp": { "type": "int", "frame": "A", "bit": 16, "width": 7 },
                    "fan": { "type": "enum", "frame": "A", "bit": 40, "width": 4,
                             "values": { "auto": 10 } }
                }
            })
            .to_string(),
        )
        .expect("load");
        let caps: Vec<LabeledCapture> = [3, 9, 17, 30]
            .iter()
            .map(|&t| {
                let state = format!(r#"{{"power":true,"mode":"cool","temp":{t},"fan":"auto"}}"#);
                let hex = model.encode_state(&state).unwrap();
                let mut settings = BTreeMap::new();
                settings.insert("temp".to_string(), SettingValue::Int(t));
                LabeledCapture {
                    name: format!("t{t}"),
                    us: model.encode_wave(&hex).unwrap(),
                    settings,
                    command: None,
                }
            })
            .collect();
        let signals: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
        let t = detect_timing(&signals).unwrap();
        let s = suggest_field("temp", &caps, &t, &["A".to_string()], BitOrder::Lsb).unwrap();
        // The five changing bits stay five wide; bit 23 (constant 1) is not taken in.
        assert_eq!((s.bit, s.width), (16, 5), "{s:?}");
        assert_eq!(
            s.encoding,
            Encoding::Linear {
                scale: 1,
                offset: 0
            }
        );
    }
}
