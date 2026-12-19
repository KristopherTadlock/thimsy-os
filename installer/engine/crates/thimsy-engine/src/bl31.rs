//! The RK3566 BL31 swap (decision 18), ported from the reference
//! `linux/tools/bl31_fit.py`: a unit's own vendor BL31, read from the unit
//! and never redistributed, replaces the release FIT's BL31 images when a
//! card is made for that unit. The Python tool stays the reference; the
//! tests here build the same synthetic FITs and check the same invariants
//! (hashes recomputed, other images byte-identical, read-back).
//!
//! A BL31 source is an AArch64 ELF (rkbin's), a FIT holding BL31 images
//! (a unit's `uboot` partition read back), or an extract directory
//! (`bl31.json` + `atf-N.bin`, sha256-checked). A Rockchip trust image
//! ("BL3X") is refused: whether a unit keeps BL31 that way is a Phase 0
//! check. A signed FIT is refused (it cannot be re-signed here).
//! Nothing here logs segment bytes; reports carry names, addresses, sizes
//! and hashes only.

use anyhow::{bail, Context, Result};
use sha2::Digest;
use std::collections::BTreeMap;
use std::path::Path;

const FDT_MAGIC: u32 = 0xD00D_FEED;
const ATF_OS: &str = "arm-trusted-firmware";
const ALIGN: usize = 512;
/// board/rk3566/genimage.cfg: the uboot partition.
pub const UBOOT_PARTITION_BYTES: usize = 8 * 1024 * 1024;
const DATA_PROPS: [&str; 4] = ["data", "data-size", "data-offset", "data-position"];

#[derive(Clone, Debug, Default)]
struct Node {
    name: String,
    props: Vec<(String, Vec<u8>)>,
    children: Vec<Node>,
}

impl Node {
    fn get(&self, prop: &str) -> Option<&[u8]> {
        self.props
            .iter()
            .find(|(k, _)| k == prop)
            .map(|(_, v)| v.as_slice())
    }
    fn has(&self, prop: &str) -> bool {
        self.get(prop).is_some()
    }
    fn set(&mut self, prop: &str, value: Vec<u8>) {
        for (k, v) in &mut self.props {
            if k == prop {
                *v = value;
                return;
            }
        }
        self.props.push((prop.to_string(), value));
    }
    fn delete(&mut self, prop: &str) {
        self.props.retain(|(k, _)| k != prop);
    }
    fn child(&self, name: &str) -> Option<&Node> {
        self.children.iter().find(|c| c.name == name)
    }
    fn text(&self, prop: &str) -> Option<String> {
        let v = self.get(prop)?;
        let end = v.iter().position(|b| *b == 0).unwrap_or(v.len());
        Some(String::from_utf8_lossy(&v[..end]).into_owned())
    }
    fn strlist(&self, prop: &str) -> Option<Vec<String>> {
        let v = self.get(prop)?;
        let mut parts: Vec<String> = v
            .split(|b| *b == 0)
            .map(|p| String::from_utf8_lossy(p).into_owned())
            .collect();
        if v.last() == Some(&0) {
            parts.pop();
        }
        // An empty loadables prop is no loadables, not one named "".
        parts.retain(|p| !p.is_empty());
        Some(parts)
    }
    fn num(&self, prop: &str) -> Result<Option<u64>> {
        match self.get(prop) {
            None => Ok(None),
            Some(v) if v.len() == 4 => Ok(Some(u32::from_be_bytes(v.try_into().unwrap()) as u64)),
            Some(v) if v.len() == 8 => Ok(Some(u64::from_be_bytes(v.try_into().unwrap()))),
            Some(v) => bail!(
                "{}: {prop} is {} bytes, not one or two cells",
                self.name,
                v.len()
            ),
        }
    }
}

fn enc_str(text: &str) -> Vec<u8> {
    let mut v = text.as_bytes().to_vec();
    v.push(0);
    v
}
fn enc_strlist(items: &[String]) -> Vec<u8> {
    items.iter().flat_map(|s| enc_str(s)).collect()
}
fn enc_addr(value: u64) -> Vec<u8> {
    if value < 1 << 32 {
        (value as u32).to_be_bytes().to_vec()
    } else {
        value.to_be_bytes().to_vec()
    }
}
fn align(value: usize, to: usize) -> usize {
    value.div_ceil(to) * to
}

fn be32(blob: &[u8], off: usize) -> Result<u32> {
    blob.get(off..off + 4)
        .map(|b| u32::from_be_bytes(b.try_into().unwrap()))
        .context("FDT truncated")
}

/// (root, header total size, memory reservations)
type FitParts = (Node, usize, Vec<(u64, u64)>);

