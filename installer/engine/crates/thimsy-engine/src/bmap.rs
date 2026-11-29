//! bmap 2.0 block maps (bmaptool's format), as the Thimsy Linux release
//! publishes one for each card part: the image's size, its block size, and
//! the mapped block ranges, each with its sha256. The engine writes only the
//! mapped ranges and checks each one against its sha256 (plan 8.5).
//!
//! The bmap file's own `BmapFileChecksum` isn't checked: the cards file pins
//! the whole bmap file by sha256, which is checked before it is parsed.

use anyhow::{bail, Context, Result};

/// One mapped range, in bytes of the decompressed image: `[start, end)`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Range {
    pub start: u64,
    pub end: u64,
    /// sha256 of the range's bytes, lower-case hex.
    pub sha256: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Bmap {
    pub image_bytes: u64,
    pub block_bytes: u64,
    /// Sorted, not overlapping, inside the image.
    pub ranges: Vec<Range>,
}

impl Bmap {
    /// Bytes the ranges cover.
    pub fn mapped_bytes(&self) -> u64 {
        self.ranges.iter().map(|r| r.end - r.start).sum()
    }
}

fn number(node: roxmltree::Node, tag: &str) -> Result<u64> {
    let n = node
        .children()
        .find(|c| c.is_element() && c.tag_name().name() == tag)
        .with_context(|| format!("the bmap has no {tag}"))?;
    let t = n.text().unwrap_or("").trim();
    t.parse()
        .with_context(|| format!("the bmap's {tag} ({t:?}) isn't a number"))
}

/// Parses a bmap file. Refuses anything but version 2.x with sha256
/// checksums, block sizes that aren't a multiple of 4096, and ranges that
/// are out of order, overlap or run past the image.
pub fn parse(text: &str) -> Result<Bmap> {
    let doc = roxmltree::Document::parse(text).context("the bmap isn't valid XML")?;
    let root = doc.root_element();
    if root.tag_name().name() != "bmap" {
        bail!("not a bmap file");
    }
    let version = root.attribute("version").unwrap_or("").trim();
    if !version.starts_with("2.") {
        bail!("bmap version {version:?} isn't supported (2.x is)");
    }
    let image_bytes = number(root, "ImageSize")?;
    let block_bytes = number(root, "BlockSize")?;
    let blocks = number(root, "BlocksCount")?;
    if block_bytes == 0 || block_bytes % 4096 != 0 || block_bytes > 1 << 24 {
        bail!("the bmap's block size {block_bytes} isn't a multiple of 4096");
    }
    if image_bytes > 1 << 50 {
        bail!("the bmap's ImageSize {image_bytes} is too large");
    }
    if image_bytes.div_ceil(block_bytes) != blocks {
        bail!("the bmap's BlocksCount doesn't match its ImageSize");
    }
    let kind = root
        .children()
        .find(|c| c.is_element() && c.tag_name().name() == "ChecksumType")
        .and_then(|c| c.text())
        .unwrap_or("")
        .trim()
        .to_string();
    if kind != "sha256" {
        bail!("the bmap's checksums are {kind:?}; sha256 is needed");
    }
    let map = root
        .children()
        .find(|c| c.is_element() && c.tag_name().name() == "BlockMap")
        .context("the bmap has no BlockMap")?;
    let mut ranges: Vec<Range> = Vec::new();
    for r in map
        .children()
        .filter(|c| c.is_element() && c.tag_name().name() == "Range")
    {
        let sha = r.attribute("chksum").unwrap_or("").trim().to_string();
        if sha.len() != 64 || !sha.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')) {
            bail!("a bmap range has no sha256 checksum");
        }
        let t = r.text().unwrap_or("").trim();
        let (a, b) = match t.split_once('-') {
            Some((a, b)) => (a.trim(), b.trim()),
            None => (t, t),
        };
        let first: u64 = a.parse().with_context(|| format!("bad bmap range {t:?}"))?;
        let last: u64 = b.parse().with_context(|| format!("bad bmap range {t:?}"))?;
        if !(first..blocks).contains(&last) {
            bail!("the bmap range {t:?} lies outside the image");
        }
        let start = first * block_bytes;
        let end = ((last + 1) * block_bytes).min(image_bytes);
        if let Some(prev) = ranges.last() {
            if start < prev.end {
                bail!("the bmap's ranges are out of order or overlap");
            }
        }
        ranges.push(Range {
            start,
            end,
            sha256: sha,
        });
    }
    if let Ok(mapped) = number(root, "MappedBlocksCount") {
        let have: u64 = ranges
            .iter()
            .map(|r| r.end.div_ceil(block_bytes) - r.start / block_bytes)
            .sum();
        if have != mapped {
            bail!("the bmap's MappedBlocksCount doesn't match its ranges");
        }
    }
    Ok(Bmap {
        image_bytes,
        block_bytes,
        ranges,
    })
}
