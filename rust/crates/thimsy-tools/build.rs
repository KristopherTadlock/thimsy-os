// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-readahead is on its way before it reads what others need, so it loads C's library alone. Rust's standard
//! library asks for GCC's shared one too (-lgcc_s, for a panic's list of calls): in front of it, for this one program,
//! goes a file of that name that has the linker take GCC's static one.

fn main() {
    println!("cargo::rerun-if-changed=build.rs");
    let folder = std::env::var("OUT_DIR").expect("Cargo sets OUT_DIR");
    std::fs::write(format!("{folder}/libgcc_s.so"), "INPUT(-lgcc_eh -lgcc)\n")
        .expect("written to OUT_DIR");
    println!("cargo::rustc-link-arg-bin=thimsy-readahead=-L{folder}");
}
