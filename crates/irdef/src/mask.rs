//! Hides Matter pairing codes in text that is shown or stored (device log lines).

/// Replaces `MT:` / `MT%3A` payloads with `MT:<code>` / `MT%3A<code>` and runs of 11 or more digits
/// (a single `-` or space may sit between two digits) with `<code>`.
pub fn mask_codes(s: &str) -> String {
    mask_digits(&mask_payload(s))
}

fn is_payload_byte(b: u8) -> bool {
    b.is_ascii_digit() || b.is_ascii_uppercase() || b == b'.' || b == b'-'
}

/// Length of the `MT:` or `MT%3A` (any case of the escape) prefix at the start of `b`, if present.
fn prefix_len(b: &[u8]) -> Option<usize> {
    if b.starts_with(b"MT:") {
        Some(3)
    } else if b.len() >= 5 && b.starts_with(b"MT%3") && (b[4] == b'A' || b[4] == b'a') {
        Some(5)
    } else {
        None
    }
}

/// `MT:[0-9A-Z.\-]+` -> `MT:<code>`, `MT%3A[0-9A-Z.\-]+` -> `MT%3A<code>` (the prefix is kept as written)
fn mask_payload(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let (mut i, mut copied) = (0, 0);
    while i < b.len() {
        if let Some(p) = prefix_len(&b[i..]) {
            let mut j = i + p;
            while j < b.len() && is_payload_byte(b[j]) {
                j += 1;
            }
            if j > i + p {
                out.push_str(&s[copied..i + p]);
                out.push_str("<code>");
                copied = j;
                i = j;
                continue;
            }
        }
        i += 1;
    }
    out.push_str(&s[copied..]);
    out
}

/// Length of the digit run at the start of `b` and how many digits it holds.
/// A run is digits with a single `-` or space allowed between two digits; a trailing separator is not part of it.
fn digit_run(b: &[u8]) -> (usize, usize) {
    let (mut end, mut digits, mut i) = (0, 0, 0);
    while i < b.len() {
        if b[i].is_ascii_digit() {
            digits += 1;
            i += 1;
            end = i;
        } else if (b[i] == b'-' || b[i] == b' ') && b.get(i + 1).is_some_and(|c| c.is_ascii_digit()) {
            i += 1;
        } else {
            break;
        }
    }
    (end, digits)
}

/// Runs of 11 or more digits -> `<code>`
fn mask_digits(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let (mut i, mut copied) = (0, 0);
    while i < b.len() {
        if b[i].is_ascii_digit() {
            let (len, digits) = digit_run(&b[i..]);
            if digits >= 11 {
                out.push_str(&s[copied..i]);
                out.push_str("<code>");
                i += len;
                copied = i;
            } else {
                i += len;
            }
            continue;
        }
        i += 1;
    }
    out.push_str(&s[copied..]);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mask_11_digits() {
        assert_eq!(mask_codes("code 34970112332 ok"), "code <code> ok");
    }

    #[test]
    fn mask_dashed() {
        assert_eq!(mask_codes("3497-011-2332"), "<code>");
    }

    #[test]
    fn mask_mt_payload() {
        assert_eq!(mask_codes("MT:Y.K9042C00KA0648G00"), "MT:<code>");
    }

    #[test]
    fn keeps_short_numbers() {
        assert_eq!(mask_codes("heap 153184 uptime 941638"), "heap 153184 uptime 941638");
    }

    #[test]
    fn keeps_non_ascii_text() {
        assert_eq!(mask_codes("ペアリング 34970112332 完了"), "ペアリング <code> 完了");
    }

    #[test]
    fn mask_mt_percent() {
        assert_eq!(mask_codes("qr=https://x/qrcode.html?data=MT%3AY.K9042C00KA0648G00"), "qr=https://x/qrcode.html?data=MT%3A<code>");
    }

    #[test]
    fn mask_mt_percent_lower() {
        assert_eq!(mask_codes("data=MT%3aY.K90"), "data=MT%3a<code>");
    }

    #[test]
    fn mask_21_digits() {
        assert_eq!(mask_codes("c 123456789012345678901 ok"), "c <code> ok");
    }

    #[test]
    fn mask_21_digits_spaced() {
        assert_eq!(mask_codes("1234 5678 9012 3456 7890 1"), "<code>");
    }

    #[test]
    fn mask_11_digits_spaced() {
        assert_eq!(mask_codes("code 3497 011 2332."), "code <code>.");
    }

    #[test]
    fn keeps_ten_digits() {
        assert_eq!(mask_codes("uptime_ms 1234567890"), "uptime_ms 1234567890");
    }

    #[test]
    fn mask_mtr_lines() {
        // Two lines of the older firmware (matter_app.cpp lines 351 and 399). Values are fake.
        assert_eq!(mask_codes("[MTR] 未登録。セットアップコード 12345678901"), "[MTR] 未登録。セットアップコード <code>");
        assert_eq!(
            mask_codes("[MTR] code=12345678901 qr=https://x/qrcode.html?data=MT%3AABC.123"),
            "[MTR] code=<code> qr=https://x/qrcode.html?data=MT%3A<code>"
        );
    }

    #[test]
    fn keeps_json_numbers() {
        assert_eq!(mask_codes(r#"{"heap":153184,"min":941638}"#), r#"{"heap":153184,"min":941638}"#);
    }
}