fn parse_fdt(blob: &[u8]) -> Result<FitParts> {
    if blob.len() < 40 {
        bail!("too short for an FDT header");
    }
    let h: Vec<u32> = (0..10).map(|i| be32(blob, i * 4).unwrap()).collect();
    let (magic, total, off_struct, off_strings, off_rsv, version) = (
        h[0],
        h[1] as usize,
        h[2] as usize,
        h[3] as usize,
        h[4] as usize,
        h[5],
    );
    let (size_strings, size_struct) = (h[8] as usize, h[9] as usize);
    if magic != FDT_MAGIC {
        bail!("no FDT magic");
    }
    let fits = |off: usize, size: usize| off.checked_add(size).is_some_and(|e| e <= total);
    if version < 17
        || total < 40
        || total > blob.len()
        || !fits(off_struct, size_struct)
        || !fits(off_strings, size_strings)
        || !fits(off_rsv, 16)
    {
        bail!("FDT header out of range (version {version})");
    }
    let mut rsv = Vec::new();
    let mut pos = off_rsv;
    loop {
        let addr = u64::from_be_bytes(blob[pos..pos + 8].try_into().unwrap());
        let size = u64::from_be_bytes(blob[pos + 8..pos + 16].try_into().unwrap());
        pos += 16;
        if addr == 0 && size == 0 {
            break;
        }
        rsv.push((addr, size));
        if pos + 16 > total {
            bail!("FDT memory reservations run past the header's size");
        }
    }
    let strings = &blob[off_strings..off_strings + size_strings];
    let name_at = |off: usize| -> Result<String> {
        if off >= strings.len() {
            bail!("FDT: property name offset {off} out of range");
        }
        let end = strings[off..]
            .iter()
            .position(|b| *b == 0)
            .map(|i| off + i)
            .context("FDT: unterminated property name")?;
        Ok(String::from_utf8_lossy(&strings[off..end]).into_owned())
    };
    let (mut pos, end) = (off_struct, off_struct + size_struct);
    let mut stack: Vec<Node> = Vec::new();
    let mut root: Option<Node> = None;
    while pos < end {
        let tok = be32(blob, pos)?;
        pos += 4;
        if pos > end {
            bail!("FDT: structure block ends inside a token");
        }
        match tok {
            1 => {
                if stack.len() >= 64 {
                    bail!("FDT: nodes nested too deeply");
                }
                let z = blob[pos..end]
                    .iter()
                    .position(|b| *b == 0)
                    .map(|i| pos + i)
                    .context("FDT: unterminated node name")?;
                let node = Node {
                    name: String::from_utf8_lossy(&blob[pos..z]).into_owned(),
                    ..Default::default()
                };
                pos = align(z + 1, 4);
                stack.push(node);
            }
            2 => {
                let node = stack.pop().context("FDT: unbalanced END_NODE")?;
                match stack.last_mut() {
                    Some(parent) => parent.children.push(node),
                    None if root.is_none() => root = Some(node),
                    None => bail!("FDT has two roots"),
                }
            }
            3 => {
                let length = be32(blob, pos)? as usize;
                let nameoff = be32(blob, pos + 4)? as usize;
                pos += 8;
                if pos.checked_add(length).is_none_or(|e| e > end) {
                    bail!("FDT: property runs past the structure block");
                }
                let value = blob[pos..pos + length].to_vec();
                stack
                    .last_mut()
                    .context("FDT: property outside a node")?
                    .props
                    .push((name_at(nameoff)?, value));
                pos = align(pos + length, 4);
            }
            4 => continue,
            9 => {
                if !stack.is_empty() || root.is_none() {
                    bail!("FDT: END token inside a node");
                }
                return Ok((root.unwrap(), total, rsv));
            }
            _ => bail!("FDT: bad token 0x{tok:x} at {}", pos - 4),
        }
    }
    bail!("FDT: structure block has no END token")
}

fn build_fdt(root: &Node, rsv: &[(u64, u64)], pad_to: usize) -> Vec<u8> {
    let mut strings: Vec<u8> = Vec::new();
    let mut offsets: BTreeMap<String, u32> = BTreeMap::new();
    let mut body: Vec<u8> = Vec::new();
    fn emit(
        node: &Node,
        body: &mut Vec<u8>,
        strings: &mut Vec<u8>,
        offsets: &mut BTreeMap<String, u32>,
    ) {
        body.extend(1u32.to_be_bytes());
        body.extend(node.name.as_bytes());
        body.push(0);
        while !body.len().is_multiple_of(4) {
            body.push(0);
        }
        for (k, v) in &node.props {
            let off = *offsets.entry(k.clone()).or_insert_with(|| {
                let o = strings.len() as u32;
                strings.extend(enc_str(k));
                o
            });
            body.extend(3u32.to_be_bytes());
            body.extend((v.len() as u32).to_be_bytes());
            body.extend(off.to_be_bytes());
            body.extend(v);
            while !body.len().is_multiple_of(4) {
                body.push(0);
            }
        }
        for c in &node.children {
            emit(c, body, strings, offsets);
        }
        body.extend(2u32.to_be_bytes());
    }
    emit(root, &mut body, &mut strings, &mut offsets);
    body.extend(9u32.to_be_bytes());
    let mut rsvmap: Vec<u8> = Vec::new();
    for (a, s) in rsv {
        rsvmap.extend(a.to_be_bytes());
        rsvmap.extend(s.to_be_bytes());
    }
    rsvmap.extend([0u8; 16]);
    let off_rsv = 40usize;
    let off_struct = off_rsv + rsvmap.len();
    let off_strings = off_struct + body.len();
    let end = off_strings + strings.len();
    let total = align(end, pad_to);
    let mut out = Vec::with_capacity(total);
    for v in [
        FDT_MAGIC,
        total as u32,
        off_struct as u32,
        off_strings as u32,
        off_rsv as u32,
        17,
        16,
        0,
        strings.len() as u32,
        body.len() as u32,
    ] {
        out.extend(v.to_be_bytes());
    }
    out.extend(rsvmap);
    out.extend(body);
    out.extend(strings);
    out.resize(total, 0);
    out
}

