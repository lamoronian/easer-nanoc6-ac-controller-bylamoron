//! Writing the bundled firmware to the board. The pure parts (the manifest, the write plan, the file checks) are
//! kept apart from the espflash I/O so that they can be tested without a device.
use espflash::connection::{Connection, ResetAfterOperation, ResetBeforeOperation};
use espflash::flasher::Flasher;
use espflash::image_format::Segment;
use espflash::target::{Chip, ProgressCallbacks};
use irdef_lib::mask::mask_codes;
use serde::{Deserialize, Serialize};
use serialport::{FlowControl, SerialPortType, UsbPortInfo};
use std::fs;
use std::path::Path;

/// The file `tools/bundle_firmware.ps1` writes next to the images.
pub const MANIFEST: &str = "manifest.json";
/// The application image; the only file an update writes.
pub const APP_BIN: &str = "app.bin";

/// One image and where it goes in the flash.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct FirmwareFile {
    pub name: String,
    pub offset: u32,
}

/// `manifest.json`: the firmware version (the same `FW_VERSION` that `system.info` reports) and the images.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Manifest {
    pub version: String,
    pub files: Vec<FirmwareFile>,
}

/// `First` erases the whole flash and writes every image; `Update` writes `app.bin` only and keeps the rest
/// (the Matter registration, the pairing code, the stored model and state).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FlashMode {
    First,
    Update,
}

impl FlashMode {
    pub fn parse(mode: &str) -> Result<Self, String> {
        match mode {
            "first" => Ok(Self::First),
            "update" => Ok(Self::Update),
            other => Err(format!("unknown_mode: {other}")),
        }
    }
}

/// What `flash` reports as it goes (`flash://progress`). `done`/`total` are bytes while writing; both are 0 in a
/// stage that cannot be measured.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct FlashProgress {
    pub stage: &'static str,
    pub done: u64,
    pub total: u64,
}

/// The flash is erased and written in 4 KiB sectors, so every image starts on a sector.
const SECTOR: u32 = 0x1000;

// The firmware errors below are stable codes with a detail ("<code>" or "<code>: <detail>"); they come out as
// `firmware_failed: <code>...`, and the screen turns the code into its own words.

/// Parses `manifest.json` and refuses anything that could write somewhere unexpected: an empty version, no
/// `app.bin`, a name that is not a plain file name, an offset off a sector boundary, or a name or offset twice.
pub fn parse_manifest(text: &str) -> Result<Manifest, String> {
    let m: Manifest =
        serde_json::from_str(text).map_err(|e| format!("bad_manifest: {e}"))?;
    if m.version.trim().is_empty() {
        return Err("no_version".to_string());
    }
    if !m.files.iter().any(|f| f.name == APP_BIN) {
        return Err("no_app_bin".to_string());
    }
    for (i, f) in m.files.iter().enumerate() {
        let plain = !f.name.is_empty()
            && f.name != "."
            && f.name != ".."
            && !f.name.contains(['/', '\\', ':']);
        if !plain {
            return Err(format!("bad_name: {}", f.name));
        }
        if f.offset % SECTOR != 0 {
            return Err(format!("bad_offset: {} 0x{:x}", f.name, f.offset));
        }
        if m.files[..i].iter().any(|g| g.name == f.name || g.offset == f.offset) {
            return Err(format!("duplicate: {}", f.name));
        }
    }
    Ok(m)
}

/// Reads the manifest of a firmware folder and checks that every image it lists is there and not empty.
pub fn load_bundle(dir: &Path) -> Result<Manifest, String> {
    let path = dir.join(MANIFEST);
    let text = fs::read_to_string(&path)
        .map_err(|e| format!("unreadable: {}: {e}", path.display()))?;
    let m = parse_manifest(&text)?;
    for f in &m.files {
        let p = dir.join(&f.name);
        match fs::metadata(&p) {
            Ok(meta) if meta.is_file() && meta.len() > 0 => {}
            Ok(_) => return Err(format!("empty_image: {}", f.name)),
            Err(_) => return Err(format!("missing_image: {}", f.name)),
        }
    }
    Ok(m)
}

/// The images to write, in flash order: all of them for `First`, `app.bin` only for `Update`.
pub fn plan_writes(manifest: &Manifest, mode: FlashMode) -> Vec<(String, u32)> {
    let mut plan: Vec<(String, u32)> = manifest
        .files
        .iter()
        .filter(|f| mode == FlashMode::First || f.name == APP_BIN)
        .map(|f| (f.name.clone(), f.offset))
        .collect();
    plan.sort_by_key(|(_, offset)| *offset);
    plan
}

/// The images of a plan, read into memory, each padded to a multiple of 4 bytes with 0xFF (the flash writes words).
fn read_images(dir: &Path, plan: &[(String, u32)]) -> Result<Vec<(u32, Vec<u8>)>, String> {
    plan.iter()
        .map(|(name, offset)| {
            let mut data = fs::read(dir.join(name))
                .map_err(|e| format!("unreadable: {name}: {e}"))?;
            if data.is_empty() {
                return Err(format!("empty_image: {name}"));
            }
            while data.len() % 4 != 0 {
                data.push(0xff);
            }
            Ok((*offset, data))
        })
        .collect()
}

