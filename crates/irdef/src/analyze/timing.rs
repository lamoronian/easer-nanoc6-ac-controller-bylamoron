//! Detects the pulse-distance timing of captured signals and cuts signals into frames of bits.
use std::fmt;

/// Tolerance used to match an interval to a timing class (same as the firmware: +-25%).
const TOLERANCE: f64 = 0.25;

/// Timing values in microseconds, averaged over the captures and rounded.
#[derive(Debug, Clone, PartialEq, Eq, serde::Serialize)]
pub struct DetectedTiming {
    pub carrier_hz: u32,
    pub preamble: Vec<u32>,
    pub preamble_gap: u32,
    /// `[mark, space]`.
    pub header: Vec<u32>,
    pub bit_mark: u32,
    pub zero_space: u32,
    pub one_space: u32,
    pub frame_gap: u32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "lowercase")]
pub enum BitOrder {
    Lsb,
    Msb,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum AnalyzeError {
    NotPulseDistance(String),
    TooFewSignals(usize),
    Inconsistent(String),
    /// A name that cannot be used as a key, a frame name or a file entry.
    BadName(String),
    /// A result the draft cannot express in `model.yaml`.
    Unsupported(String),
}

impl fmt::Display for AnalyzeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            AnalyzeError::NotPulseDistance(why) => {
                write!(f, "The signal is not pulse-distance coded: {why}.")
            }
            AnalyzeError::TooFewSignals(n) => {
                write!(
                    f,
                    "At least one captured signal is needed, but {n} were given."
                )
            }
            AnalyzeError::Inconsistent(why) => write!(f, "The signal is inconsistent: {why}."),
            AnalyzeError::BadName(name) => write!(f, "The name '{name}' is not allowed here."),
            AnalyzeError::Unsupported(why) => write!(f, "This is not supported: {why}."),
        }
    }
}

impl std::error::Error for AnalyzeError {}

/// A mark at least this many times the signal's median mark is the header mark (bit marks dominate the median).
const HEADER_MARK_FACTOR: u32 = 3;

/// The long space must be at least this many times the short space.
const MIN_SPLIT_RATIO: f64 = 1.7;

/// A space longer than the header mark ends a frame (the frame gap). Shared by detection and splitting.
fn is_frame_gap(space: u32, header_mark: u32) -> bool {
    space > header_mark
}

fn near(value: u32, target: u32) -> bool {
    let (v, t) = (f64::from(value), f64::from(target));
    t > 0.0 && (v - t).abs() <= t * TOLERANCE
}

fn mean(values: &[u32]) -> u32 {
    if values.is_empty() {
        return 0;
    }
    let sum: f64 = values.iter().map(|&v| f64::from(v)).sum();
    (sum / values.len() as f64).round() as u32
}

fn not_pd(why: &str) -> AnalyzeError {
    AnalyzeError::NotPulseDistance(why.to_string())
}

/// What one signal looks like before the timing classes are known.
struct RawSignal {
    preamble: Vec<u32>,
    preamble_gap: u32,
    header: [u32; 2],
    bit_marks: Vec<u32>,
    bit_spaces: Vec<u32>,
    frame_gaps: Vec<u32>,
    /// The frames the signal holds (a frame gap followed by another header starts one).
    frames: usize,
}

/// Cuts one signal into preamble, first header, bit marks/spaces and frame gaps without knowing the classes.
fn scan_signal(us: &[u32]) -> Result<RawSignal, AnalyzeError> {
    let mut marks: Vec<u32> = us.iter().step_by(2).copied().collect();
    marks.sort_unstable();
    let threshold = marks
        .get(marks.len() / 2)
        .copied()
        .unwrap_or(0)
        .saturating_mul(HEADER_MARK_FACTOR);
    let h = (0..us.len())
        .step_by(2)
        .find(|&i| us[i] >= threshold && us[i] > 0)
        .ok_or_else(|| not_pd("no header mark was found"))?;
    if h + 1 >= us.len() {
        return Err(not_pd("the signal ends inside the header"));
    }
    let (preamble, preamble_gap) = if h == 0 {
        (Vec::new(), 0)
    } else {
        (us[..h - 1].to_vec(), us[h - 1])
    };
    let mut raw = RawSignal {
        preamble,
        preamble_gap,
        header: [us[h], us[h + 1]],
        bit_marks: Vec::new(),
        bit_spaces: Vec::new(),
        frame_gaps: Vec::new(),
        frames: 1,
    };
    let mut header_mark = us[h];
    let mut q = h + 2;
    while q < us.len() {
        raw.bit_marks.push(us[q]);
        let Some(&space) = us.get(q + 1) else { break };
        if is_frame_gap(space, header_mark) {
            raw.frame_gaps.push(space);
            // The next frame starts with its own header; skip it.
            if q + 3 >= us.len() {
                break;
            }
            header_mark = us[q + 2];
            raw.frames += 1;
            q += 4;
        } else {
            raw.bit_spaces.push(space);
            q += 2;
        }
    }
    Ok(raw)
}