/// One BL31 image: load address, entry point, bytes. Debug never
/// prints the bytes: segment contents are the unit's own firmware.
#[derive(Clone, PartialEq, Eq)]
pub struct Segment {
    pub load: u64,
    pub entry: u64,
    pub data: Vec<u8>,
}

impl std::fmt::Debug for Segment {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "Segment {{ load: {:#x}, entry: {:#x}, data: {} bytes }}",
            self.load,
            self.entry,
            self.data.len()
        )
    }
}

fn image_data(blob: &[u8], fdt_size: usize, node: &Node) -> Result<Vec<u8>> {
    if let Some(data) = node.get("data") {
        return Ok(data.to_vec());
    }
    let size = usize::try_from(
        node.num("data-size")?
            .with_context(|| format!("image {:?} has no data", node.name))?,
    )
    .map_err(|_| anyhow::anyhow!("image {:?} is too large", node.name))?;
    let num_usize = |prop: &str| -> Result<usize> {
        usize::try_from(node.num(prop)?.unwrap_or(0))
            .map_err(|_| anyhow::anyhow!("image {:?}: {prop} is too large", node.name))
    };
    let off = if node.has("data-position") {
        num_usize("data-position")?
    } else if node.has("data-offset") {
        align(fdt_size, 4)
            .checked_add(num_usize("data-offset")?)
            .context("image data offset overflows")?
    } else {
        bail!(
            "image {:?} has data-size but no data-offset or data-position",
            node.name
        );
    };
    off.checked_add(size)
        .and_then(|end| blob.get(off..end))
        .map(|b| b.to_vec())
        .with_context(|| format!("image {:?}'s data runs past the end of the file", node.name))
}

fn is_bl31(node: &Node) -> bool {
    node.text("os").as_deref() == Some(ATF_OS)
}

fn has_signature(node: &Node) -> bool {
    node.children
        .iter()
        .any(|c| c.name == "signature" || c.name.starts_with("signature-") || has_signature(c))
}

fn hash_value(algo: &str, data: &[u8]) -> Result<Vec<u8>> {
    Ok(match algo {
        "crc32" => crate::sdcard::crc32(data).to_be_bytes().to_vec(),
        "md5" => md5::Md5::digest(data).to_vec(),
        "sha1" => sha1::Sha1::digest(data).to_vec(),
        "sha256" => sha2::Sha256::digest(data).to_vec(),
        "sha384" => sha2::Sha384::digest(data).to_vec(),
        "sha512" => sha2::Sha512::digest(data).to_vec(),
        other => bail!("hash algorithm {other:?} is not supported"),
    })
}

fn fit_parts(blob: &[u8]) -> Result<FitParts> {
    let (root, size, rsv) = parse_fdt(blob)?;
    for name in ["images", "configurations"] {
        match root.children.iter().filter(|c| c.name == name).count() {
            0 => bail!("not a FIT: no /{name}"),
            1 => {}
            _ => bail!("not a FIT: more than one /{name}"),
        }
    }
    // Image names are how configurations and the payload map refer to
    // images; duplicates would silently shadow each other.
    let mut names = std::collections::HashSet::new();
    for img in &root.child("images").unwrap().children {
        if !names.insert(&img.name) {
            bail!("not a FIT: two images named {:?}", img.name);
        }
    }
    Ok((root, size, rsv))
}

/// Every image's hash nodes checked; the problems found.
pub fn check_hashes(blob: &[u8]) -> Result<Vec<String>> {
    let (root, size, _rsv) = fit_parts(blob)?;
    let images = root.child("images").unwrap();
    let mut bad = Vec::new();
    for img in &images.children {
        let data = image_data(blob, size, img)?;
        for h in &img.children {
            if !h.name.starts_with("hash") {
                continue;
            }
            let algo = h.text("algo").unwrap_or_default();
            match h.get("value") {
                None => bad.push(format!("{}/{} has no value", img.name, h.name)),
                Some(want) => match hash_value(&algo, &data) {
                    Ok(got) if got != want => {
                        bad.push(format!("{}/{} ({algo}) does not match", img.name, h.name))
                    }
                    Ok(_) => {}
                    Err(_) => bad.push(format!(
                        "{}/{}: hash algorithm {algo:?} is not supported",
                        img.name, h.name
                    )),
                },
            }
        }
    }
    Ok(bad)
}

/// The BL31 images of a FIT, the default configuration's firmware first.
pub fn fit_segments(blob: &[u8]) -> Result<Vec<Segment>> {
    let (root, size, _rsv) = fit_parts(blob)?;
    let images = root.child("images").unwrap();
    let configs = root.child("configurations").unwrap();
    let mut nodes: Vec<&Node> = images.children.iter().filter(|n| is_bl31(n)).collect();
    if nodes.is_empty() {
        bail!("the FIT holds no BL31 image (os = {ATF_OS:?})");
    }
    let cfg = configs
        .text("default")
        .and_then(|name| configs.child(&name))
        .or_else(|| configs.children.first());
    let first = cfg.and_then(|c| c.text("firmware"));
    nodes.sort_by_key(|n| {
        if Some(&n.name) == first.as_ref() {
            0
        } else {
            1
        }
    });
    let mut out = Vec::new();
    for n in nodes {
        // Raw bytes labelled compressed would not boot; compressed
        // bytes labelled raw would not either. Refuse both.
        if let Some(c) = n.text("compression") {
            if c != "none" {
                bail!("BL31 image {:?} is compressed ({c}); not handled", n.name);
            }
        }
        let load = n
            .num("load")?
            .with_context(|| format!("BL31 image {:?} has no load address", n.name))?;
        let entry = n.num("entry")?.unwrap_or(load);
        out.push(Segment {
            load,
            entry,
            data: image_data(blob, size, n)?,
        });
    }
    Ok(out)
}

