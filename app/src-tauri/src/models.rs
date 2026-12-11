//! The model list (bundled `models/` plus the user's folders), the folder list in the settings and the check table.
use crate::settings::Settings;
use irdef_lib::check::{self, Outcome, Report};
use irdef_lib::files;
use serde::Serialize;
use std::fs;
use std::path::{Path, PathBuf};

/// How deep below a listed folder a `model.yaml` is looked for (`models/<maker>/<remote>/model.yaml` is 2).
const SCAN_DEPTH: usize = 4;

/// One model folder as the model screen lists it.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct ModelEntry {
    /// The folder that holds `model.yaml`.
    pub path: String,
    /// `model:` of the definition, or the folder's name when it cannot be read.
    pub model: String,
    pub maker: String,
    pub remote: String,
    pub ac: Vec<String>,
    /// True for the models that ship with the app.
    pub bundled: bool,
    /// Why the definition cannot be read; `None` when it can.
    pub error: Option<String>,
}

fn folder_label(dir: &Path) -> String {
    dir.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_else(|| dir.display().to_string())
}

fn read_entry(dir: &Path, bundled: bool) -> ModelEntry {
    let mut entry = ModelEntry {
        path: dir.display().to_string(),
        model: folder_label(dir),
        maker: String::new(),
        remote: String::new(),
        ac: Vec::new(),
        bundled,
        error: None,
    };
    let json = match files::read_text(&dir.join("model.yaml")).and_then(|t| files::yaml_to_json(&t)) {
        Ok(v) => v,
        Err(e) => {
            entry.error = Some(e);
            return entry;
        }
    };
    let Some(name) = json.get("model").and_then(|v| v.as_str()) else {
        entry.error = Some("model.yaml has no 'model' name".to_string());
        return entry;
    };
    entry.model = name.to_string();
    let meta = json.get("meta");
    let text = |key: &str| {
        meta.and_then(|m| m.get(key))
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string()
    };
    entry.maker = text("maker");
    entry.remote = text("remote");
    entry.ac = meta
        .and_then(|m| m.get("ac"))
        .and_then(|v| v.as_array())
        .map(|a| a.iter().filter_map(|x| x.as_str().map(str::to_string)).collect())
        .unwrap_or_default();
    entry
}

/// Folders under `root` (or `root` itself) that hold a `model.yaml`, in name order.
fn find_model_dirs(root: &Path, depth: usize, out: &mut Vec<PathBuf>) {
    if root.join("model.yaml").is_file() {
        out.push(root.to_path_buf());
        return;
    }
    if depth == 0 {
        return;
    }
    let Ok(read) = fs::read_dir(root) else { return };
    let mut subs: Vec<PathBuf> = read
        .filter_map(|e| e.ok())
        .map(|e| e.path())
        .filter(|p| p.is_dir())
        .collect();
    subs.sort();
    for s in subs {
        find_model_dirs(&s, depth - 1, out);
    }
}

/// The bundled models first, then those under each of the user's folders. A definition that cannot be read
/// stays in the list (with `error`) so the screen can say so.
pub fn list_models(bundled: Option<&Path>, folders: &[PathBuf]) -> Vec<ModelEntry> {
    let mut list = Vec::new();
    let roots = bundled
        .map(|p| (p.to_path_buf(), true))
        .into_iter()
        .chain(folders.iter().map(|p| (p.clone(), false)));
    for (root, is_bundled) in roots {
        let mut dirs = Vec::new();
        find_model_dirs(&root, SCAN_DEPTH, &mut dirs);
        list.extend(dirs.iter().map(|d| read_entry(d, is_bundled)));
    }
    list
}

/// `model.yaml` of a model folder as the compact JSON text that goes to the device.
pub fn model_json_text(dir: &Path) -> Result<String, String> {
    let yaml = files::read_text(&dir.join("model.yaml"))?;
    Ok(files::yaml_to_json(&yaml)?.to_string())
}

/// Adds a folder to the user's list (once). It must exist.
pub fn add_folder(settings: &mut Settings, path: &Path) -> Result<(), String> {
    if !path.is_dir() {
        return Err(format!("{} is not a folder", path.display()));
    }
    if !settings.model_folders.iter().any(|p| p == path) {
        settings.model_folders.push(path.to_path_buf());
    }
    Ok(())
}

pub fn remove_folder(settings: &mut Settings, path: &Path) {
    settings.model_folders.retain(|p| p != path);
}

/// One cell of the check table. `status` is "ok", "fail" or "skip".
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct CellView {
    pub status: &'static str,
    pub message: Option<String>,
}

