//! tools/content/make_branding_wordmark.py: shared/assets/branding/rinkside-wordmark.png (the emblem
//! beside the RINKSIDE lettering) from rinkside-logo.png and rinkside-title.png.
use crate::args::{self, die, repo_root};
use std::io::Read;
use std::path::Path;

struct Img {
    w: usize,
    h: usize,
    px: Vec<u8>,
}

fn read_png(path: &Path) -> Img {
    let data = args::read(path);
    if !data.starts_with(b"\x89PNG\r\n\x1a\n") {
        die(&format!("AssertionError: {}", args::pystr(path)));
    }
    let (mut pos, mut idat, mut w, mut h) = (8, Vec::new(), 0, 0);
    while pos < data.len() {
        let n = u32::from_be_bytes(data[pos..pos + 4].try_into().unwrap()) as usize;
        let kind = &data[pos + 4..pos + 8];
        let body = &data[(pos + 8).min(data.len())..(pos + 8 + n).min(data.len())];
        if kind == b"IHDR" {
            w = u32::from_be_bytes(body[0..4].try_into().unwrap()) as usize;
            h = u32::from_be_bytes(body[4..8].try_into().unwrap()) as usize;
            if body[8] != 8 || body[9] != 6 || body[12] != 0 {
                die("AssertionError: expects 8-bit RGBA, not interlaced");
            }
        } else if kind == b"IDAT" {
            idat.extend_from_slice(body);
        }
        pos += 12 + n;
    }
    let mut raw = Vec::new();
    flate2::read::ZlibDecoder::new(&idat[..]).read_to_end(&mut raw).unwrap_or_else(|e| die(&format!("zlib.error: {e}")));
    let stride = w * 4;
    let (mut px, mut prev) = (Vec::with_capacity(stride * h), vec![0u8; stride]);
    for y in 0..h {
        let f = raw[y * (stride + 1)];
        let mut line = raw[y * (stride + 1) + 1..(y + 1) * (stride + 1)].to_vec();
        for i in 0..stride {
            let a = if i >= 4 { line[i - 4] as i32 } else { 0 };
            let b = prev[i] as i32;
            let c = if i >= 4 { prev[i - 4] as i32 } else { 0 };
            let add = match f {
                1 => a,
                2 => b,
                3 => (a + b) / 2,
                4 => {
                    let p = a + b - c;
                    let (pa, pb, pc) = ((p - a).abs(), (p - b).abs(), (p - c).abs());
                    if pa <= pb && pa <= pc { a } else if pb <= pc { b } else { c }
                }
                _ => 0,
            };
            line[i] = (line[i] as i32 + add) as u8;
        }
        px.extend_from_slice(&line);
        prev = line;
    }
    Img { w, h, px }
}

fn write_png(path: &Path, w: usize, h: usize, px: &[u8]) {
    let mut raw = Vec::with_capacity(h * (w * 4 + 1));
    for y in 0..h {
        raw.push(0);
        raw.extend_from_slice(&px[y * w * 4..(y + 1) * w * 4]);
    }
    let chunk = |t: &[u8], d: &[u8]| {
        let mut c = (d.len() as u32).to_be_bytes().to_vec();
        c.extend_from_slice(t);
        c.extend_from_slice(d);
        c.extend(crc32fast::hash(&[t, d].concat()).to_be_bytes());
        c
    };
    let mut ihdr = (w as u32).to_be_bytes().to_vec();
    ihdr.extend((h as u32).to_be_bytes());
    ihdr.extend([8, 6, 0, 0, 0]);
    let mut out = b"\x89PNG\r\n\x1a\n".to_vec();
    out.extend(chunk(b"IHDR", &ihdr));
    out.extend(chunk(b"IDAT", &crate::zlib::compress(&raw, 9, 15)));
    out.extend(chunk(b"IEND", b""));
    args::write(path, &out);
}

fn alpha(im: &Img, x: usize, y: usize) -> u8 {
    im.px[(y * im.w + x) * 4 + 3]
}

fn opaque_rows(im: &Img) -> Vec<bool> {
    (0..im.h).map(|y| (0..im.w).step_by(2).any(|x| alpha(im, x, y) > 24)).collect()
}

