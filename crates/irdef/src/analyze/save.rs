//! Writes the three files of a model folder.
use std::fmt;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SaveError {
    /// The folder is already there and `overwrite` was false. Nothing was written.
    AlreadyExists(PathBuf),
    Io(String),
}

impl fmt::Display for SaveError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            SaveError::AlreadyExists(dir) => {
                write!(
                    f,
                    "The folder {} already exists, so nothing was written.",
                    dir.display()
                )
            }
            SaveError::Io(why) => write!(f, "The files could not be saved: {why}."),
        }
    }
}

impl std::error::Error for SaveError {}

fn io(path: &Path, e: &std::io::Error) -> SaveError {
    SaveError::Io(format!("{}: {e}", path.display()))
}

/// Writes `model.yaml`, `captures.txt` and `expect.txt` into `dir` (and the folders above it).
///
/// An existing `dir` is refused with `AlreadyExists` unless `overwrite` is true, and then nothing is touched.
/// With `overwrite`, the three files are replaced and other files in the folder stay. Each file is written
/// under a temporary name first and renamed into place, so a failed write leaves no half-written file, and a
/// failure before the renames leaves the old files untouched.
pub fn save_model_folder(
    dir: &Path,
    model_yaml: &str,
    captures: &str,
    expect: &str,
    overwrite: bool,
) -> Result<(), SaveError> {
    let existed = dir.exists();
    if existed && !overwrite {
        return Err(SaveError::AlreadyExists(dir.to_path_buf()));
    }
    let files = [
        ("model.yaml", model_yaml),
        ("captures.txt", captures),
        ("expect.txt", expect),
    ];
    // A folder in the place of a file would fail the rename after the other files were already replaced.
    for (name, _) in &files {
        let target = dir.join(name);
        if target.is_dir() {
            return Err(SaveError::Io(format!(
                "{} is a folder, not a file",
                target.display()
            )));
        }
    }
    if !existed {
        fs::create_dir_all(dir).map_err(|e| io(dir, &e))?;
    }

    let temp_of = |name: &str| dir.join(format!(".{name}.tmp"));
    let result = (|| {
        for (name, text) in &files {
            let temp = temp_of(name);
            fs::write(&temp, text).map_err(|e| io(&temp, &e))?;
        }
        for (name, _) in &files {
            let target = dir.join(name);
            fs::rename(temp_of(name), &target).map_err(|e| io(&target, &e))?;
        }
        Ok(())
    })();
    if result.is_err() {
        for (name, _) in &files {
            let _ = fs::remove_file(temp_of(name));
        }
        if !existed {
            // The folder was made here and holds nothing else.
            let _ = fs::remove_dir_all(dir);
        }
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicUsize, Ordering};

    /// A fresh path under the system temp folder; the folder itself is not created.
    fn temp_path(tag: &str) -> PathBuf {
        static COUNTER: AtomicUsize = AtomicUsize::new(0);
        std::env::temp_dir().join(format!(
            "irdef-save-{tag}-{}-{}",
            std::process::id(),
            COUNTER.fetch_add(1, Ordering::SeqCst)
        ))
    }

    fn read(dir: &Path, file: &str) -> String {
        std::fs::read_to_string(dir.join(file)).expect(file)
    }

    #[test]
    fn save_writes_three_files() {
        let dir = temp_path("new").join("maker").join("remote");
        save_model_folder(&dir, "model: x\n", "a|AA|1,2\n", "a|power=1\n", false).expect("save");
        assert_eq!(read(&dir, "model.yaml"), "model: x\n");
        assert_eq!(read(&dir, "captures.txt"), "a|AA|1,2\n");
        assert_eq!(read(&dir, "expect.txt"), "a|power=1\n");
        // No temporary file is left behind.
        let names: Vec<String> = std::fs::read_dir(&dir)
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
            .collect();
        assert_eq!(names.len(), 3, "{names:?}");
        let _ = std::fs::remove_dir_all(dir.parent().unwrap().parent().unwrap());
    }

    #[test]
    fn save_refuses_existing_folder() {
        let dir = temp_path("exists");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("model.yaml"), "old\n").unwrap();
        let e = save_model_folder(&dir, "new\n", "c\n", "e\n", false).expect_err("must refuse");
        assert_eq!(e, SaveError::AlreadyExists(dir.clone()));
        assert_eq!(read(&dir, "model.yaml"), "old\n");
        assert!(!dir.join("captures.txt").exists());
        assert!(!dir.join("expect.txt").exists());
        assert!(e.to_string().ends_with('.'), "{e}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn save_overwrites_when_asked() {
        let dir = temp_path("over");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("model.yaml"), "old\n").unwrap();
        std::fs::write(dir.join("notes.txt"), "keep\n").unwrap();
        save_model_folder(&dir, "new\n", "c\n", "e\n", true).expect("save");
        assert_eq!(read(&dir, "model.yaml"), "new\n");
        assert_eq!(read(&dir, "captures.txt"), "c\n");
        assert_eq!(read(&dir, "expect.txt"), "e\n");
        // Files that are not part of the model are left alone.
        assert_eq!(read(&dir, "notes.txt"), "keep\n");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_failed_write_leaves_the_old_files() {
        // A directory in the place of a target file makes the final rename fail.
        let dir = temp_path("fail");
        std::fs::create_dir_all(dir.join("expect.txt")).unwrap();
        std::fs::write(dir.join("model.yaml"), "old\n").unwrap();
        let e = save_model_folder(&dir, "new\n", "c\n", "e\n", true).expect_err("must fail");
        assert!(matches!(e, SaveError::Io(_)), "{e:?}");
        assert_eq!(read(&dir, "model.yaml"), "old\n");
        let leftovers: Vec<String> = std::fs::read_dir(&dir)
            .unwrap()
            .map(|e| e.unwrap().file_name().to_string_lossy().into_owned())
            .filter(|n| n.ends_with(".tmp"))
            .collect();
        assert!(leftovers.is_empty(), "{leftovers:?}");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
