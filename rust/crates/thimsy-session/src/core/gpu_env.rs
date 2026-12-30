// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The GPU pack's environment (linux/package/thimsy-gpu-pack): each card's root has /usr/share/thimsy/gpu.json,
//! {"driver": "swrast", "env": {"GALLIUM_DRIVER": "softpipe", ...}, ...}. The session gives "env" to Nano, to each game
//! and to the stage, whose overlay inherits it, on top of its own environment (linux/docs/session.md, "At start").

use thimsy_base::json::{self, Value};

use super::env::is_env_name;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct GpuEnv {
    /// NAME=VALUE entries, in the file's order
    pub entries: Vec<Vec<u8>>,
    /// The names left out: no shell variable's name, or a value that is no string without a NUL
    pub skipped: Vec<Vec<u8>>,
}

/// gpu.json's "env". A missing one (or a missing file, given as empty text) is no entries; an error is a text that is
/// no JSON object, or an "env" that is none.
pub fn gpu_env_from_json(text: &[u8]) -> Result<GpuEnv, String> {
    let mut out = GpuEnv::default();
    if text
        .iter()
        .all(|c| matches!(c, b' ' | b'\t' | b'\n' | b'\r'))
    {
        return Ok(out);
    }
    let doc = json::parse(text, Default::default()).map_err(|why| format!("gpu.json: {why}"))?;
    if !matches!(doc, Value::Object(_)) {
        return Err("gpu.json is not an object".into());
    }
    let members = match &doc["env"] {
        Value::Null => return Ok(out),
        Value::Object(members) => members,
        _ => return Err("gpu.json's \"env\" is not an object".into()),
    };
    for (name, value) in members {
        match value.as_bytes() {
            Some(value) if is_env_name(name) && !value.contains(&0) => {
                out.entries.push([name, &b"="[..], value].concat());
            }
            _ => out.skipped.push(name.clone()),
        }
    }
    Ok(out)
}

pub const MESA_CACHE_LIMIT_KEY: &str = "MESA_SHADER_CACHE_MAX_SIZE";
pub const SMALL_STORAGE: u64 = 1 << 30;

/// The most a shader cache of Mesa's may take (CU-DATA-ROOM-5): its own limit is 1 GB for each cache folder, and
/// /storage may have 128 MiB in all. 64 MB, or 16 MB when /storage (`storage_bytes`, the whole file system; 0 when
/// unknown) is under 1 GiB. An entry that is there already, the pack's, stays; a definition's own value wins too (the
/// Launch module's merge).
pub fn add_mesa_cache_limit(storage_bytes: u64, env: &mut Vec<Vec<u8>>) {
    let name = format!("{MESA_CACHE_LIMIT_KEY}=");
    if !env.iter().any(|entry| entry.starts_with(name.as_bytes())) {
        let limit = if storage_bytes < SMALL_STORAGE {
            "16M"
        } else {
            "64M"
        };
        env.push((name + limit).into_bytes());
    }
}
