// Black-box tests of the irdef command line tool.
use assert_cmd::Command;
use std::path::PathBuf;

fn fixture(name: &str) -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests").join("fixtures").join(name)
}

fn irdef() -> Command {
    Command::cargo_bin("irdef").unwrap()
}

#[test]
fn convert_yaml() {
    let out = irdef().arg("convert").arg(fixture("min").join("model.yaml")).output().unwrap();
    assert!(out.status.success(), "convert failed: {}", String::from_utf8_lossy(&out.stderr));
    let json: serde_json::Value = serde_json::from_slice(&out.stdout).unwrap();
    assert_eq!(json["model"], "test-min");
}

#[test]
fn check_pass() {
    let out = irdef().arg("check").arg(fixture("min")).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout);
    assert_eq!(out.status.code(), Some(0), "output:\n{text}");
    assert_eq!(text.lines().last().unwrap(), "PASS test-min captures=3 expect=3", "output:\n{text}");
}

#[test]
fn check_fail() {
    let out = irdef().arg("check").arg(fixture("broken")).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout);
    assert_eq!(out.status.code(), Some(1), "output:\n{text}");
    assert!(text.contains("state_b"), "output:\n{text}");
    assert!(text.contains("bytes differ"), "output:\n{text}");
    assert!(text.lines().last().unwrap().starts_with("FAIL test-min "), "output:\n{text}");
}

#[test]
fn check_bad_model() {
    let out = irdef().arg("check").arg(fixture("typo")).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout);
    assert_eq!(out.status.code(), Some(1), "output:\n{text}");
    assert!(text.contains("unknown_key"), "output:\n{text}");
}

#[test]
fn check_all_runs_every_model() {
    // fixtures/ holds one passing and two failing models, so the whole run fails but all three are reported.
    let out = irdef().arg("check-all").arg(fixture("")).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout);
    assert_eq!(out.status.code(), Some(1), "output:\n{text}");
    assert!(text.contains("PASS test-min captures=3 expect=3"), "output:\n{text}");
    assert!(text.contains("FAIL test-min "), "output:\n{text}");
    assert!(text.contains("unknown_key"), "output:\n{text}");
}

/// Copies the passing `min` fixture to a fresh temp dir, applying `change` to the bytes of each file.
fn temp_copy_of_min(tag: &str, change: impl Fn(&str, Vec<u8>) -> Vec<u8>) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("irdef_cli_{}_{tag}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    for name in ["model.yaml", "captures.txt", "expect.txt"] {
        let bytes = std::fs::read(fixture("min").join(name)).unwrap();
        std::fs::write(dir.join(name), change(name, bytes)).unwrap();
    }
    dir
}

#[test]
fn check_accepts_utf8_bom() {
    let dir = temp_copy_of_min("bom", |_, b| [&[0xEF, 0xBB, 0xBF][..], &b].concat());
    let out = irdef().arg("check").arg(&dir).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout);
    let _ = std::fs::remove_dir_all(&dir);
    assert_eq!(out.status.code(), Some(0), "output:\n{text}");
    assert_eq!(text.lines().last().unwrap(), "PASS test-min captures=3 expect=3", "output:\n{text}");
}

#[test]
fn check_rejects_utf16() {
    let dir = temp_copy_of_min("utf16", |name, b| {
        if name != "captures.txt" {
            return b;
        }
        let text = String::from_utf8(b).unwrap();
        let mut out = vec![0xFF, 0xFE];
        for u in text.encode_utf16() {
            out.extend_from_slice(&u.to_le_bytes());
        }
        out
    });
    let out = irdef().arg("check").arg(&dir).output().unwrap();
    let text = String::from_utf8_lossy(&out.stdout).to_string() + &String::from_utf8_lossy(&out.stderr);
    let _ = std::fs::remove_dir_all(&dir);
    assert_eq!(out.status.code(), Some(1), "output:\n{text}");
    assert!(text.contains("UTF-16") && text.contains("UTF-8"), "output:\n{text}");
}