/// The error text of a stage: `<stage>_failed: <reason>`, masked like every other device message.
fn stage_error(stage: &str, e: impl std::fmt::Display) -> String {
    mask_codes(&format!("{stage}_failed: {e}"))
}

/// Turns espflash's per-image chunk counts into bytes over the whole plan, so the screen gets one bar.
struct WriteProgress<'a, F: FnMut(FlashProgress)> {
    report: &'a mut F,
    /// (offset, bytes written before this image, length) of each image.
    images: Vec<(u32, u64, u64)>,
    total: u64,
    current: (u64, u64),
    chunks: usize,
}

impl<F: FnMut(FlashProgress)> ProgressCallbacks for WriteProgress<'_, F> {
    fn init(&mut self, addr: u32, total: usize) {
        self.current = self
            .images
            .iter()
            .find(|(offset, _, _)| *offset == addr)
            .map(|(_, before, len)| (*before, *len))
            .unwrap_or((0, 0));
        self.chunks = total.max(1);
        self.update(0);
    }
    fn update(&mut self, current: usize) {
        let (before, len) = self.current;
        let done = before + len * (current.min(self.chunks) as u64) / self.chunks as u64;
        (self.report)(FlashProgress { stage: "write", done, total: self.total });
    }
    fn verifying(&mut self) {}
    fn finish(&mut self, _skipped: bool) {
        let (before, len) = self.current;
        (self.report)(FlashProgress { stage: "write", done: before + len, total: self.total });
    }
}

/// The USB details of a port (espflash picks its reset sequence by them: the ESP32-C6's own USB-Serial/JTAG has
/// its own). A port that is not USB gets zeros, as in espflash's own CLI.
fn usb_info(port: &str) -> UsbPortInfo {
    serialport::available_ports()
        .ok()
        .and_then(|ports| ports.into_iter().find(|p| p.port_name == port))
        .and_then(|p| match p.port_type {
            SerialPortType::UsbPort(info) => Some(info),
            _ => None,
        })
        .unwrap_or(UsbPortInfo {
            vid: 0,
            pid: 0,
            serial_number: None,
            manufacturer: None,
            product: None,
        })
}