/// Checks one signal on its own, before the timing of all signals is known: it must have a header mark and bits
/// after it. Returns how many frames it holds.
pub fn check_signal(us: &[u32]) -> Result<usize, AnalyzeError> {
    let raw = scan_signal(us)?;
    if raw.bit_marks.is_empty() || raw.bit_spaces.is_empty() {
        return Err(not_pd("no bits follow the header"));
    }
    Ok(raw.frames)
}

fn median(sorted: &[u32]) -> u32 {
    sorted[sorted.len() / 2]
}

/// Splits sorted spaces into a short and a long group at the largest ratio step.
fn split_two_groups(sorted: &[u32]) -> Result<(&[u32], &[u32]), AnalyzeError> {
    let mut best = None;
    let mut best_ratio = 1.0;
    for i in 1..sorted.len() {
        let ratio = f64::from(sorted[i]) / f64::from(sorted[i - 1].max(1));
        if ratio > best_ratio {
            best_ratio = ratio;
            best = Some(i);
        }
    }
    match best {
        Some(i) if best_ratio >= 1.5 => Ok(sorted.split_at(i)),
        _ => Err(not_pd(
            "the bit spaces do not fall into a short and a long group",
        )),
    }
}

pub fn detect_timing(signals: &[Vec<u32>]) -> Result<DetectedTiming, AnalyzeError> {
    if signals.is_empty() {
        return Err(AnalyzeError::TooFewSignals(0));
    }
    let raws = signals
        .iter()
        .map(|s| scan_signal(s))
        .collect::<Result<Vec<_>, _>>()?;

    let preamble_len = raws[0].preamble.len();
    if raws.iter().any(|r| r.preamble.len() != preamble_len) {
        return Err(AnalyzeError::Inconsistent(
            "the signals have preambles of different lengths".to_string(),
        ));
    }
    let preamble: Vec<u32> = (0..preamble_len)
        .map(|i| mean(&raws.iter().map(|r| r.preamble[i]).collect::<Vec<_>>()))
        .collect();
    let preamble_gap = mean(&raws.iter().map(|r| r.preamble_gap).collect::<Vec<_>>());
    let header = vec![
        mean(&raws.iter().map(|r| r.header[0]).collect::<Vec<_>>()),
        mean(&raws.iter().map(|r| r.header[1]).collect::<Vec<_>>()),
    ];

    let mut marks: Vec<u32> = raws
        .iter()
        .flat_map(|r| r.bit_marks.iter().copied())
        .collect();
    let mut spaces: Vec<u32> = raws
        .iter()
        .flat_map(|r| r.bit_spaces.iter().copied())
        .collect();
    let gaps: Vec<u32> = raws
        .iter()
        .flat_map(|r| r.frame_gaps.iter().copied())
        .collect();
    if marks.is_empty() || spaces.is_empty() {
        return Err(not_pd("no bits follow the header"));
    }
    marks.sort_unstable();
    spaces.sort_unstable();

    let mark_median = median(&marks);
    if marks.iter().any(|&m| !near(m, mark_median)) {
        return Err(not_pd("the bit marks are not all the same length"));
    }
    let (zeros, ones) = split_two_groups(&spaces)?;
    if zeros.iter().any(|&s| !near(s, median(zeros)))
        || ones.iter().any(|&s| !near(s, median(ones)))
    {
        return Err(not_pd("the bit spaces are not tight around two lengths"));
    }

    if f64::from(median(ones)) < MIN_SPLIT_RATIO * f64::from(median(zeros)) {
        return Err(not_pd(
            "the long bit space is less than 1.7 times the short one, so zero and one cannot be told apart",
        ));
    }

    Ok(DetectedTiming {
        carrier_hz: 38000,
        preamble,
        preamble_gap,
        header,
        bit_mark: mean(&marks),
        zero_space: mean(zeros),
        one_space: mean(ones),
        frame_gap: mean(&gaps),
    })
}