fn bbox(im: &Img, y0: usize, y1: usize) -> (usize, usize, usize, usize) {
    let (mut x0, mut yy0, mut x1, mut yy1) = (usize::MAX, usize::MAX, 0, 0);
    for y in y0..y1 {
        for x in 0..im.w {
            if alpha(im, x, y) > 24 {
                (x0, yy0, x1, yy1) = (x0.min(x), yy0.min(y), x1.max(x + 1), yy1.max(y + 1));
            }
        }
    }
    if x0 == usize::MAX {
        die("ValueError: min() arg is an empty sequence");
    }
    (x0, yy0, x1, yy1)
}

fn crop(im: &Img, (x0, y0, x1, y1): (usize, usize, usize, usize)) -> Img {
    let mut px = Vec::new();
    for y in y0..y1 {
        px.extend_from_slice(&im.px[(y * im.w + x0) * 4..(y * im.w + x1) * 4]);
    }
    Img { w: x1 - x0, h: y1 - y0, px }
}

/// Box-filter resample (premultiplied) to nw x nh.
fn scale(im: &Img, nw: usize, nh: usize) -> Vec<u8> {
    let (w, h) = (im.w, im.h);
    let mut out = vec![0u8; nw * nh * 4];
    for oy in 0..nh {
        let (sy0, sy1) = (oy * h / nh, (oy * h / nh + 1).max((oy + 1) * h / nh));
        for ox in 0..nw {
            let (sx0, sx1) = (ox * w / nw, (ox * w / nw + 1).max((ox + 1) * w / nw));
            let (mut r, mut g, mut b, mut a, mut n) = (0u64, 0u64, 0u64, 0u64, 0u64);
            for y in sy0..sy1 {
                for x in sx0..sx1 {
                    let o = (y * w + x) * 4;
                    let al = im.px[o + 3] as u64;
                    r += im.px[o] as u64 * al;
                    g += im.px[o + 1] as u64 * al;
                    b += im.px[o + 2] as u64 * al;
                    a += al;
                    n += 1;
                }
            }
            let o = (oy * nw + ox) * 4;
            if a > 0 {
                out[o..o + 4].copy_from_slice(&[(r / a) as u8, (g / a) as u8, (b / a) as u8, (a / n) as u8]);
            }
        }
    }
    out
}

pub fn main(argv: &[String]) {
    let a = args::parse("make_branding_wordmark", argv, &[]);
    a.only(&[]);
    let branding = repo_root("content/make_branding_wordmark.py").join("shared/assets").join("branding");
    let logo = read_png(&branding.join("rinkside-logo.png"));
    let title = read_png(&branding.join("rinkside-title.png"));
    let rows = opaque_rows(&title);
    // The lettering is the last opaque band of the stacked title, below a clear gap.
    let mut y = title.h as isize - 1;
    while !rows[y as usize] {
        y -= 1;
    }
    let text_bottom = (y + 1) as usize;
    while y >= 0 && rows[y as usize] {
        y -= 1;
    }
    let text = crop(&title, bbox(&title, (y + 1) as usize, text_bottom));
    let emblem = crop(&logo, bbox(&logo, 0, logo.h));
    let text_h = 96;
    let text_w = text.w * text_h / text.h;
    let emblem_h = text_h * 2;
    let emblem_w = emblem.w * emblem_h / emblem.h;
    let (gap, pad) = (text_h / 3, 8);
    let (ww, hh) = (pad + emblem_w + gap + text_w + pad, emblem_h + 2 * pad);
    let mut out = vec![0u8; ww * hh * 4];
    for (src, (nw, nh), (dx, dy)) in [
        (&emblem, (emblem_w, emblem_h), (pad, pad)),
        (&text, (text_w, text_h), (pad + emblem_w + gap, pad + (emblem_h - text_h) / 2)),
    ] {
        let small = scale(src, nw, nh);
        for yy in 0..nh {
            let at = ((dy + yy) * ww + dx) * 4;
            out[at..at + nw * 4].copy_from_slice(&small[yy * nw * 4..(yy + 1) * nw * 4]);
        }
    }
    write_png(&branding.join("rinkside-wordmark.png"), ww, hh, &out);
    println!("rinkside-wordmark.png {ww}x{hh}");
}