/// Writes the firmware in `dir` to the ESP32-C6 on `port`. `First` erases the whole flash, then writes every image;
/// `Update` writes `app.bin` only. The write ends with a hard reset into the new firmware. The port must not be open
/// elsewhere (the caller closes the device worker's connection first). Errors start with the stage that failed:
/// `firmware_failed`, `connect_failed`, `erase_failed` or `write_failed`.
pub fn flash(
    dir: &Path,
    port: &str,
    mode: FlashMode,
    mut progress: impl FnMut(FlashProgress),
) -> Result<(), String> {
    let manifest = load_bundle(dir).map_err(|e| stage_error("firmware", e))?;
    let plan = plan_writes(&manifest, mode);
    let images = read_images(dir, &plan).map_err(|e| stage_error("firmware", e))?;

    progress(FlashProgress { stage: "connect", done: 0, total: 0 });
    let serial = serialport::new(port, 115_200)
        .flow_control(FlowControl::None)
        .open_native()
        .map_err(|e| stage_error("connect", format!("cannot open {port}: {e}")))?;
    let connection = Connection::new(
        serial,
        usb_info(port),
        ResetAfterOperation::HardReset,
        ResetBeforeOperation::DefaultReset,
        115_200,
    );
    // Stub loader on, verify on, skip off (always write), and refuse any chip other than the ESP32-C6.
    let mut flasher = Flasher::connect(connection, true, true, false, Some(Chip::Esp32c6), None)
        .map_err(|e| stage_error("connect", e))?;

    if mode == FlashMode::First {
        progress(FlashProgress { stage: "erase", done: 0, total: 0 });
        flasher.erase_flash().map_err(|e| stage_error("erase", e))?;
    }

    let mut before = 0u64;
    let mut layout = Vec::with_capacity(images.len());
    for (offset, data) in &images {
        layout.push((*offset, before, data.len() as u64));
        before += data.len() as u64;
    }
    let segments: Vec<Segment<'_>> = images
        .iter()
        .map(|(offset, data)| Segment::new(*offset, data))
        .collect();
    let mut write = WriteProgress {
        report: &mut progress,
        images: layout,
        total: before,
        current: (0, 0),
        chunks: 1,
    };
    // The write ends by resetting the board into the new firmware: espflash's `finish(.., reboot = true)` calls
    // `reset_after` with the connection's `ResetAfterOperation::HardReset` set above. Do not reset it again here:
    // the port may already be re-enumerating.
    flasher
        .write_bins_to_flash(&segments, &mut write)
        .map_err(|e| stage_error("write", e))?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicUsize, Ordering};

    const MANIFEST_TEXT: &str = r#"{ "version": "0.1.0-dev", "files": [
        { "name": "bootloader.bin", "offset": 0 },
        { "name": "partitions.bin", "offset": 32768 },
        { "name": "boot_app0.bin", "offset": 57344 },
        { "name": "app.bin", "offset": 65536 } ] }"#;

    /// A temp folder that goes away with the test.
    struct Temp(PathBuf);
    impl Temp {
        fn new() -> Temp {
            static N: AtomicUsize = AtomicUsize::new(0);
            let p = std::env::temp_dir().join(format!(
                "ir-ac-flash-test-{}-{}",
                std::process::id(),
                N.fetch_add(1, Ordering::SeqCst)
            ));
            fs::create_dir_all(&p).unwrap();
            Temp(p)
        }
        fn put(&self, name: &str, bytes: &[u8]) {
            fs::write(self.0.join(name), bytes).unwrap();
        }
    }
    impl Drop for Temp {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn manifest_parses() {
        let m = parse_manifest(MANIFEST_TEXT).unwrap();
        assert_eq!(m.version, "0.1.0-dev");
        let files: Vec<(&str, u32)> = m.files.iter().map(|f| (f.name.as_str(), f.offset)).collect();
        assert_eq!(
            files,
            vec![
                ("bootloader.bin", 0),
                ("partitions.bin", 0x8000),
                ("boot_app0.bin", 0xe000),
                ("app.bin", 0x10000)
            ]
        );
        // Broken or unsafe manifests are refused before anything is written.
        for bad in [
            "not json",
            r#"{ "version": "", "files": [ { "name": "app.bin", "offset": 65536 } ] }"#,
            r#"{ "version": "1", "files": [] }"#,
            r#"{ "version": "1", "files": [ { "name": "bootloader.bin", "offset": 0 } ] }"#,
            r#"{ "version": "1", "files": [ { "name": "../app.bin", "offset": 65536 } ] }"#,
            r#"{ "version": "1", "files": [ { "name": "app.bin", "offset": 65537 } ] }"#,
            r#"{ "version": "1", "files": [ { "name": "app.bin", "offset": 65536 }, { "name": "app.bin", "offset": 65536 } ] }"#,
        ] {
            assert!(parse_manifest(bad).is_err(), "{bad}");
        }
        // The errors are stable codes (the screen words them), with the file name as the detail.
        let code = |text: &str| parse_manifest(text).unwrap_err();
        assert!(code("not json").starts_with("bad_manifest: "));
        assert_eq!(code(r#"{ "version": " ", "files": [] }"#), "no_version");
        assert_eq!(code(r#"{ "version": "1", "files": [] }"#), "no_app_bin");
        assert_eq!(
            code(r#"{ "version": "1", "files": [ { "name": "../app.bin", "offset": 65536 }, { "name": "app.bin", "offset": 0 } ] }"#),
            "bad_name: ../app.bin"
        );
        assert_eq!(
            code(r#"{ "version": "1", "files": [ { "name": "app.bin", "offset": 65537 } ] }"#),
            "bad_offset: app.bin 0x10001"
        );
        assert_eq!(
            code(r#"{ "version": "1", "files": [ { "name": "app.bin", "offset": 65536 }, { "name": "app.bin", "offset": 65536 } ] }"#),
            "duplicate: app.bin"
        );
        assert_eq!(FlashMode::parse("first").unwrap(), FlashMode::First);
        assert_eq!(FlashMode::parse("update").unwrap(), FlashMode::Update);
        assert_eq!(FlashMode::parse("erase").unwrap_err(), "unknown_mode: erase");
    }

    #[test]
    fn update_writes_only_app() {
        let m = parse_manifest(MANIFEST_TEXT).unwrap();
        assert_eq!(plan_writes(&m, FlashMode::Update), vec![("app.bin".to_string(), 0x10000)]);
    }

    #[test]
    fn first_writes_all_four() {
        let m = parse_manifest(MANIFEST_TEXT).unwrap();
        let plan = plan_writes(&m, FlashMode::First);
        assert_eq!(
            plan,
            vec![
                ("bootloader.bin".to_string(), 0),
                ("partitions.bin".to_string(), 0x8000),
                ("boot_app0.bin".to_string(), 0xe000),
                ("app.bin".to_string(), 0x10000),
            ]
        );
    }

    #[test]
    fn missing_bin_is_error() {
        let t = Temp::new();
        t.put(MANIFEST, MANIFEST_TEXT.as_bytes());
        for name in ["bootloader.bin", "boot_app0.bin", "app.bin"] {
            t.put(name, &[0xe9, 0, 0, 0]);
        }
        let e = load_bundle(&t.0).unwrap_err();
        assert_eq!(e, "missing_image: partitions.bin");

        t.put("partitions.bin", &[]);
        let e = load_bundle(&t.0).unwrap_err();
        assert_eq!(e, "empty_image: partitions.bin", "an empty image is refused too");

        t.put("partitions.bin", &[0xaa, 0x50, 0, 0]);
        assert_eq!(load_bundle(&t.0).unwrap().version, "0.1.0-dev");

        let none = Temp::new();
        let e = load_bundle(&none.0).unwrap_err();
        assert!(e.starts_with("unreadable: ") && e.contains(MANIFEST), "{e}");
    }
}