/// Classifies a bit space as zero (false) or one (true): it must lie within the tolerance of a class,
/// and when both bands match, the nearer class center wins.
fn classify_space(t: &DetectedTiming, space: u32) -> Option<bool> {
    let zero = near(space, t.zero_space).then(|| space.abs_diff(t.zero_space));
    let one = near(space, t.one_space).then(|| space.abs_diff(t.one_space));
    match (zero, one) {
        (Some(z), Some(o)) => Some(o < z),
        (Some(_), None) => Some(false),
        (None, Some(_)) => Some(true),
        (None, None) => None,
    }
}

/// Cuts a signal into frames of bits, in arrival order. Preamble and header are not bits, and the stop mark
/// at the end of each frame is not a bit.
///
/// A signal cut mid-frame is reported as `Inconsistent` when the frame is not a whole number of bytes or the
/// stop mark is missing. A cut that lands exactly on a byte boundary right after a mark cannot be detected
/// here; the frame-length cross-check across captures belongs to the next analysis step.
///
/// In `DetectedTiming`, an empty `preamble` with `preamble_gap == 0` means "no preamble", and
/// `frame_gap == 0` means "not measured" (no capture had a second frame).
pub fn split_frames(t: &DetectedTiming, us: &[u32]) -> Result<Vec<Vec<bool>>, AnalyzeError> {
    let inconsistent = |why: String| AnalyzeError::Inconsistent(why);
    if t.header.len() != 2 {
        return Err(inconsistent(
            "the timing has no [mark, space] header".to_string(),
        ));
    }
    // Preamble: its intervals, then the gap.
    let mut pos = 0;
    let lead: Vec<u32> = t
        .preamble
        .iter()
        .copied()
        .chain((t.preamble_gap > 0).then_some(t.preamble_gap))
        .collect();
    for want in &lead {
        match us.get(pos) {
            None => {
                return Err(inconsistent(
                    "the signal is truncated inside the preamble".to_string(),
                ))
            }
            Some(&v) if near(v, *want) => pos += 1,
            Some(&v) => {
                return Err(inconsistent(format!(
                    "interval {pos} ({v} us) does not fit the preamble"
                )))
            }
        }
    }

    let mut frames: Vec<Vec<bool>> = Vec::new();
    while pos < us.len() {
        let index = frames.len();
        let (Some(&hm), Some(&hs)) = (us.get(pos), us.get(pos + 1)) else {
            return Err(inconsistent(
                "the signal is truncated inside a header".to_string(),
            ));
        };
        if !near(hm, t.header[0]) || !near(hs, t.header[1]) {
            let why = if index == 0 {
                format!("the first header ({hm}, {hs} us) does not match the detected header")
            } else {
                format!(
                    "the header of frame {} ({hm}, {hs} us) differs from the first one, and per-frame header timings are not supported",
                    index + 1
                )
            };
            return Err(inconsistent(why));
        }
        pos += 2;

        let mut bits = Vec::new();
        loop {
            let Some(&mark) = us.get(pos) else {
                return Err(inconsistent(
                    "the signal is cut off without a stop mark".to_string(),
                ));
            };
            if !near(mark, t.bit_mark) {
                return Err(inconsistent(format!(
                    "interval {pos} ({mark} us) fits no mark class"
                )));
            }
            let Some(&space) = us.get(pos + 1) else {
                // Stop mark at the very end of the signal.
                pos += 1;
                break;
            };
            if is_frame_gap(space, t.header[0]) {
                // Stop mark followed by the frame gap.
                pos += 2;
                break;
            } else if let Some(bit) = classify_space(t, space) {
                bits.push(bit);
            } else {
                return Err(inconsistent(format!(
                    "interval {} ({space} us) fits no space class",
                    pos + 1
                )));
            }
            pos += 2;
        }
        if bits.is_empty() || !bits.len().is_multiple_of(8) {
            return Err(inconsistent(format!(
                "frame {} has {} bits, so the signal looks truncated",
                index + 1,
                bits.len()
            )));
        }
        frames.push(bits);
    }
    if frames.is_empty() {
        return Err(inconsistent("the signal has no frame".to_string()));
    }
    Ok(frames)
}

