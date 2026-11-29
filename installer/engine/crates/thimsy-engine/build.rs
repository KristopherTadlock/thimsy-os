// Embeds installer/catalog/**/*.yaml, and the Thimsy Linux cards file
// (installer/catalog/linux/*.json), into the engine so the app works offline.
use std::fmt::Write;
use std::path::Path;

fn walk(dir: &Path, root: &Path, out: &mut Vec<(String, String)>) {
    let mut entries: Vec<_> = std::fs::read_dir(dir).unwrap().flatten().collect();
    entries.sort_by_key(|e| e.path());
    for e in entries {
        let p = e.path();
        if p.is_dir() {
            walk(&p, root, out);
        } else if bundled(&p, root) {
            let rel = p
                .strip_prefix(root)
                .unwrap()
                .to_string_lossy()
                .replace('\\', "/");
            out.push((rel, p.to_string_lossy().into_owned()));
        }
    }
}

/// A catalog file: `*.yaml` anywhere, `*.json` in `linux/` (the same rule
/// as `catalog::is_catalog_file`).
fn bundled(p: &Path, root: &Path) -> bool {
    match p.extension().and_then(|x| x.to_str()) {
        Some("yaml") => true,
        Some("json") => p
            .parent()
            .and_then(|d| d.strip_prefix(root).ok())
            .is_some_and(|d| d == Path::new("linux")),
        _ => false,
    }
}

fn main() {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../catalog");
    let root = root.canonicalize().expect("installer/catalog exists");
    println!("cargo:rerun-if-changed={}", root.display());
    let mut files = Vec::new();
    walk(&root, &root, &mut files);
    let mut code = String::from("pub static BUNDLED: &[(&str, &str)] = &[\n");
    for (rel, abs) in &files {
        println!("cargo:rerun-if-changed={abs}");
        writeln!(code, "    ({rel:?}, include_str!({abs:?})),").unwrap();
    }
    code.push_str("];\n");
    let out = Path::new(&std::env::var("OUT_DIR").unwrap()).join("bundled_catalog.rs");
    std::fs::write(out, code).unwrap();
}
