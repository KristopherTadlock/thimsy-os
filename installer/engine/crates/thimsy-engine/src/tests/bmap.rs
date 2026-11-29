//! bmap 2.0 parsing.

use super::linux::{bmap_xml, pattern};
use crate::bmap;
use crate::util::sha256_hex;

#[test]
fn parses_bmap_2_with_sha256() {
    let image = pattern(4 * 4096 + 100, 7);
    let m = bmap::parse(&bmap_xml(&image)).unwrap();
    assert_eq!(m.image_bytes, image.len() as u64);
    assert_eq!(m.block_bytes, 4096);
    // Blocks 0-1 and 3-4 hold data, block 2 is zero, and the last block is
    // cut at the image's end.
    let spans: Vec<(u64, u64)> = m.ranges.iter().map(|r| (r.start, r.end)).collect();
    assert_eq!(spans, [(0, 2 * 4096), (3 * 4096, 4 * 4096 + 100)]);
    assert_eq!(m.ranges[1].sha256, sha256_hex(&image[3 * 4096..]));
    assert_eq!(m.mapped_bytes(), 3 * 4096 + 100);
}

fn sample(ranges: &str, kind: &str) -> String {
    format!(
        "<?xml version=\"1.0\"?><bmap version=\"2.0\"><ImageSize>40960</ImageSize>\
         <BlockSize>4096</BlockSize><BlocksCount>10</BlocksCount>\
         <ChecksumType>{kind}</ChecksumType><BlockMap>{ranges}</BlockMap></bmap>"
    )
}

#[test]
fn refuses_what_it_cant_check() {
    let sha = "a".repeat(64);
    let ok = format!("<Range chksum=\"{sha}\">0-1</Range><Range chksum=\"{sha}\">4</Range>");
    bmap::parse(&sample(&ok, "sha256")).unwrap();
    // Not sha256.
    assert!(bmap::parse(&sample(&ok, "sha1")).is_err());
    // A range without a checksum.
    assert!(bmap::parse(&sample("<Range>0-1</Range>", "sha256")).is_err());
    // Outside the image.
    let out = format!("<Range chksum=\"{sha}\">8-10</Range>");
    assert!(bmap::parse(&sample(&out, "sha256")).is_err());
    // Out of order, and overlapping.
    let unsorted = format!("<Range chksum=\"{sha}\">4</Range><Range chksum=\"{sha}\">0-1</Range>");
    assert!(bmap::parse(&sample(&unsorted, "sha256")).is_err());
    let overlap = format!("<Range chksum=\"{sha}\">0-4</Range><Range chksum=\"{sha}\">3-5</Range>");
    assert!(bmap::parse(&sample(&overlap, "sha256")).is_err());
    // Version 1.
    let v1 = sample(&ok, "sha256").replace("version=\"2.0\"", "version=\"1.4\"");
    assert!(bmap::parse(&v1).is_err());
}

#[test]
fn malformed_input_never_panics() {
    let sha = "a".repeat(64);
    for text in [
        "".to_string(),
        "<bmap".to_string(),
        "<notbmap version=\"2.0\"/>".to_string(),
        sample("<Range chksum=\"x\">a-b</Range>", "sha256"),
        sample(&format!("<Range chksum=\"{sha}\">18446744073709551615</Range>"), "sha256"),
        sample(&format!("<Range chksum=\"{sha}\">-</Range>"), "sha256"),
        sample("", "sha256").replace("40960", "18446744073709551615"),
        sample("", "sha256").replace("<BlockSize>4096", "<BlockSize>0"),
    ] {
        assert!(bmap::parse(&text).is_err(), "{text}");
    }
}
