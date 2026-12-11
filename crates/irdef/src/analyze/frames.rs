//! Frame-level analysis: groups signals by frame shape, finds fixed bits and the checksum byte, and picks the
//! bit order of each byte.
use super::timing::{bits_to_bytes, BitOrder};

/// Bits of one byte position that are the same in every frame.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize)]
pub struct FixedGuess {
    pub byte: usize,
    pub value: u8,
    pub mask: u8,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "lowercase")]
pub enum ChecksumKind {
    Sum8,
    Xor8,
}

/// A checksum guess. `from` and `to` are explicit even when they equal the core's default range
/// (`from` = 0, `to` = `at` - 1).
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize)]
pub struct ChecksumGuess {
    pub kind: ChecksumKind,
    pub at: usize,
    pub from: usize,
    pub to: usize,
}

/// The frame lengths of a signal, in bytes and in arrival order.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize)]
pub struct Shape {
    pub lengths: Vec<usize>,
}

/// Groups signals (each a list of frames of bits) by their frame lengths. Returns the signal indices of each
/// group, the largest group first and ties by first appearance. A frame whose bit count is not a multiple of 8
/// counts as `ceil(bits / 8)` bytes, so a truncated capture lands in its own group.
pub fn group_by_shape(signals: &[Vec<Vec<bool>>]) -> Vec<(Shape, Vec<usize>)> {
    let mut groups: Vec<(Shape, Vec<usize>)> = Vec::new();
    for (index, frames) in signals.iter().enumerate() {
        let lengths: Vec<usize> = frames.iter().map(|f| f.len().div_ceil(8)).collect();
        match groups.iter_mut().find(|(s, _)| s.lengths == lengths) {
            Some((_, members)) => members.push(index),
            None => groups.push((Shape { lengths }, vec![index])),
        }
    }
    // Stable sort keeps first-appearance order among equal sizes.
    groups.sort_by_key(|(_, members)| std::cmp::Reverse(members.len()));
    groups
}

/// True when all frames have the same length.
fn same_length(frames: &[Vec<u8>]) -> bool {
    frames.windows(2).all(|w| w[0].len() == w[1].len())
}

/// Finds the bits that never change across frames of the same length. A byte with no constant bit is omitted.
/// Frames of different lengths give an empty result.
pub fn detect_fixed(frames: &[Vec<u8>]) -> Vec<FixedGuess> {
    let Some(first) = frames.first() else {
        return Vec::new();
    };
    if !same_length(frames) {
        return Vec::new();
    }
    (0..first.len())
        .filter_map(|byte| {
            let changed = frames
                .iter()
                .fold(0u8, |acc, f| acc | (f[byte] ^ first[byte]));
            let mask = !changed;
            (mask != 0).then_some(FixedGuess {
                byte,
                value: first[byte] & mask,
                mask,
            })
        })
        .collect()
}

fn checksum_of(kind: ChecksumKind, bytes: &[u8]) -> u8 {
    match kind {
        ChecksumKind::Sum8 => bytes.iter().fold(0u8, |acc, &b| acc.wrapping_add(b)),
        ChecksumKind::Xor8 => bytes.iter().fold(0u8, |acc, &b| acc ^ b),
    }
}

/// Ranges `(from, to)` inside `lo..=hi`, widest first and then by `from`.
fn ranges_widest_first(lo: usize, hi: usize) -> Vec<(usize, usize)> {
    let mut ranges: Vec<(usize, usize)> = (lo..=hi)
        .flat_map(|from| (from..=hi).map(move |to| (from, to)))
        .collect();
    ranges.sort_by_key(|&(from, to)| (std::cmp::Reverse(to - from), from));
    ranges
}

/// Finds the checksum that holds in every frame. Candidates are tried in this order: the check byte last with
/// the default range (everything before it), the check byte last with other ranges (widest first), then the
/// check byte first. `Sum8` comes before `Xor8` for the same range. With few or identical frames the first
/// matching candidate is returned even though it may be ambiguous.
pub fn detect_checksum(frames: &[Vec<u8>]) -> Option<ChecksumGuess> {
    let first = frames.first()?;
    let n = first.len();
    if n < 2 || !same_length(frames) {
        return None;
    }
    let last = n - 1;

    let mut candidates: Vec<(usize, usize, usize)> = vec![(last, 0, last - 1)];
    candidates.extend(
        ranges_widest_first(0, last - 1)
            .into_iter()
            .filter(|&(from, to)| (from, to) != (0, last - 1))
            .map(|(from, to)| (last, from, to)),
    );
    candidates.extend(
        ranges_widest_first(1, last)
            .into_iter()
            .map(|(from, to)| (0, from, to)),
    );

    for (at, from, to) in candidates {
        for kind in [ChecksumKind::Sum8, ChecksumKind::Xor8] {
            if frames
                .iter()
                .all(|f| f[at] == checksum_of(kind, &f[from..=to]))
            {
                return Some(ChecksumGuess { kind, at, from, to });
            }
        }
    }
    None
}

