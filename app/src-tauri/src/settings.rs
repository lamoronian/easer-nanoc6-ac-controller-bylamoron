//! The app's settings file (`settings.json` in the app data folder).
use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};

pub const FILE_NAME: &str = "settings.json";

/// `language: None` means "follow the OS language". Missing fields in the file take their defaults, so an older
/// file keeps working when a field is added.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    /// Extra folders to look for model definitions in (besides the ones bundled with the app).
    pub model_folders: Vec<PathBuf>,
    /// `Some("ja")` or `Some("en")`.
    pub language: Option<String>,
}

impl Settings {
    /// Refuses values the screens cannot show.
    pub fn validate(&self) -> Result<(), String> {
        match self.language.as_deref() {
            None | Some("ja") | Some("en") => Ok(()),
            Some(other) => Err(format!(
                "unsupported language {other:?} (use \"ja\", \"en\" or nothing)"
            )),
        }
    }
}

/// Reads `dir/settings.json`. A missing file gives the defaults; a file that cannot be read as settings is an
/// error (it is never overwritten silently by `load`).
pub fn load(dir: &Path) -> Result<Settings, String> {
    let path = dir.join(FILE_NAME);
    match fs::read_to_string(&path) {
        Ok(text) => {
            serde_json::from_str(&text).map_err(|e| format!("cannot read {}: {e}", path.display()))
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Settings::default()),
        Err(e) => Err(format!("cannot read {}: {e}", path.display())),
    }
}

/// Writes `dir/settings.json` (creating `dir`) through a temporary file, so a crash leaves the old file whole.
pub fn save(dir: &Path, settings: &Settings) -> Result<(), String> {
    settings.validate()?;
    fs::create_dir_all(dir).map_err(|e| format!("cannot create {}: {e}", dir.display()))?;
    let text = serde_json::to_string_pretty(settings).map_err(|e| e.to_string())?;
    let tmp = dir.join(format!("{FILE_NAME}.tmp"));
    fs::write(&tmp, text).map_err(|e| format!("cannot write {}: {e}", tmp.display()))?;
    fs::rename(&tmp, dir.join(FILE_NAME)).map_err(|e| format!("cannot replace {FILE_NAME}: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU32, Ordering};

    /// A fresh folder under the system temp dir (never the real app data folder).
    fn temp_dir() -> PathBuf {
        static N: AtomicU32 = AtomicU32::new(0);
        let dir = std::env::temp_dir().join(format!(
            "iracremote-settings-test-{}-{}",
            std::process::id(),
            N.fetch_add(1, Ordering::SeqCst)
        ));
        let _ = fs::remove_dir_all(&dir);
        dir
    }

    #[test]
    fn settings_roundtrip() {
        let dir = temp_dir().join("nested").join("data");
        assert_eq!(
            load(&dir).unwrap(),
            Settings::default(),
            "no file yet: defaults"
        );
        let s = Settings {
            model_folders: vec![PathBuf::from("models/my"), PathBuf::from("/tmp/other")],
            language: Some("en".into()),
        };
        save(&dir, &s).unwrap();
        assert_eq!(load(&dir).unwrap(), s);
        // Saving again replaces the file and leaves no temporary file behind.
        let s2 = Settings {
            model_folders: vec![],
            language: None,
        };
        save(&dir, &s2).unwrap();
        assert_eq!(load(&dir).unwrap(), s2);
        let names: Vec<_> = fs::read_dir(&dir)
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().to_string())
            .collect();
        assert_eq!(names, vec![FILE_NAME.to_string()]);
        let _ = fs::remove_dir_all(dir.parent().unwrap());
    }

    #[test]
    fn older_file_and_bad_values() {
        let dir = temp_dir();
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join(FILE_NAME), r#"{"language":"ja"}"#).unwrap();
        assert_eq!(
            load(&dir).unwrap(),
            Settings {
                model_folders: vec![],
                language: Some("ja".into())
            }
        );
        fs::write(dir.join(FILE_NAME), "{ not json").unwrap();
        assert!(
            load(&dir).is_err(),
            "a broken file is reported, not replaced by defaults"
        );
        assert!(save(
            &dir,
            &Settings {
                model_folders: vec![],
                language: Some("fr".into())
            }
        )
        .is_err());
        assert_eq!(
            fs::read_to_string(dir.join(FILE_NAME)).unwrap(),
            "{ not json",
            "a refused save leaves the file alone"
        );
        let _ = fs::remove_dir_all(dir);
    }
}
