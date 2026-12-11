//! Readers for the model folder files: `model.yaml` (-> JSON), `captures.txt` and `expect.txt`.
use std::fs;
use std::path::Path;

/// Converts a YAML definition to a JSON value (object key order is kept).
pub fn yaml_to_json(yaml: &str) -> Result<serde_json::Value, String> {
    serde_yaml::from_str::<serde_json::Value>(yaml).map_err(|e| format!("yaml: {e}"))
}

pub fn read_text(path: &Path) -> Result<String, String> {
    let bytes = fs::read(path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
    decode_text(&bytes, path)
}

/// Decodes file bytes as UTF-8, dropping a leading UTF-8 BOM. A UTF-16 BOM is an error, since such a file
/// would otherwise fail later with a confusing message.
fn decode_text(bytes: &[u8], path: &Path) -> Result<String, String> {
    if bytes.starts_with(&[0xFF, 0xFE]) || bytes.starts_with(&[0xFE, 0xFF]) {
        return Err(format!("{} is UTF-16; save it as UTF-8", path.display()));
    }
    let bytes = bytes.strip_prefix(&[0xEF, 0xBB, 0xBF][..]).unwrap_or(bytes);
    String::from_utf8(bytes.to_vec()).map_err(|e| format!("cannot read {}: {e}", path.display()))
}

pub struct Capture {
    pub name: String,
    /// Upper-case hex, frames separated by ';'.
    pub frames_hex: String,
    /// Durations in microseconds, starting with a mark.
    pub us: Vec<u32>,
}

/// `captures.txt`: one `name|hex;hex|d,d,d,...` per line. Blank lines and lines starting with `#` are skipped.
pub fn parse_captures(text: &str) -> Result<Vec<Capture>, String> {
    let mut out = Vec::new();
    for (i, raw) in text.lines().enumerate() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let at = |msg: &str| format!("captures.txt line {}: {msg}", i + 1);
        let parts: Vec<&str> = line.split('|').collect();
        if parts.len() != 3 {
            return Err(at("expected name|frames_hex|durations"));
        }
        let mut us = Vec::new();
        for d in parts[2].split(',').map(str::trim).filter(|d| !d.is_empty()) {
            us.push(d.parse::<u32>().map_err(|_| at(&format!("bad duration '{d}'")))?);
        }
        if us.is_empty() {
            return Err(at("no durations"));
        }
        out.push(Capture { name: parts[0].trim().to_string(), frames_hex: parts[1].trim().to_uppercase(), us });
    }
    Ok(out)
}

pub struct ExpectLine {
    pub name: String,
    pub pairs: Vec<(String, String)>,
}

/// `expect.txt`: one `name|key=value key=value ...` per line. Lines starting with `#` and blank lines are skipped.
pub fn parse_expect(text: &str) -> Result<Vec<ExpectLine>, String> {
    let mut out = Vec::new();
    for (i, raw) in text.lines().enumerate() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let at = |msg: &str| format!("expect.txt line {}: {msg}", i + 1);
        let (name, rest) = line.split_once('|').ok_or_else(|| at("expected name|key=value ..."))?;
        let mut pairs = Vec::new();
        for item in rest.split_whitespace() {
            let (k, v) = item.split_once('=').ok_or_else(|| at(&format!("'{item}' is not key=value")))?;
            pairs.push((k.to_string(), v.to_string()));
        }
        if pairs.is_empty() {
            return Err(at("no key=value pairs"));
        }
        out.push(ExpectLine { name: name.trim().to_string(), pairs });
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn captures_are_parsed() {
        let c = parse_captures("# c\n\na|aa;BB|1,2,3\r\n").unwrap();
        assert_eq!(c.len(), 1);
        assert_eq!((c[0].name.as_str(), c[0].frames_hex.as_str()), ("a", "AA;BB"));
        assert_eq!(c[0].us, vec![1, 2, 3]);
        assert!(parse_captures("a|AA").is_err());
        assert!(parse_captures("a|AA|1,x").is_err());
    }

    #[test]
    fn expect_is_parsed() {
        let e = parse_expect("# note\nx|power=1 mode=cool\n").unwrap();
        assert_eq!(e.len(), 1);
        assert_eq!(e[0].name, "x");
        assert_eq!(e[0].pairs, vec![("power".into(), "1".into()), ("mode".into(), "cool".into())]);
        assert!(parse_expect("x|power").is_err());
    }

    #[test]
    fn utf8_bom_is_stripped() {
        let t = decode_text(b"\xEF\xBB\xBFa|AA|1\n", Path::new("x.txt")).unwrap();
        assert_eq!(t, "a|AA|1\n");
        assert_eq!(decode_text(b"plain", Path::new("x.txt")).unwrap(), "plain");
        let c = parse_captures(&decode_text(b"\xEF\xBB\xBFa|AA|1\n", Path::new("x.txt")).unwrap()).unwrap();
        assert_eq!(c[0].name, "a");
    }

    #[test]
    fn utf16_is_rejected() {
        for bom in [[0xFFu8, 0xFE], [0xFE, 0xFF]] {
            let e = decode_text(&bom, Path::new("captures.txt")).unwrap_err();
            assert!(e.contains("UTF-16") && e.contains("UTF-8") && e.contains("captures.txt"), "{e}");
        }
    }
}