/// PT_LOAD segments of an AArch64 ELF64; the entry segment first.
pub fn elf_segments(blob: &[u8]) -> Result<Vec<Segment>> {
    if blob.len() < 64 || &blob[..4] != b"\x7fELF" {
        bail!("not an ELF file");
    }
    if blob[4] != 2 || blob[5] != 1 {
        bail!("not a little-endian ELF64 file");
    }
    let machine = u16::from_le_bytes(blob[18..20].try_into().unwrap());
    if machine != 183 {
        bail!("ELF machine {machine} is not AArch64 (183)");
    }
    let entry = u64::from_le_bytes(blob[24..32].try_into().unwrap());
    let phoff = u64::from_le_bytes(blob[32..40].try_into().unwrap()) as usize;
    let phentsize = u16::from_le_bytes(blob[54..56].try_into().unwrap()) as usize;
    let phnum = u16::from_le_bytes(blob[56..58].try_into().unwrap()) as usize;
    if phentsize < 56
        || phnum
            .checked_mul(phentsize)
            .and_then(|n| phoff.checked_add(n))
            .is_none_or(|e| e > blob.len())
    {
        bail!("ELF program headers out of range");
    }
    let le64 = |off: usize| u64::from_le_bytes(blob[off..off + 8].try_into().unwrap());
    let mut segs = Vec::new();
    for i in 0..phnum {
        let base = phoff + i * phentsize;
        let ptype = u32::from_le_bytes(blob[base..base + 4].try_into().unwrap());
        let (offset, paddr, filesz, memsz) = (
            usize::try_from(le64(base + 8)).unwrap_or(usize::MAX),
            le64(base + 24),
            usize::try_from(le64(base + 32)).unwrap_or(usize::MAX),
            le64(base + 40),
        );
        if ptype != 1 || filesz == 0 {
            continue;
        }
        if memsz < filesz as u64 {
            bail!("ELF segment {i} has memsz smaller than filesz");
        }
        let data = offset
            .checked_add(filesz)
            .and_then(|end| blob.get(offset..end))
            .with_context(|| format!("ELF segment {i} runs past the end of the file"))?
            .to_vec();
        segs.push(Segment {
            load: paddr,
            entry,
            data,
        });
    }
    if segs.is_empty() {
        bail!("the ELF has no loadable segment");
    }
    if !segs.iter().any(|s| {
        s.load <= entry
            && entry
                .checked_sub(s.load)
                .is_some_and(|o| o < s.data.len() as u64)
    }) {
        bail!("the ELF entry point is not in any loadable segment");
    }
    segs.sort_by_key(|s| {
        if s.load <= entry
            && entry
                .checked_sub(s.load)
                .is_some_and(|o| o < s.data.len() as u64)
        {
            0
        } else {
            1
        }
    });
    Ok(segs)
}

fn read_extract(dir: &Path) -> Result<Vec<Segment>> {
    let meta_path = dir.join("bl31.json");
    if std::fs::metadata(&meta_path).is_ok_and(|m| m.len() > 64 * 1024) {
        bail!(
            "{}: too large to be a bl31 extract index",
            meta_path.display()
        );
    }
    let text = std::fs::read_to_string(&meta_path)
        .with_context(|| format!("{}: cannot read", meta_path.display()))?;
    let meta: serde_json::Value = serde_json::from_str(&text)
        .with_context(|| format!("{}: does not parse", meta_path.display()))?;
    let segments = meta["segments"].as_array();
    if meta["format"] != 1 || segments.is_none_or(|s| s.is_empty()) {
        bail!(
            "{}: not a bl31_fit.py extract (format 1)",
            meta_path.display()
        );
    }
    if segments.unwrap().len() > 16 {
        bail!("{}: too many BL31 segments", meta_path.display());
    }
    let mut segs = Vec::new();
    let mut total = 0u64;
    let mut seen = std::collections::HashSet::new();
    for s in segments.unwrap() {
        let name = s["file"].as_str().unwrap_or_default();
        let ok_name = name.strip_prefix("atf-").is_some_and(|rest| {
            rest.strip_suffix(".bin")
                .is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
        });
        if !ok_name || !seen.insert(name.to_string()) {
            bail!(
                "{}: bad or duplicate segment file name {name:?}",
                meta_path.display()
            );
        }
        let meta = std::fs::symlink_metadata(dir.join(name))?;
        if !meta.is_file() {
            bail!("{name} is not a regular file");
        }
        total += meta.len();
        if meta.len() > UBOOT_PARTITION_BYTES as u64 || total > UBOOT_PARTITION_BYTES as u64 {
            bail!("{name} is larger than the uboot partition");
        }
        let data = std::fs::read(dir.join(name))?;
        if data.is_empty() {
            bail!("{name} is empty");
        }
        if hex::encode(sha2::Sha256::digest(&data)) != s["sha256"].as_str().unwrap_or_default() {
            bail!("{name} does not match the sha256 in bl31.json");
        }
        let parse = |v: &serde_json::Value| -> Result<u64> {
            let t = v.as_str().unwrap_or_default();
            u64::from_str_radix(t.strip_prefix("0x").unwrap_or(t), 16)
                .with_context(|| format!("bl31.json: bad address {t:?}"))
        };
        segs.push(Segment {
            load: parse(&s["load"])?,
            entry: parse(&s["entry"])?,
            data,
        });
    }
    Ok(segs)
}

