//! H.264 Annex-B metadata used to determine raw decoder frame boundaries.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VideoDimensions {
    pub width: usize,
    pub height: usize,
}

fn start_code(data: &[u8], from: usize) -> Option<(usize, usize)> {
    let mut i = from;
    while i + 2 < data.len() {
        if data[i..].starts_with(&[0, 0, 0, 1]) {
            return Some((i, 4));
        }
        if data[i..].starts_with(&[0, 0, 1]) {
            return Some((i, 3));
        }
        i += 1;
    }
    None
}

/// Find a complete SPS followed by another NAL start code.
pub fn find_dimensions(data: &[u8]) -> Option<VideoDimensions> {
    let mut pos = 0;
    while let Some((start, len)) = start_code(data, pos) {
        let payload = start + len;
        let header = *data.get(payload)?;
        if header & 31 == 7 {
            let (end, _) = start_code(data, payload + 1)?;
            return parse_sps(&data[payload + 1..end]);
        }
        pos = payload + 1;
    }
    None
}

struct Bits<'a> {
    data: &'a [u8],
    bit: usize,
}
impl Bits<'_> {
    fn bit(&mut self) -> Option<u32> {
        let byte = *self.data.get(self.bit / 8)?;
        let value = (byte >> (7 - self.bit % 8)) & 1;
        self.bit += 1;
        Some(value as u32)
    }
    fn bits(&mut self, n: usize) -> Option<u32> {
        let mut v = 0;
        for _ in 0..n {
            v = (v << 1) | self.bit()?;
        }
        Some(v)
    }
    fn ue(&mut self) -> Option<u32> {
        let mut zeros = 0;
        while self.bit()? == 0 {
            zeros += 1;
            if zeros > 31 {
                return None;
            }
        }
        ((1u32 << zeros) - 1).checked_add(self.bits(zeros)?)
    }
    fn se(&mut self) -> Option<i64> {
        let n = self.ue()? as i64;
        Some(if n & 1 == 1 { (n + 1) / 2 } else { -(n / 2) })
    }
}

fn skip_scaling(bits: &mut Bits<'_>, size: usize) -> Option<()> {
    let (mut last, mut next) = (8i64, 8i64);
    for _ in 0..size {
        if next != 0 {
            next = (last + bits.se()? + 256).rem_euclid(256);
        }
        if next != 0 {
            last = next;
        }
    }
    Some(())
}

/// Parse an SPS payload without its NAL header.
pub fn parse_sps(payload: &[u8]) -> Option<VideoDimensions> {
    let mut rbsp = Vec::with_capacity(payload.len());
    let mut zeros = 0;
    for &b in payload {
        if zeros >= 2 && b == 3 {
            zeros = 0;
            continue;
        }
        rbsp.push(b);
        zeros = if b == 0 { zeros + 1 } else { 0 };
    }
    let mut bits = Bits {
        data: &rbsp,
        bit: 0,
    };
    let profile = bits.bits(8)?;
    bits.bits(16)?;
    bits.ue()?;
    let mut chroma = 1;
    if [100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135].contains(&profile) {
        chroma = bits.ue()?;
        if chroma > 3 {
            return None;
        }
        if chroma == 3 {
            bits.bit()?;
        }
        bits.ue()?;
        bits.ue()?;
        bits.bit()?;
        if bits.bit()? == 1 {
            for i in 0..if chroma == 3 { 12 } else { 8 } {
                if bits.bit()? == 1 {
                    skip_scaling(&mut bits, if i < 6 { 16 } else { 64 })?;
                }
            }
        }
    }
    bits.ue()?;
    match bits.ue()? {
        0 => {
            bits.ue()?;
        }
        1 => {
            bits.bit()?;
            bits.se()?;
            bits.se()?;
            let count = bits.ue()?;
            if count > 255 {
                return None;
            }
            for _ in 0..count {
                bits.se()?;
            }
        }
        2 => {}
        _ => return None,
    }
    bits.ue()?;
    bits.bit()?;
    let width_mbs = bits.ue()? as i64 + 1;
    let height_units = bits.ue()? as i64 + 1;
    let frame_only = bits.bit()? as i64;
    if frame_only == 0 {
        bits.bit()?;
    }
    bits.bit()?;
    let (mut l, mut r, mut t, mut b) = (0, 0, 0, 0);
    if bits.bit()? == 1 {
        l = bits.ue()? as i64;
        r = bits.ue()? as i64;
        t = bits.ue()? as i64;
        b = bits.ue()? as i64;
    }
    let unit_x = if chroma == 0 || chroma == 3 { 1 } else { 2 };
    let unit_y = (if chroma == 1 { 2 } else { 1 }) * (2 - frame_only);
    let width = width_mbs * 16 - unit_x * (l + r);
    let height = (2 - frame_only) * height_units * 16 - unit_y * (t + b);
    if !(16..=16384).contains(&width) || !(16..=16384).contains(&height) {
        return None;
    }
    Some(VideoDimensions {
        width: width as usize,
        height: height as usize,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn hex(s: &str) -> Vec<u8> {
        s.as_bytes()
            .as_chunks::<2>()
            .0
            .iter()
            .map(|p| u8::from_str_radix(std::str::from_utf8(p).unwrap(), 16).unwrap())
            .collect()
    }
    #[test]
    fn dimensions_from_baseline_and_high_profile() {
        for (s, width, height) in [
            (
                "000000016742c01fda014016ec0440000003004000000f23c60ca8",
                1280,
                720,
            ),
            (
                "000000016742c028da01e0089f970110000003001000000303c8f1832a",
                1920,
                1080,
            ),
            (
                "0000000167640028acd940780227e5c044000003000400000300f03c60c658",
                1920,
                1080,
            ),
            (
                "000000016742c01eda0280f6c044000003000400000300f23c58ba80",
                640,
                480,
            ),
        ] {
            let mut stream = hex(s);
            assert_eq!(find_dimensions(&stream), None);
            stream.extend(hex("0000000168ce3c80"));
            assert_eq!(
                find_dimensions(&stream),
                Some(VideoDimensions { width, height })
            );
        }
    }
}