/// Chooses the bit order from frames of one shape: the order in which a checksum byte is found wins. When both
/// orders or neither give one, `Lsb` is returned.
pub fn choose_bit_order(frames_bits: &[Vec<bool>]) -> BitOrder {
    let found = |order: BitOrder| -> bool {
        let bytes: Option<Vec<Vec<u8>>> = frames_bits
            .iter()
            .map(|bits| bits_to_bytes(bits, order))
            .collect();
        bytes.is_some_and(|b| detect_checksum(&b).is_some())
    };
    match (found(BitOrder::Lsb), found(BitOrder::Msb)) {
        (false, true) => BitOrder::Msb,
        _ => BitOrder::Lsb,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::analyze::timing::{detect_timing, split_frames};
    use crate::ffi::Model;
    use crate::files;
    use serde_json::{json, Value};
    use std::collections::BTreeMap;

    const ROOT: &str = env!("CARGO_MANIFEST_DIR");

    fn signals() -> Vec<Vec<u32>> {
        let path = format!("{ROOT}/../../models/daikin/arc469a19/captures.txt");
        let text = std::fs::read_to_string(path).expect("captures.txt");
        files::parse_captures(&text)
            .expect("parse captures")
            .into_iter()
            .map(|c| c.us)
            .collect()
    }

    /// Frames of bits of every capture.
    fn arc_bit_frames() -> Vec<Vec<Vec<bool>>> {
        let sigs = signals();
        let t = detect_timing(&sigs).expect("detect");
        sigs.iter()
            .map(|s| split_frames(&t, s).expect("split"))
            .collect()
    }

    /// All frames of all captures as LSB bytes, keyed by frame length.
    fn arc_frames_by_len() -> BTreeMap<usize, Vec<Vec<u8>>> {
        let mut by_len: BTreeMap<usize, Vec<Vec<u8>>> = BTreeMap::new();
        for frames in arc_bit_frames() {
            for bits in frames {
                let bytes = bits_to_bytes(&bits, BitOrder::Lsb).expect("whole bytes");
                by_len.entry(bytes.len()).or_default().push(bytes);
            }
        }
        by_len
    }

    #[test]
    fn arc469a19_shapes() {
        let groups = group_by_shape(&arc_bit_frames());
        assert_eq!(groups.len(), 2, "{groups:?}");
        assert_eq!(groups[0].0.lengths, vec![20, 19]);
        assert_eq!(groups[1].0.lengths, vec![8]);
        assert!(groups[0].1.len() >= groups[1].1.len());
        assert_eq!(groups[0].1.len() + groups[1].1.len(), 73);
    }

    #[test]
    fn arc469a19_fixed_covers_model() {
        let path = format!("{ROOT}/../../models/daikin/arc469a19/model.yaml");
        let model = files::yaml_to_json(&std::fs::read_to_string(path).expect("model.yaml"))
            .expect("model json");
        let by_len = arc_frames_by_len();
        for (name, len) in [("A", 20usize), ("C", 8usize)] {
            let guesses = detect_fixed(&by_len[&len]);
            let entries = model["frames"][name]["fixed"].as_array().expect("fixed");
            assert!(!entries.is_empty());
            for entry in entries {
                let byte = entry["byte"].as_u64().expect("byte") as usize;
                let value = entry["value"].as_u64().expect("value") as u8;
                let mask = entry["mask"].as_u64().map_or(0xFF, |m| m as u8);
                let g = guesses
                    .iter()
                    .find(|g| g.byte == byte)
                    .unwrap_or_else(|| panic!("frame {name} byte {byte} not found"));
                assert_eq!(g.mask & mask, mask, "frame {name} byte {byte}: {g:?}");
                assert_eq!(
                    g.value & mask,
                    value & mask,
                    "frame {name} byte {byte}: {g:?}"
                );
            }
        }
    }

    #[test]
    fn arc469a19_checksum_sum8_last() {
        for (len, frames) in arc_frames_by_len() {
            let g = detect_checksum(&frames).unwrap_or_else(|| panic!("no checksum for {len}"));
            assert_eq!(
                g,
                ChecksumGuess {
                    kind: ChecksumKind::Sum8,
                    at: len - 1,
                    from: 0,
                    to: len - 2
                }
            );
        }
        assert_eq!(
            arc_frames_by_len().keys().copied().collect::<Vec<_>>(),
            vec![8, 19, 20]
        );
    }

    /// A one-frame model of 8 bytes. Bytes 0, 1 and 6 are fixed; bytes 2..=5 hold the fields.
    fn model_json(bit_order: &str, checksum: Value) -> String {
        json!({
            "schema": 1,
            "model": "analyze-test",
            "timings": { "t": { "carrier_hz": 38000, "header": [3000, 1500], "bit_mark": 400,
                                "zero_space": 400, "one_space": 1200, "frame_gap": 20000,
                                "bit_order": bit_order } },
            "frames": { "A": { "length": 8, "checksum": checksum, "fixed": [
                { "byte": 0, "value": 17 }, { "byte": 1, "value": 218 }, { "byte": 6, "value": 51 } ] } },
            "state": { "frames": ["A"], "protocol": { "timing": "t" } },
            "fields": {
                "power": { "type": "bool", "frame": "A", "bit": 16 },
                "mode": { "type": "enum", "frame": "A", "bit": 24, "width": 4,
                          "values": { "auto": 0, "dry": 2, "cool": 3, "heat": 4, "fan": 6 } },
                "temp": { "type": "int", "frame": "A", "bit": 32, "width": 8, "min": 16, "max": 32 },
                "fan": { "type": "enum", "frame": "A", "bit": 40, "width": 4,
                         "values": { "auto": 10, "low": 3, "high": 5 } }
            }
        })
        .to_string()
    }

    const STATES: [&str; 6] = [
        r#"{"power":true,"mode":"cool","temp":18,"fan":"low"}"#,
        r#"{"power":false,"mode":"heat","temp":22,"fan":"high"}"#,
        r#"{"power":true,"mode":"dry","temp":25,"fan":"auto"}"#,
        r#"{"power":true,"mode":"fan","temp":28,"fan":"low"}"#,
        r#"{"power":false,"mode":"auto","temp":30,"fan":"high"}"#,
        r#"{"power":true,"mode":"cool","temp":31,"fan":"auto"}"#,
    ];

    fn state_hexes(model: &Model) -> Vec<String> {
        STATES
            .iter()
            .map(|s| model.encode_state(s).expect("encode_state"))
            .collect()
    }

    fn hex_bytes(hex: &str) -> Vec<u8> {
        (0..hex.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).expect("hex"))
            .collect()
    }

    #[test]
    fn checksum_range_detected() {
        let model = Model::load(&model_json(
            "lsb",
            json!({ "type": "xor8", "at": 7, "from": 2, "to": 5 }),
        ))
        .expect("load");
        let frames: Vec<Vec<u8>> = state_hexes(&model).iter().map(|h| hex_bytes(h)).collect();
        assert_eq!(frames.len(), 6);
        assert_eq!(
            detect_checksum(&frames),
            Some(ChecksumGuess {
                kind: ChecksumKind::Xor8,
                at: 7,
                from: 2,
                to: 5
            })
        );
    }

    #[test]
    fn msb_order_chosen_by_checksum() {
        let model = Model::load(&model_json("msb", json!({ "type": "sum8" }))).expect("load");
        let signals: Vec<Vec<u32>> = state_hexes(&model)
            .iter()
            .map(|h| model.encode_wave(h).expect("encode_wave"))
            .collect();
        let t = detect_timing(&signals).expect("detect");
        let frames_bits: Vec<Vec<bool>> = signals
            .iter()
            .flat_map(|s| split_frames(&t, s).expect("split"))
            .collect();
        assert_eq!(frames_bits.len(), 6);
        let lsb: Vec<Vec<u8>> = frames_bits
            .iter()
            .map(|b| bits_to_bytes(b, BitOrder::Lsb).unwrap())
            .collect();
        assert_eq!(detect_checksum(&lsb), None, "the LSB reading must not fit");
        assert_eq!(choose_bit_order(&frames_bits), BitOrder::Msb);
    }

    #[test]
    fn lsb_is_chosen_when_both_or_neither_fit() {
        // A one-byte frame has no checksum in either order, and no frames at all gives no checksum: both are Lsb.
        let single = vec![vec![true, false, false, true, true, true, false, true]; 1];
        assert_eq!(choose_bit_order(&single), BitOrder::Lsb);
        assert_eq!(choose_bit_order(&[]), BitOrder::Lsb);
    }

    #[test]
    fn edge_inputs_do_not_panic() {
        assert!(detect_fixed(&[]).is_empty());
        assert!(detect_fixed(&[vec![1, 2], vec![1]]).is_empty());
        assert_eq!(detect_checksum(&[]), None);
        assert_eq!(detect_checksum(&[vec![1]]), None);
        assert_eq!(detect_checksum(&[vec![1, 2], vec![1]]), None);
        // A single frame: every bit is fixed.
        let g = detect_fixed(&[vec![0xAB]]);
        assert_eq!(
            g,
            vec![FixedGuess {
                byte: 0,
                value: 0xAB,
                mask: 0xFF
            }]
        );
        // A truncated frame (13 bits) forms its own shape.
        let signals = vec![
            vec![vec![true; 24]],
            vec![vec![true; 13]],
            vec![vec![false; 24]],
        ];
        let groups = group_by_shape(&signals);
        assert_eq!(groups[0].1, vec![0, 2]);
        assert_eq!(groups[1].0.lengths, vec![2]);
        assert_eq!(groups[1].1, vec![1]);
    }
}
