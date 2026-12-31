use std::env;
use std::path::PathBuf;

fn main() {
    println!("cargo:rerun-if-env-changed=LIBBJ_LIB_DIR");
    println!("cargo:rerun-if-changed=build.rs");

    let lib_dir = match env::var_os("LIBBJ_LIB_DIR") {
        Some(dir) if !dir.is_empty() => PathBuf::from(dir),
        _ => default_lib_dir(),
    };

    println!("cargo:rustc-link-search=native={}", lib_dir.display());
    // Force the static archive even when a libbj.dylib/.so sits in the same
    // directory (macOS ld would otherwise pick the dylib for symbol-less test
    // binaries, causing an @rpath load failure).
    println!("cargo:rustc-link-lib=static:+whole-archive=bj");
    println!(
        "cargo:rerun-if-changed={}",
        lib_dir.join("libbj.a").display()
    );

    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        println!("cargo:rustc-link-lib=m");
    }
}

fn default_lib_dir() -> PathBuf {
    let Some(manifest_dir) = env::var_os("CARGO_MANIFEST_DIR").map(PathBuf::from) else {
        return PathBuf::from("target").join("libbj");
    };
    // bindings/rust/libbj-sys -> bindings/rust -> bindings -> repo root
    let repo_root = manifest_dir
        .parent()
        .and_then(|p| p.parent())
        .and_then(|p| p.parent())
        .map(PathBuf::from);
    match repo_root {
        Some(root) => root.join("target").join("libbj"),
        None => manifest_dir.join("target").join("libbj"),
    }
}
