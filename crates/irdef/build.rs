// Builds the C++ core (core/src) together with IRremoteESP8266 into one static library (same definitions as
// tools/test_core.ps1), so the Rust side can call it through the C API.
use std::fs;
use std::path::{Path, PathBuf};

fn cpp_files(dir: &Path) -> Vec<PathBuf> {
    let mut v: Vec<PathBuf> = fs::read_dir(dir)
        .unwrap_or_else(|e| panic!("cannot read {}: {e}", dir.display()))
        .filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| p.extension().map_or(false, |x| x == "cpp"))
        .collect();
    v.sort();
    v
}

// On windows-msvc the core is built with clang-cl (as the C++ tests are built with clang). Order: a user-set
// CXX_x86_64_pc_windows_msvc or CXX (cc handles those itself), then clang-cl on PATH, then the standard LLVM
// install location. Returns None when the user chose a compiler.
fn windows_compiler(target: &str) -> Option<PathBuf> {
    let by_target = format!("CXX_{}", target.replace('-', "_"));
    println!("cargo:rerun-if-env-changed={by_target}");
    println!("cargo:rerun-if-env-changed=CXX");
    if std::env::var_os("CXX").is_some() || std::env::var_os(&by_target).is_some() {
        return None;
    }
    if let Some(path) = std::env::var_os("PATH") {
        for dir in std::env::split_paths(&path) {
            let p = dir.join("clang-cl.exe");
            if p.is_file() {
                return Some(p);
            }
        }
    }
    let p = PathBuf::from("C:/Program Files/LLVM/bin/clang-cl.exe");
    if p.is_file() {
        return Some(p);
    }
    panic!(
        "clang-cl was not found. Install LLVM (https://releases.llvm.org) and put clang-cl.exe on PATH, or set the \n         environment variable {by_target} (or CXX) to the full path of clang-cl.exe."
    );
}

fn main() {
    let root = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let core = root.join("core");
    let irlib = core.join("third_party/IRremoteESP8266");
    let ajson = core.join("third_party/ArduinoJson");

    let mut build = cc::Build::new();
    build
        .cpp(true)
        .std("c++17")
        .warnings(false)
        .define("UNIT_TEST", None)
        .define("_IR_LOCALE_", "en-AU")
        .include(core.join("include"))
        .include(core.join("src"))
        .include(irlib.join("src"))
        .include(irlib.join("test"))
        .include(ajson.join("src"));
    let target = std::env::var("TARGET").unwrap_or_default();
    if target.ends_with("windows-msvc") {
        build.define("strcasecmp", "_stricmp").define("_CRT_SECURE_NO_WARNINGS", None);
        build.flag("/EHsc"); // the C API catches C++ exceptions
        if let Some(cxx) = windows_compiler(&target) {
            build.compiler(cxx);
        }
    }
    for dir in [core.join("src"), irlib.join("src")] {
        println!("cargo:rerun-if-changed={}", dir.display());
        for f in cpp_files(&dir) {
            build.file(f);
        }
    }
    println!("cargo:rerun-if-changed={}", core.join("include").display());
    build.compile("irdef_core");
}