/// BL31 segments from an ELF, a FIT, or an extract directory.
pub fn read_source(path: &Path) -> Result<Vec<Segment>> {
    if path.is_dir() {
        return read_extract(path);
    }
    let meta = std::fs::metadata(path)?;
    if !meta.is_file() || meta.len() > UBOOT_PARTITION_BYTES as u64 {
        bail!(
            "{} is not a BL31 source file within the uboot partition size",
            path.display()
        );
    }
    let blob = std::fs::read(path)?;
    if blob.starts_with(b"\x7fELF") {
        return elf_segments(&blob);
    }
    if blob.len() >= 4 && be32(&blob, 0)? == FDT_MAGIC {
        return fit_segments(&blob);
    }
    if blob.starts_with(b"BL3X") {
        bail!(
            "{} is a Rockchip trust image (BL3X); reading one is not written yet: \
             Phase 0 says whether a unit keeps its BL31 that way (TODO.md, DEEPSLEEP)",
            path.display()
        );
    }
    bail!(
        "{} is neither a BL31 ELF, a FIT nor an extract directory",
        path.display()
    )
}

fn new_bl31_nodes(template: &Node, segs: &[Segment], external: bool) -> Result<Vec<Node>> {
    if let Some(c) = template.text("compression") {
        if c != "none" {
            bail!(
                "the template BL31 image is compressed ({c}); raw segments cannot take its place"
            );
        }
    }
    let mut nodes = Vec::new();
    for (i, s) in segs.iter().enumerate() {
        let mut n = Node {
            name: format!("atf-{}", i + 1),
            ..Default::default()
        };
        for (k, v) in &template.props {
            if DATA_PROPS.contains(&k.as_str()) || k == "load" || k == "entry" {
                continue;
            }
            n.props.push((k.clone(), v.clone()));
        }
        if external {
            n.props.push((
                "data-size".into(),
                u32::try_from(s.data.len())
                    .map_err(|_| anyhow::anyhow!("a BL31 segment is too large for a FIT"))?
                    .to_be_bytes()
                    .to_vec(),
            ));
        } else {
            n.props.push(("data".into(), s.data.clone()));
        }
        n.props.push(("load".into(), enc_addr(s.load)));
        n.props.push(("entry".into(), enc_addr(s.entry)));
        for h in &template.children {
            if !h.name.starts_with("hash") {
                continue;
            }
            let algo = h.text("algo").unwrap_or_default();
            let mut hn = Node {
                name: h.name.clone(),
                props: h
                    .props
                    .iter()
                    .filter(|(k, _)| k != "value")
                    .cloned()
                    .collect(),
                children: Vec::new(),
            };
            hn.props.push(("value".into(), hash_value(&algo, &s.data)?));
            n.children.push(hn);
        }
        nodes.push(n);
    }
    Ok(nodes)
}

fn fix_config(cfg: &mut Node, old: &[String], new: &[String], is_default: bool) {
    let fw = cfg.text("firmware");
    let fw_was_bl31 = fw.as_ref().is_some_and(|f| old.contains(f));
    let mut rest: Vec<String> = new.to_vec();
    if fw_was_bl31 {
        cfg.set("firmware", enc_str(&new[0]));
        rest.remove(0);
    }
    // Reachability is only forced on the default configuration (and
    // ones that already named the old BL31): a variant config that
    // deliberately excludes BL31 keeps excluding it.
    let referenced = fw_was_bl31
        || cfg
            .strlist("loadables")
            .is_some_and(|l| l.iter().any(|x| old.contains(x)));
    if !referenced && !is_default {
        return;
    }
    let Some(loadables) = cfg.strlist("loadables") else {
        if !rest.is_empty() {
            cfg.set("loadables", enc_strlist(&rest));
        }
        return;
    };
    if !fw_was_bl31 && !loadables.iter().any(|x| old.contains(x)) {
        let mut out = loadables.clone();
        out.extend(rest);
        cfg.set("loadables", enc_strlist(&out));
        return;
    }
    let first = loadables
        .iter()
        .position(|x| old.contains(x))
        .unwrap_or(loadables.len());
    let mut out: Vec<String> = loadables[..first]
        .iter()
        .filter(|x| !old.contains(x))
        .cloned()
        .collect();
    out.extend(rest);
    out.extend(
        loadables[first..]
            .iter()
            .filter(|x| !old.contains(x))
            .cloned(),
    );
    cfg.set("loadables", enc_strlist(&out));
}

