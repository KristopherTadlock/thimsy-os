// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::gpu_env::*;
use crate::testing::text;

fn read(json: &str) -> GpuEnv {
    gpu_env_from_json(json.as_bytes()).expect(json)
}

fn texts(list: &[Vec<u8>]) -> Vec<String> {
    list.iter().map(text).collect()
}

/// As thimsy-gpu-pack's gpu_pack.py writes it.
#[test]
fn swrast_pack() {
    let env = read(
        "{\n \"driver\": \"swrast\",\n \"env\": {\n  \"GALLIUM_DRIVER\": \"softpipe\",\n  \"LIBGL_ALWAYS_SOFTWARE\": \"1\"\n },\n \"files\": [\"usr/lib/libEGL.so.1\"]\n}\n",
    );
    let want = ["GALLIUM_DRIVER=softpipe", "LIBGL_ALWAYS_SOFTWARE=1"];
    assert_eq!(texts(&env.entries), want);
}

#[test]
fn panfrost_and_no_file() {
    for nothing in [
        "{\"driver\": \"panfrost\", \"env\": {}, \"files\": []}",
        "", // no gpu.json: nothing to add
        "{\"driver\": \"panfrost\"}",
    ] {
        assert_eq!(read(nothing), GpuEnv::default(), "{nothing}");
    }
}

#[test]
fn keeps_order_and_skips_bad_entries() {
    let env = read(
        "{\"env\": {\"B\": \"2\", \"A_1\": \"x=y\", \"1BAD\": \"v\", \"N\": 3, \"has space\": \"v\", \"\": \"v\", \"EMPTY\": \"\"}}",
    );
    assert_eq!(texts(&env.entries), ["B=2", "A_1=x=y", "EMPTY="]);
    assert_eq!(texts(&env.skipped), ["1BAD", "N", "has space", ""]);
}

#[test]
fn refuses_bad_documents() {
    let refused = |json: &str| gpu_env_from_json(json.as_bytes()).expect_err(json);
    assert!(refused("{not json").contains("gpu.json"));
    refused("[1, 2]");
    assert!(refused("{\"env\": [\"GALLIUM_DRIVER=softpipe\"]}").contains("env"));
}

/// Mesa's shader cache on a small /storage, on a larger one, and with the pack's own value.
#[test]
fn the_mesa_cache_limit() {
    const MIB: u64 = 1024 * 1024;
    let limited = |storage, env: &[&str]| {
        let mut env = env.iter().map(|entry| (*entry).into()).collect();
        add_mesa_cache_limit(storage, &mut env);
        texts(&env)
    };
    let small = "MESA_SHADER_CACHE_MAX_SIZE=16M";
    let driver = "GALLIUM_DRIVER=panfrost";
    assert_eq!(limited(244 * MIB, &[driver]), [driver, small]);
    assert_eq!(limited(0, &[]), [small]); // not known: the small one
    assert_eq!(limited(4000 * MIB, &[]), ["MESA_SHADER_CACHE_MAX_SIZE=64M"]);
    let own = "MESA_SHADER_CACHE_MAX_SIZE=200M";
    assert_eq!(limited(244 * MIB, &[own]), [own]);
}