pub fn bits_to_bytes(bits: &[bool], order: BitOrder) -> Option<Vec<u8>> {
    if !bits.len().is_multiple_of(8) {
        return None;
    }
    Some(
        bits.chunks(8)
            .map(|chunk| {
                chunk.iter().enumerate().fold(0u8, |acc, (i, &bit)| {
                    let shift = if order == BitOrder::Lsb { i } else { 7 - i };
                    acc | (u8::from(bit) << shift)
                })
            })
            .collect(),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::files;

    const ROOT: &str = env!("CARGO_MANIFEST_DIR");

    fn captures() -> Vec<files::Capture> {
        let path = format!("{ROOT}/../../models/daikin/arc469a19/captures.txt");
        let text = std::fs::read_to_string(path).expect("captures.txt");
        files::parse_captures(&text).expect("parse captures")
    }

    fn signals() -> Vec<Vec<u32>> {
        captures().into_iter().map(|c| c.us).collect()
    }

    fn model_timing() -> serde_json::Value {
        let path = format!("{ROOT}/../../models/daikin/arc469a19/model.yaml");
        let text = std::fs::read_to_string(path).expect("model.yaml");
        files::yaml_to_json(&text).expect("model json")["timings"]["daikin"].clone()
    }

    fn within(actual: u32, expected: f64, pct: f64) -> bool {
        (f64::from(actual) - expected).abs() <= expected * pct
    }

    fn model_u32(v: &serde_json::Value, key: &str) -> f64 {
        v[key]
            .as_f64()
            .unwrap_or_else(|| panic!("model value {key}"))
    }

    #[test]
    fn arc469a19_timing_matches_model() {
        let t = detect_timing(&signals()).expect("detect");
        let m = model_timing();
        assert_eq!(t.carrier_hz, 38000);
        assert_eq!(t.preamble.len(), 11);
        for (got, want) in t.preamble.iter().zip(m["preamble"].as_array().unwrap()) {
            assert!(
                within(*got, want.as_f64().unwrap(), 0.10),
                "preamble {got} vs {want}"
            );
        }
        assert!(
            within(t.preamble_gap, model_u32(&m, "preamble_gap"), 0.10),
            "{t:?}"
        );
        assert_eq!(t.header.len(), 2);
        let h = m["header"].as_array().unwrap();
        assert!(within(t.header[0], h[0].as_f64().unwrap(), 0.10), "{t:?}");
        assert!(within(t.header[1], h[1].as_f64().unwrap(), 0.10), "{t:?}");
        assert!(within(t.bit_mark, model_u32(&m, "bit_mark"), 0.10), "{t:?}");
        assert!(
            within(t.zero_space, model_u32(&m, "zero_space"), 0.10),
            "{t:?}"
        );
        assert!(
            within(t.one_space, model_u32(&m, "one_space"), 0.10),
            "{t:?}"
        );
        assert!(
            within(t.frame_gap, model_u32(&m, "frame_gap"), 0.10),
            "{t:?}"
        );
    }

    #[test]
    fn arc469a19_bytes_match_captures() {
        let caps = captures();
        assert_eq!(caps.len(), 73);
        let sigs: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
        let t = detect_timing(&sigs).expect("detect");
        for c in &caps {
            let frames = split_frames(&t, &c.us).unwrap_or_else(|e| panic!("{}: {e}", c.name));
            let hex: Vec<String> = frames
                .iter()
                .map(|bits| {
                    let bytes = bits_to_bytes(bits, BitOrder::Lsb).expect("whole bytes");
                    bytes.iter().map(|b| format!("{b:02X}")).collect::<String>()
                })
                .collect();
            assert_eq!(hex.join(";"), c.frames_hex.to_uppercase(), "{}", c.name);
        }
    }

    #[test]
    fn noise_is_not_pulse_distance() {
        // xorshift32 with a fixed seed.
        let mut x: u32 = 0x1234_5678;
        let mut next = move || {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            x
        };
        let noise: Vec<u32> = (0..300).map(|_| 100 + next() % 6000).collect();
        match detect_timing(&[noise]) {
            Err(AnalyzeError::NotPulseDistance(_)) => {}
            other => panic!("expected NotPulseDistance, got {other:?}"),
        }
    }

    #[test]
    fn check_signal_counts_frames_and_refuses_noise() {
        let caps = captures();
        for c in &caps {
            let frames = check_signal(&c.us).unwrap_or_else(|e| panic!("{}: {e}", c.name));
            assert_eq!(frames, c.frames_hex.split(';').count(), "{}", c.name);
        }
        assert!(matches!(check_signal(&[]), Err(AnalyzeError::NotPulseDistance(_))));
        assert!(matches!(check_signal(&[9000]), Err(AnalyzeError::NotPulseDistance(_))));
        assert!(matches!(check_signal(&[9000, 4500, 560]), Err(AnalyzeError::NotPulseDistance(_))));
        // Marks of one length only: no header stands out.
        assert!(matches!(check_signal(&[500; 41]), Err(AnalyzeError::NotPulseDistance(_))));
    }

    #[test]
    fn too_few_signals() {
        assert_eq!(detect_timing(&[]), Err(AnalyzeError::TooFewSignals(0)));
    }

    #[test]
    fn truncated_capture_is_reported() {
        let sigs = signals();
        let t = detect_timing(&sigs).expect("detect");
        let long = sigs.iter().find(|s| s.len() > 101).expect("a long capture");
        let cut = &long[..101];
        match split_frames(&t, cut) {
            Err(AnalyzeError::Inconsistent(_)) => {}
            other => panic!("expected Inconsistent, got {other:?}"),
        }
        // Odd and tiny inputs must not panic.
        for n in 0..30 {
            let _ = split_frames(&t, &long[..n]);
        }
        let _ = split_frames(&t, &[]);
        let _ = detect_timing(&[vec![]]);
        let _ = detect_timing(&[long[..101].to_vec()]);
    }

    #[test]
    fn per_frame_headers_unsupported() {
        let sigs = signals();
        let t = detect_timing(&sigs).expect("detect");
        let mut sig = sigs
            .iter()
            .find(|s| s.len() > 600)
            .expect("two-frame capture")
            .clone();
        // Second header sits right after the first frame gap (the only space longer than 20000 after the preamble).
        let gap = (12..sig.len())
            .find(|&i| i % 2 == 1 && sig[i] > 20000)
            .expect("frame gap");
        sig[gap + 1] = 6000;
        sig[gap + 2] = 3000;
        match split_frames(&t, &sig) {
            Err(AnalyzeError::Inconsistent(msg)) => {
                let text = AnalyzeError::Inconsistent(msg).to_string();
                assert!(text.contains("not supported"), "{text}");
            }
            other => panic!("expected Inconsistent, got {other:?}"),
        }
    }

    /// Builds a synthetic pulse-distance signal (header 2400/600, mark 600, zero 600, one `one`), LSB first.
    fn synth(frames: &[&[u8]], with_preamble: bool, one: u32) -> Vec<u32> {
        let mut us = Vec::new();
        if with_preamble {
            // Bit-sized marks in the preamble must still count as preamble.
            us.extend([600, 600, 600, 600, 600, 15000]);
        }
        for (k, frame) in frames.iter().enumerate() {
            if k > 0 {
                us.push(20000);
            }
            us.extend([2400, 600]);
            for byte in *frame {
                for bit in 0..8 {
                    us.push(600);
                    us.push(if byte >> bit & 1 == 1 { one } else { 600 });
                }
            }
            us.push(600);
        }
        us
    }

    fn synth_roundtrip(with_preamble: bool) {
        let a: &[&[u8]] = &[&[0xA5, 0x3C, 0xFF], &[0x01, 0x80]];
        let b: &[&[u8]] = &[&[0x0F, 0xF0, 0x55], &[0xAA, 0x12]];
        let sigs = vec![synth(a, with_preamble, 1200), synth(b, with_preamble, 1200)];
        let t = detect_timing(&sigs).expect("detect");
        assert_eq!(t.header, vec![2400, 600]);
        assert_eq!((t.bit_mark, t.zero_space, t.one_space), (600, 600, 1200));
        assert_eq!(t.frame_gap, 20000);
        if with_preamble {
            assert_eq!(t.preamble, vec![600; 5]);
            assert_eq!(t.preamble_gap, 15000);
        } else {
            assert!(t.preamble.is_empty());
            assert_eq!(t.preamble_gap, 0);
        }
        for (sig, want) in sigs.iter().zip([a, b]) {
            let got: Vec<Vec<u8>> = split_frames(&t, sig)
                .expect("split")
                .iter()
                .map(|f| bits_to_bytes(f, BitOrder::Lsb).unwrap())
                .collect();
            let want: Vec<Vec<u8>> = want.iter().map(|f| f.to_vec()).collect();
            assert_eq!(got, want);
        }
    }

    #[test]
    fn synthetic_protocol_with_small_header_decodes() {
        synth_roundtrip(true);
    }

    #[test]
    fn synthetic_protocol_without_preamble_decodes() {
        synth_roundtrip(false);
    }

    #[test]
    fn space_between_classes_goes_to_nearer_class() {
        // zero 600, one 1020 (ratio 1.7). A space of 840 (1.4x zero) is nearer to one.
        let sigs = vec![synth(&[&[0xA5, 0x3C]], true, 1020)];
        let t = detect_timing(&sigs).expect("detect");
        let mut sig = sigs[0].clone();
        // First bit space of the first frame: header ends at index 6+2, bit 0 space at 6+2+1.
        sig[9] = 840;
        let frames = split_frames(&t, &sig).expect("split");
        // 0xA5 bit 0 is 1; 840 is nearer to one, so the byte is unchanged.
        assert_eq!(
            bits_to_bytes(&frames[0], BitOrder::Lsb).unwrap(),
            vec![0xA5, 0x3C]
        );
        // Outside both classes' tolerance is still rejected.
        sig[9] = 300;
        assert!(matches!(
            split_frames(&t, &sig),
            Err(AnalyzeError::Inconsistent(_))
        ));
    }

    #[test]
    fn close_zero_and_one_are_not_pulse_distance() {
        // ratio 1.6 < 1.7
        let sigs = vec![synth(&[&[0xA5, 0x3C, 0x0F]], true, 960)];
        match detect_timing(&sigs) {
            Err(AnalyzeError::NotPulseDistance(why)) => assert!(why.contains("1.7"), "{why}"),
            other => panic!("expected NotPulseDistance, got {other:?}"),
        }
    }

    #[test]
    fn bits_to_bytes_orders_and_length() {
        let bits = [
            true, false, false, false, false, false, false, true, true, true, false, false, false,
            false, false, false,
        ];
        assert_eq!(bits_to_bytes(&bits, BitOrder::Lsb), Some(vec![0x81, 0x03]));
        assert_eq!(bits_to_bytes(&bits, BitOrder::Msb), Some(vec![0x81, 0xC0]));
        assert_eq!(bits_to_bytes(&bits[..15], BitOrder::Lsb), None);
        assert_eq!(bits_to_bytes(&bits[..7], BitOrder::Msb), None);
        assert_eq!(bits_to_bytes(&[], BitOrder::Lsb), Some(vec![]));
    }

    #[test]
    fn header_below_old_fixed_threshold_is_found() {
        // Header mark 1680 us (< 2000) with bit marks of 420 us.
        let a: &[&[u8]] = &[&[0xA5, 0x3C], &[0x01]];
        let sig: Vec<u32> = synth(a, true, 1200).iter().map(|&v| v * 7 / 10).collect();
        let t = detect_timing(std::slice::from_ref(&sig)).expect("detect");
        assert_eq!(t.header, vec![1680, 420]);
        assert_eq!(t.preamble.len(), 5);
        let frames = split_frames(&t, &sig).expect("split");
        assert_eq!(
            bits_to_bytes(&frames[0], BitOrder::Lsb).unwrap(),
            vec![0xA5, 0x3C]
        );
    }
}