/// `blob` (a FIT) with its BL31 images replaced by `segs`; everything else
/// kept byte for byte. `max_size` is the uboot partition's size.
pub fn swap(blob: &[u8], segs: &[Segment], max_size: Option<usize>) -> Result<Vec<u8>> {
    if segs.is_empty() {
        bail!("no BL31 segments to put in");
    }
    for s in segs {
        if s.data.is_empty() {
            bail!("a BL31 segment at {:#x} is empty", s.load);
        }
        if s.load.checked_add(s.data.len() as u64).is_none() {
            bail!(
                "a BL31 segment at {:#x} runs past the address space",
                s.load
            );
        }
    }
    let entry = segs[0].entry;
    if !segs.iter().any(|s| {
        entry
            .checked_sub(s.load)
            .is_some_and(|o| o < s.data.len() as u64)
    }) {
        bail!("the BL31 entry point {entry:#x} is not in any segment");
    }
    let mut spans: Vec<(u64, u64)> = segs
        .iter()
        .map(|s| (s.load, s.load + s.data.len() as u64))
        .collect();
    spans.sort();
    if spans.windows(2).any(|w| w[1].0 < w[0].1) {
        bail!("the BL31 segments overlap in memory");
    }
    let (mut root, size, rsv) = fit_parts(blob)?;
    let images = root
        .children
        .iter_mut()
        .find(|c| c.name == "images")
        .unwrap();
    if has_signature(images) {
        bail!("the FIT is signed; a signed FIT cannot be rewritten here");
    }
    let old: Vec<Node> = images
        .children
        .iter()
        .filter(|n| is_bl31(n))
        .cloned()
        .collect();
    if old.is_empty() {
        bail!("the FIT holds no BL31 image (os = {ATF_OS:?}) to replace");
    }
    let position_mode = images.children.iter().any(|n| n.has("data-position"));
    let mut data: BTreeMap<String, Vec<u8>> = BTreeMap::new();
    for n in &images.children {
        if !is_bl31(n) {
            data.insert(n.name.clone(), image_data(blob, size, n)?);
        }
    }
    let template = &old[0];
    let new_nodes = new_bl31_nodes(template, segs, !template.has("data"))?;
    for (n, s) in new_nodes.iter().zip(segs) {
        data.insert(n.name.clone(), s.data.clone());
    }
    let old_names: Vec<String> = old.iter().map(|n| n.name.clone()).collect();
    let new_names: Vec<String> = new_nodes.iter().map(|n| n.name.clone()).collect();
    for name in &new_names {
        if images
            .children
            .iter()
            .any(|n| !is_bl31(n) && &n.name == name)
        {
            bail!("the FIT already has a non-BL31 image named {name}");
        }
    }
    let at = images.children.iter().position(is_bl31).unwrap();
    let mut children: Vec<Node> = images.children[..at].to_vec();
    children.extend(new_nodes);
    children.extend(
        images.children[at..]
            .iter()
            .filter(|n| !is_bl31(n))
            .cloned(),
    );
    images.children = children;
    if root
        .children
        .iter()
        .find(|c| c.name == "configurations")
        .is_some_and(has_signature)
    {
        bail!("the FIT is signed; a signed FIT cannot be rewritten here");
    }
    let configs = root
        .children
        .iter_mut()
        .find(|c| c.name == "configurations")
        .unwrap();
    let default = configs
        .text("default")
        .or_else(|| configs.children.first().map(|c| c.name.clone()));
    for cfg in &mut configs.children {
        let is_default = Some(&cfg.name) == default.as_ref();
        fix_config(cfg, &old_names, &new_names, is_default);
    }
    // External images get placeholder offsets of the final width first, so
    // the FDT's size is known before the payload is laid out.
    let images = root
        .children
        .iter_mut()
        .find(|c| c.name == "images")
        .unwrap();
    let mut external: Vec<String> = Vec::new();
    for n in &mut images.children {
        if n.has("data") {
            continue;
        }
        external.push(n.name.clone());
        n.delete("data-offset");
        n.delete("data-position");
        n.set(
            "data-size",
            u32::try_from(data[&n.name].len())
                .map_err(|_| anyhow::anyhow!("image {:?} is too large for a FIT", n.name))?
                .to_be_bytes()
                .to_vec(),
        );
        n.set(
            if position_mode {
                "data-position"
            } else {
                "data-offset"
            },
            0u32.to_be_bytes().to_vec(),
        );
    }
    let fdt_len = build_fdt(&root, &rsv, ALIGN).len();
    let mut payload: Vec<u8> = Vec::new();
    let mut offsets: BTreeMap<String, usize> = BTreeMap::new();
    for name in &external {
        offsets.insert(name.clone(), payload.len());
        payload.extend(&data[name]);
        payload.resize(align(payload.len(), ALIGN), 0);
    }
    let images = root
        .children
        .iter_mut()
        .find(|c| c.name == "images")
        .unwrap();
    for n in &mut images.children {
        if let Some(off) = offsets.get(&n.name) {
            let at = if position_mode { fdt_len + off } else { *off };
            n.set(
                if position_mode {
                    "data-position"
                } else {
                    "data-offset"
                },
                u32::try_from(at)
                    .map_err(|_| anyhow::anyhow!("the FIT payload is too large"))?
                    .to_be_bytes()
                    .to_vec(),
            );
        }
    }
    let head = build_fdt(&root, &rsv, ALIGN);
    if head.len() != fdt_len {
        bail!("internal: the FDT changed size while placing the data");
    }
    let mut out = head;
    out.extend(payload);
    if let Some(max) = max_size {
        if out.len() > max {
            bail!(
                "the new FIT is {} bytes; the uboot partition holds {max}",
                out.len()
            );
        }
    }
    let bad = check_hashes(&out)?;
    if !bad.is_empty() {
        bail!("read-back: {}", bad.join("; "));
    }
    if fit_segments(&out)? != segs {
        bail!("read-back: the BL31 images are not the ones put in");
    }
    Ok(out)
}

