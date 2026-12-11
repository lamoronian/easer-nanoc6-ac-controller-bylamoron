//! irdef: converts model definitions (YAML -> JSON) and checks model folders against their captures,
//! using the C++ core through its C API.
mod device_cmd;

use irdef_lib::{check, device, files};

use std::path::{Path, PathBuf};
use std::process::ExitCode;

const USAGE: &str = "usage:\n  irdef convert <model.yaml>\n  irdef check <model folder>\n  irdef check-all <models folder>
  irdef device <port> [--yes] [--verbose] <sub>
    sub: info | model-put <model.yaml|model.json> | model-get | model-erase | get | set <field>=<value>...
         | command <name> | pairing | decommission | regen-code | reset-state | erase-all | reboot";

fn convert(path: &Path) -> Result<(), String> {
    let json = files::yaml_to_json(&files::read_text(path)?)?;
    println!("{}", serde_json::to_string_pretty(&json).map_err(|e| format!("internal: {e}"))?);
    Ok(())
}

/// Every folder below `root` that holds a model.yaml, in name order.
fn find_models(root: &Path, out: &mut Vec<PathBuf>) -> Result<(), String> {
    let mut entries: Vec<PathBuf> = std::fs::read_dir(root)
        .map_err(|e| format!("cannot read {}: {e}", root.display()))?
        .filter_map(|e| e.ok().map(|e| e.path()))
        .collect();
    entries.sort();
    if root.join("model.yaml").is_file() {
        out.push(root.to_path_buf());
    }
    for p in entries.into_iter().filter(|p| p.is_dir()) {
        find_models(&p, out)?;
    }
    Ok(())
}

fn run_check(dir: &Path) -> bool {
    let report = check::check_dir(dir);
    print!("{}", report.render());
    report.passed()
}

fn check_all(root: &Path) -> Result<bool, String> {
    let mut dirs = Vec::new();
    find_models(root, &mut dirs)?;
    if dirs.is_empty() {
        return Err(format!("no model.yaml found below {}", root.display()));
    }
    let mut failed = 0;
    for d in &dirs {
        if !run_check(d) {
            failed += 1;
        }
        println!();
    }
    println!("{} models, {} failed", dirs.len(), failed);
    Ok(failed == 0)
}

/// `irdef device <port> [--yes] [--verbose] <sub>...`
fn device_cmd(args: &[String]) -> Result<bool, String> {
    let Some((port, rest)) = args.split_first() else {
        return Err("device: missing port".into());
    };
    let yes = rest.iter().any(|a| a == "--yes");
    let verbose = rest.iter().any(|a| a == "--verbose");
    let words: Vec<String> = rest.iter().filter(|a| *a != "--yes" && *a != "--verbose").cloned().collect();
    let sub = device_cmd::parse_sub(&words)?;
    let mut transport = device::SerialTransport::open(port)?;
    let mut confirm = |question: &str| {
        if yes {
            return true;
        }
        eprint!("{question} [y/N] ");
        let mut answer = String::new();
        std::io::stdin().read_line(&mut answer).is_ok() && matches!(answer.trim(), "y" | "Y" | "yes")
    };
    let result = device_cmd::run(&mut transport, &sub, &device_cmd::Opts { verbose }, &mut std::io::stdout(), &mut confirm);
    Ok(device_cmd::report(result, &mut std::io::stderr()) == 0)
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let result = match args.as_slice() {
        [cmd, rest @ ..] if cmd == "device" => device_cmd(rest),
        [cmd, path] if cmd == "convert" => convert(Path::new(path)).map(|_| true),
        [cmd, path] if cmd == "check" => Ok(run_check(Path::new(path))),
        [cmd, path] if cmd == "check-all" => check_all(Path::new(path)),
        _ => {
            eprintln!("{USAGE}");
            return ExitCode::from(2);
        }
    };
    match result {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::from(1),
        Err(e) => {
            eprintln!("error: {e}");
            ExitCode::from(1)
        }
    }
}
