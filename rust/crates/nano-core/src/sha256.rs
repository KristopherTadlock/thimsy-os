// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! SHA-256 (FIPS 180-4) without libcrypto, which some programs that need it do not have, and which Nano on Linux loads
//! only when it must.

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

fn block(h: &mut [u32; 8], bytes: &[u8; 64]) {
    let mut w = [0u32; 64];
    let (words, _) = bytes.as_chunks::<4>();
    for (to, word) in w.iter_mut().zip(words) {
        *to = u32::from_be_bytes(*word);
    }
    for i in 16..64 {
        let (a, b) = (w[i - 15], w[i - 2]);
        let s0 = a.rotate_right(7) ^ a.rotate_right(18) ^ (a >> 3);
        let s1 = b.rotate_right(17) ^ b.rotate_right(19) ^ (b >> 10);
        w[i] = w[i - 16]
            .wrapping_add(s0)
            .wrapping_add(w[i - 7])
            .wrapping_add(s1);
    }
    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut last] = *h;
    for (k, w) in K.iter().zip(w) {
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let t1 = last
            .wrapping_add(s1)
            .wrapping_add((e & f) ^ (!e & g))
            .wrapping_add(*k)
            .wrapping_add(w);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let t2 = s0.wrapping_add((a & b) ^ (a & c) ^ (b & c));
        last = g;
        g = f;
        f = e;
        e = d.wrapping_add(t1);
        d = c;
        c = b;
        b = a;
        a = t1.wrapping_add(t2);
    }
    for (sum, part) in h.iter_mut().zip([a, b, c, d, e, f, g, last]) {
        *sum = sum.wrapping_add(part);
    }
}

pub fn of(data: &[u8]) -> [u8; 32] {
    let mut h = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ];
    let (blocks, rest) = data.as_chunks::<64>();
    blocks.iter().for_each(|b| block(&mut h, b));
    // The rest, a one bit, zeros, and the length in bits in the last eight bytes.
    let mut tail = rest.to_vec();
    tail.push(0x80);
    let size = if tail.len() + 8 <= 64 { 64 } else { 128 };
    tail.resize(size - 8, 0);
    tail.extend_from_slice(&(data.len() as u64).wrapping_mul(8).to_be_bytes());
    tail.as_chunks::<64>()
        .0
        .iter()
        .for_each(|b| block(&mut h, b));
    let mut out = [0; 32];
    for (to, sum) in out.as_chunks_mut::<4>().0.iter_mut().zip(h) {
        *to = sum.to_be_bytes();
    }
    out
}

/// In lower-case hex.
pub fn hex(data: &[u8]) -> Vec<u8> {
    crate::digest::hex(&of(data), false)
}

#[cfg(test)]
mod tests {
    use super::*;
    use nano_sys::digest::Kind;

    #[test]
    fn as_libcrypto_has_it_at_every_length_of_a_block() {
        let data: Vec<u8> = (0..300u32).map(|i| (i * 7) as u8).collect();
        for size in 0..data.len() {
            let expected = nano_sys::digest::of(Kind::Sha256, &data[..size]).unwrap();
            assert_eq!(of(&data[..size]).as_slice(), expected, "{size}");
        }
        assert!(hex(b"abc").starts_with(b"ba7816bf8f01cfea"));
    }
}