/// Image lines for a report: name, os/type, load, entry, size. No bytes.
pub fn describe(blob: &[u8]) -> Result<Vec<String>> {
    let (root, size, _rsv) = fit_parts(blob)?;
    let mut lines = Vec::new();
    for n in &root.child("images").unwrap().children {
        let d = image_data(blob, size, n)?;
        let fmt = |v: Option<u64>| v.map_or("-".to_string(), |a| format!("0x{a:08x}"));
        lines.push(format!(
            "{:<12} {:<22} load {:<12} entry {:<12} {:8} bytes",
            n.name,
            n.text("os")
                .or_else(|| n.text("type"))
                .unwrap_or("-".into()),
            fmt(n.num("load")?),
            fmt(n.num("entry")?),
            d.len()
        ));
    }
    for c in &root.child("configurations").unwrap().children {
        lines.push(format!(
            "config {}: firmware {}, loadables {}",
            c.name,
            c.text("firmware").unwrap_or("-".into()),
            c.strlist("loadables")
                .filter(|l| !l.is_empty())
                .map(|l| l.join(","))
                .unwrap_or("-".into())
        ));
    }
    Ok(lines)
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
mod tests {
    use super::*;

    fn image(name: &str, os: &str, data: &[u8], load: u64) -> Node {
        let mut n = Node {
            name: name.into(),
            props: vec![
                ("description".into(), enc_str(name)),
                ("type".into(), enc_str("firmware")),
                ("os".into(), enc_str(os)),
                ("arch".into(), enc_str("arm64")),
                ("compression".into(), enc_str("none")),
                (
                    "data-size".into(),
                    (data.len() as u32).to_be_bytes().to_vec(),
                ),
                ("load".into(), enc_addr(load)),
                ("entry".into(), enc_addr(load)),
            ],
            children: vec![],
        };
        for algo in ["crc32", "sha256"] {
            n.children.push(Node {
                name: format!("hash-{algo}"),
                props: vec![
                    ("algo".into(), enc_str(algo)),
                    ("value".into(), hash_value(algo, data).unwrap()),
                ],
                children: vec![],
            });
        }
        n
    }

    /// A synthetic FIT like binman's: uboot + atf-1 + atf-2 + fdt, external
    /// data-position, one configuration.
    fn fit() -> Vec<u8> {
        fit_with_config("atf-1", Some(&["uboot", "atf-2"]))
    }

    fn fit_with_config(firmware: &str, loadables: Option<&[&str]>) -> Vec<u8> {
        let datas: Vec<(&str, &[u8])> = vec![
            ("uboot", b"UBOOT-CODE"),
            ("atf-1", b"OLD-BL31-ONE"),
            ("atf-2", b"OLD-BL31-TWO"),
            ("fdt-1", b"DTB!"),
        ];
        let mut images = Node {
            name: "images".into(),
            ..Default::default()
        };
        images
            .children
            .push(image("uboot", "u-boot", datas[0].1, 0x200000));
        images
            .children
            .push(image("atf-1", ATF_OS, datas[1].1, 0x40000));
        images
            .children
            .push(image("atf-2", ATF_OS, datas[2].1, 0x80000));
        let mut fdt = image("fdt-1", "flat_dt", datas[3].1, 0);
        fdt.props.retain(|(k, _)| k != "load" && k != "entry");
        images.children.push(fdt);
        for n in &mut images.children {
            n.props
                .push(("data-position".into(), 0u32.to_be_bytes().to_vec()));
        }
        let mut cfg = Node {
            name: "conf-1".into(),
            props: vec![
                ("firmware".into(), enc_str(firmware)),
                ("fdt".into(), enc_str("fdt-1")),
            ],
            children: vec![],
        };
        if let Some(loadables) = loadables {
            cfg.props.push((
                "loadables".into(),
                enc_strlist(&loadables.iter().map(|s| s.to_string()).collect::<Vec<_>>()),
            ));
        }
        let root = Node {
            name: String::new(),
            props: vec![("description".into(), enc_str("synthetic"))],
            children: vec![
                images,
                Node {
                    name: "configurations".into(),
                    props: vec![("default".into(), enc_str("conf-1"))],
                    children: vec![cfg],
                },
            ],
        };
        // Lay the payload out the way swap does.
        let head_len = build_fdt(&root, &[], ALIGN).len();
        let mut root = root;
        let mut payload = Vec::new();
        let mut offs = BTreeMap::new();
        for (name, data) in &datas {
            offs.insert(*name, head_len + payload.len());
            payload.extend(*data);
            payload.resize(align(payload.len(), ALIGN), 0);
        }
        for n in &mut root.children[0].children {
            n.set(
                "data-position",
                (offs[n.name.as_str()] as u32).to_be_bytes().to_vec(),
            );
        }
        let mut out = build_fdt(&root, &[], ALIGN);
        assert_eq!(out.len(), head_len);
        out.extend(payload);
        out
    }

    #[test]
    fn swap_replaces_bl31_and_keeps_the_rest() {
        let blob = fit();
        assert!(check_hashes(&blob).unwrap().is_empty());
        let segs = vec![
            Segment {
                load: 0x40000,
                entry: 0x40000,
                data: b"UNIT-BL31-ONE-LONGER".to_vec(),
            },
            Segment {
                load: 0x90000,
                entry: 0x40000,
                data: b"UNIT-BL31-TWO".to_vec(),
            },
            Segment {
                load: 0xa0000,
                entry: 0x40000,
                data: b"UNIT-BL31-THREE".to_vec(),
            },
        ];
        let out = swap(&blob, &segs, Some(UBOOT_PARTITION_BYTES)).unwrap();
        assert!(check_hashes(&out).unwrap().is_empty());
        assert_eq!(fit_segments(&out).unwrap(), segs);
        let lines = describe(&out).unwrap();
        assert!(lines
            .iter()
            .any(|l| l.contains("loadables uboot,atf-2,atf-3")));
        // U-Boot and the DTB survive byte for byte.
        let (root, size, _) = fit_parts(&out).unwrap();
        let images = root.child("images").unwrap();
        assert_eq!(
            image_data(&out, size, images.child("uboot").unwrap()).unwrap(),
            b"UBOOT-CODE"
        );
        assert_eq!(
            image_data(&out, size, images.child("fdt-1").unwrap()).unwrap(),
            b"DTB!"
        );
    }

    #[test]
    fn swap_refuses_signed_and_bl31_less_fits() {
        let blob = fit();
        let segs = vec![Segment {
            load: 0x40000,
            entry: 0x40000,
            data: b"X".to_vec(),
        }];
        // Too large for the partition.
        assert!(swap(&blob, &segs, Some(64)).is_err());
        // No BL31 to replace.
        let (mut root, _, rsv) = fit_parts(&blob).unwrap();
        root.children[0]
            .children
            .retain(|n| n.text("os").as_deref() != Some(ATF_OS));
        assert!(swap(&build_fdt(&root, &rsv, ALIGN), &segs, None).is_err());
    }

    #[test]
    fn malformed_fits_are_refused_not_panicked_on() {
        let blob = fit();
        // Truncations at every length: error or a parse, never a panic.
        for n in 0..blob.len() {
            let _ = fit_parts(&blob[..n]);
            let _ = check_hashes(&blob[..n]);
        }
        // A header claiming a huge structure block.
        let mut bad = blob.clone();
        bad[36..40].copy_from_slice(&u32::MAX.to_be_bytes());
        assert!(fit_parts(&bad).is_err());
        // Deeply nested nodes.
        let mut deep = Node::default();
        let mut cur = &mut deep;
        for _ in 0..100 {
            cur.children.push(Node {
                name: "x".into(),
                ..Default::default()
            });
            cur = &mut cur.children[0];
        }
        assert!(parse_fdt(&build_fdt(&deep, &[], 4)).is_err());
    }

    #[test]
    fn swap_reaches_bl31_from_a_non_bl31_firmware_config() {
        // Firmware is U-Boot and there are no loadables: the new BL31
        // must still be named by the configuration, not orphaned.
        let segs = vec![Segment {
            load: 0x40000,
            entry: 0x40000,
            data: b"UNIT".to_vec(),
        }];
        let out = swap(&fit_with_config("uboot", None), &segs, None).unwrap();
        let lines = describe(&out).unwrap();
        assert!(
            lines.iter().any(|l| l.contains("loadables atf-1")),
            "{lines:?}"
        );
        // Overlapping or empty segments are refused.
        let overlap = vec![
            Segment {
                load: 0x40000,
                entry: 0x40000,
                data: b"12345678".to_vec(),
            },
            Segment {
                load: 0x40004,
                entry: 0x40000,
                data: b"1234".to_vec(),
            },
        ];
        assert!(swap(&fit(), &overlap, None).is_err());
        let empty = vec![Segment {
            load: 0x40000,
            entry: 0x40000,
            data: vec![],
        }];
        assert!(swap(&fit(), &empty, None).is_err());
    }

    #[test]
    fn elf_segments_entry_first() {
        let mut blob = vec![0u8; 64 + 56 * 2 + 16];
        blob[..4].copy_from_slice(b"\x7fELF");
        blob[4] = 2;
        blob[5] = 1;
        blob[18..20].copy_from_slice(&183u16.to_le_bytes());
        blob[24..32].copy_from_slice(&0x40000u64.to_le_bytes());
        blob[32..40].copy_from_slice(&64u64.to_le_bytes());
        blob[54..56].copy_from_slice(&56u16.to_le_bytes());
        blob[56..58].copy_from_slice(&2u16.to_le_bytes());
        for (i, (paddr, off, data)) in [
            (0x80000u64, 64 + 112usize, b"SECOND!!"),
            (0x40000, 64 + 120, b"FIRST!!!"),
        ]
        .iter()
        .enumerate()
        {
            let base = 64 + i * 56;
            blob[base..base + 4].copy_from_slice(&1u32.to_le_bytes());
            blob[base + 8..base + 16].copy_from_slice(&(*off as u64).to_le_bytes());
            blob[base + 24..base + 32].copy_from_slice(&paddr.to_le_bytes());
            blob[base + 32..base + 40].copy_from_slice(&8u64.to_le_bytes());
            blob[base + 40..base + 48].copy_from_slice(&8u64.to_le_bytes()); // memsz
            blob[*off..*off + 8].copy_from_slice(*data);
        }
        let segs = elf_segments(&blob).unwrap();
        assert_eq!(segs[0].data, b"FIRST!!!");
        assert_eq!(segs[1].load, 0x80000);
    }
}