impl From<&Outcome> for CellView {
    fn from(o: &Outcome) -> Self {
        match o {
            Outcome::Ok => CellView { status: "ok", message: None },
            Outcome::Fail(m) => CellView { status: "fail", message: Some(m.clone()) },
            Outcome::Skip => CellView { status: "skip", message: None },
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct RowView {
    pub name: String,
    pub wave: CellView,
    pub rebuild: CellView,
    pub rewave: CellView,
    pub expect: CellView,
}

/// The result of checking one model folder, in the shape the table shows.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct CheckView {
    pub folder: String,
    pub model: String,
    pub captures: usize,
    pub expect: usize,
    pub passed: bool,
    pub failures: usize,
    pub rows: Vec<RowView>,
    pub problems: Vec<String>,
}

impl CheckView {
    fn from_report(folder: &Path, r: &Report) -> CheckView {
        CheckView {
            folder: folder.display().to_string(),
            model: r.model.clone(),
            captures: r.captures,
            expect: r.expect,
            passed: r.passed(),
            failures: r.failures(),
            rows: r
                .rows
                .iter()
                .map(|row| RowView {
                    name: row.name.clone(),
                    wave: (&row.wave).into(),
                    rebuild: (&row.rebuild).into(),
                    rewave: (&row.rewave).into(),
                    expect: (&row.expect).into(),
                })
                .collect(),
            problems: r.problems.clone(),
        }
    }
}

pub fn check_folder_view(dir: &Path) -> CheckView {
    CheckView::from_report(dir, &check::check_dir(dir))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicUsize, Ordering};

    /// A temp folder that goes away with the test.
    struct Temp(PathBuf);
    impl Temp {
        fn new() -> Temp {
            static N: AtomicUsize = AtomicUsize::new(0);
            let p = std::env::temp_dir().join(format!(
                "ir-ac-models-test-{}-{}",
                std::process::id(),
                N.fetch_add(1, Ordering::SeqCst)
            ));
            fs::create_dir_all(&p).unwrap();
            Temp(p)
        }
        fn put(&self, rel: &str, text: &str) -> PathBuf {
            let f = self.0.join(rel);
            fs::create_dir_all(f.parent().unwrap()).unwrap();
            fs::write(&f, text).unwrap();
            f
        }
    }
    impl Drop for Temp {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    const GOOD: &str = "schema: 1\nmodel: acme-x1\nmeta:\n  maker: Acme\n  remote: X1\n  ac: [A-1, A-2]\n";

    #[test]
    fn list_models_reads_meta() {
        let bundled = Temp::new();
        bundled.put("acme/x1/model.yaml", GOOD);
        let mine = Temp::new();
        mine.put("broken/model.yaml", "model: [unclosed\n");
        mine.put("nested/deeper/ok/model.yaml", "model: mine-1\n");

        let list = list_models(Some(bundled.0.as_path()), &[mine.0.clone()]);
        assert_eq!(list.len(), 3, "{list:?}");

        let good = list.iter().find(|e| e.model == "acme-x1").unwrap();
        assert!(good.bundled && good.error.is_none());
        assert_eq!((good.maker.as_str(), good.remote.as_str()), ("Acme", "X1"));
        assert_eq!(good.ac, vec!["A-1", "A-2"]);
        assert!(Path::new(&good.path).join("model.yaml").is_file());

        let bad = list.iter().find(|e| e.error.is_some()).unwrap();
        assert!(!bad.bundled && bad.path.ends_with("broken"), "{bad:?}");
        assert_eq!(bad.model, "broken", "an unreadable entry is named after its folder");

        let mine1 = list.iter().find(|e| e.model == "mine-1").unwrap();
        assert!(!mine1.bundled && mine1.error.is_none());
        assert!(mine1.maker.is_empty() && mine1.ac.is_empty(), "meta is optional");
    }

    #[test]
    fn list_models_takes_a_folder_that_is_itself_a_model() {
        let t = Temp::new();
        t.put("model.yaml", GOOD);
        let list = list_models(None, &[t.0.clone()]);
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].model, "acme-x1");
    }

    #[test]
    fn list_models_skips_missing_folders() {
        let list = list_models(None, &[PathBuf::from("no/such/folder")]);
        assert!(list.is_empty());
    }

    #[test]
    fn model_text_is_compact_json() {
        let t = Temp::new();
        t.put("model.yaml", GOOD);
        let text = model_json_text(&t.0).unwrap();
        let v: serde_json::Value = serde_json::from_str(&text).unwrap();
        assert_eq!(v["model"], "acme-x1");
        assert!(!text.contains('\n'));
        let none = Temp::new();
        assert!(model_json_text(&none.0).unwrap_err().contains("model.yaml"));
    }

    #[test]
    fn folder_list_edits() {
        let t = Temp::new();
        let mut s = crate::settings::Settings::default();
        add_folder(&mut s, &t.0).unwrap();
        add_folder(&mut s, &t.0).unwrap();
        assert_eq!(s.model_folders, vec![t.0.clone()], "no duplicates");
        assert!(add_folder(&mut s, &t.0.join("nope")).is_err(), "must be an existing folder");
        remove_folder(&mut s, &t.0);
        assert!(s.model_folders.is_empty());
    }

    #[test]
    fn check_view_of_the_bundled_model_passes() {
        let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../models/daikin/arc469a19");
        let v = check_folder_view(&dir);
        assert!(v.passed && v.failures == 0, "{:?}", v.problems);
        assert!(!v.rows.is_empty() && v.rows.iter().all(|r| r.wave.status == "ok"));
        assert_eq!(v.captures, v.rows.len());
    }

    #[test]
    fn check_view_reports_problems() {
        let t = Temp::new();
        let v = check_folder_view(&t.0);
        assert!(!v.passed && v.failures >= 1 && !v.problems.is_empty());
        assert!(v.rows.is_empty());
    }
}
