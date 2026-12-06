//! 字型檔由非特權預覽程序解析，桌面只接收字型資訊和像素。
use serde::Serialize;
use std::{
    ffi::OsStr,
    fs::{self, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};
use tiny_skia::{Color, FillRule, Paint, PathBuilder, Pixmap, Transform};
use ttf_parser::{Face, GlyphId, OutlineBuilder, PlatformId, name_id};

const MAX_INPUT: u64 = 64 * 1024 * 1024;
const MAX_NAME_BYTES: usize = 128;
const MAX_SEGMENTS: usize = 4096;
const SAMPLES: [(&str, &str); 4] = [
    ("en", "Aa Bb Cc Xx Yy Zz"),
    ("zh-TW", "天地山水 文字之美"),
    ("ja", "あいうえお アイウエオ"),
    ("ko", "가나다라마바사 한글"),
];
// OpenType platform 1, encoding 0. https://encoding.spec.whatwg.org/index-macintosh.txt
const MAC_ROMAN_HIGH: [char; 128] = [
    '\u{c4}', '\u{c5}', '\u{c7}', '\u{c9}', '\u{d1}', '\u{d6}', '\u{dc}', '\u{e1}', '\u{e0}',
    '\u{e2}', '\u{e4}', '\u{e3}', '\u{e5}', '\u{e7}', '\u{e9}', '\u{e8}', '\u{ea}', '\u{eb}',
    '\u{ed}', '\u{ec}', '\u{ee}', '\u{ef}', '\u{f1}', '\u{f3}', '\u{f2}', '\u{f4}', '\u{f6}',
    '\u{f5}', '\u{fa}', '\u{f9}', '\u{fb}', '\u{fc}', '\u{2020}', '\u{b0}', '\u{a2}', '\u{a3}',
    '\u{a7}', '\u{2022}', '\u{b6}', '\u{df}', '\u{ae}', '\u{a9}', '\u{2122}', '\u{b4}', '\u{a8}',
    '\u{2260}', '\u{c6}', '\u{d8}', '\u{221e}', '\u{b1}', '\u{2264}', '\u{2265}', '\u{a5}',
    '\u{b5}', '\u{2202}', '\u{2211}', '\u{220f}', '\u{3c0}', '\u{222b}', '\u{aa}', '\u{ba}',
    '\u{3a9}', '\u{e6}', '\u{f8}', '\u{bf}', '\u{a1}', '\u{ac}', '\u{221a}', '\u{192}', '\u{2248}',
    '\u{2206}', '\u{ab}', '\u{bb}', '\u{2026}', '\u{a0}', '\u{c0}', '\u{c3}', '\u{d5}', '\u{152}',
    '\u{153}', '\u{2013}', '\u{2014}', '\u{201c}', '\u{201d}', '\u{2018}', '\u{2019}', '\u{f7}',
    '\u{25ca}', '\u{ff}', '\u{178}', '\u{2044}', '\u{20ac}', '\u{2039}', '\u{203a}', '\u{fb01}',
    '\u{fb02}', '\u{2021}', '\u{b7}', '\u{201a}', '\u{201e}', '\u{2030}', '\u{c2}', '\u{ca}',
    '\u{c1}', '\u{cb}', '\u{c8}', '\u{cd}', '\u{ce}', '\u{cf}', '\u{cc}', '\u{d3}', '\u{d4}',
    '\u{f8ff}', '\u{d2}', '\u{da}', '\u{db}', '\u{d9}', '\u{131}', '\u{2c6}', '\u{2dc}', '\u{af}',
    '\u{2d8}', '\u{2d9}', '\u{2da}', '\u{b8}', '\u{2dd}', '\u{2db}', '\u{2c7}',
];

pub(super) fn matches(signature: &[u8]) -> bool {
    let Some(header) = signature.get(..12) else {
        return false;
    };
    match &header[..4] {
        b"ttcf" => {
            matches!(&header[4..8], b"\x00\x01\x00\x00" | b"\x00\x02\x00\x00")
                && header[8..12] != [0; 4]
        }
        b"\x00\x01\x00\x00" | b"OTTO" | b"true" => {
            (1..=4096).contains(&u16::from_be_bytes([header[4], header[5]]))
        }
        _ => false,
    }
}

fn read(mut input: impl Read) -> io::Result<Vec<u8>> {
    let mut bytes = vec![0; 12];
    input.read_exact(&mut bytes).map_err(|error| {
        if error.kind() == ErrorKind::UnexpectedEof {
            ErrorKind::InvalidData.into()
        } else {
            error
        }
    })?;
    if !matches(&bytes) {
        return Err(ErrorKind::InvalidData.into());
    }
    input
        .take(MAX_INPUT + 1 - bytes.len() as u64)
        .read_to_end(&mut bytes)?;
    if bytes.len() as u64 > MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(bytes)
}

pub(super) fn open(path: &Path) -> io::Result<impl Read> {
    let path = fs::canonicalize(path)?;
    let meta = fs::symlink_metadata(&path)?;
    if !meta.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    if meta.len() > MAX_INPUT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    Ok(file)
}

fn font_name(face: &Face<'_>, ids: &[u16]) -> String {
    let record = ids.iter().find_map(|&id| {
        face.names()
            .into_iter()
            .filter(|name| {
                name.name_id == id
                    && (1..=4096).contains(&name.name.len())
                    && (name.is_unicode()
                        || (name.platform_id == PlatformId::Macintosh && name.encoding_id == 0))
            })
            .max_by_key(|name| {
                (
                    name.is_unicode(),
                    name.language_id == if name.is_unicode() { 0x0409 } else { 0 },
                )
            })
    });
    let text = record
        .map(|name| {
            if name.is_unicode() {
                name.to_string().unwrap_or_default()
            } else {
                name.name
                    .iter()
                    .map(|&byte| {
                        if byte.is_ascii() {
                            char::from(byte)
                        } else {
                            MAC_ROMAN_HIGH[usize::from(byte - 0x80)]
                        }
                    })
                    .collect()
            }
        })
        .unwrap_or_default();
    let mut clean = String::new();
    for c in text.trim().chars().filter(|c| !c.is_control()) {
        if clean.len() + c.len_utf8() > MAX_NAME_BYTES {
            break;
        }
        clean.push(c);
    }
    clean
}

#[derive(Serialize)]
struct Info {
    face_index: u32,
    face_count: u32,
    family: String,
    style: String,
    full_name: String,
    postscript_name: String,
    version: String,
    glyph_count: u16,
    units_per_em: u16,
    variable: bool,
    sample_languages: Vec<&'static str>,
}

fn supports(face: &Face<'_>, text: &str) -> bool {
    text.chars()
        .filter(|c| !c.is_whitespace())
        .all(|c| face.glyph_index(c).is_some())
}

fn inspect(bytes: &[u8], index: u32) -> io::Result<(Face<'_>, Info)> {
    let count = ttf_parser::fonts_in_collection(bytes).unwrap_or(1);
    if bytes.starts_with(b"ttcf") && count as usize > bytes.len().saturating_sub(12) / 4 {
        return Err(ErrorKind::InvalidData.into());
    }
    if index >= count {
        return Err(ErrorKind::InvalidInput.into());
    }
    let face = Face::parse(bytes, index).map_err(|_| ErrorKind::InvalidData)?;
    let info = Info {
        face_index: index,
        face_count: count,
        family: font_name(&face, &[name_id::TYPOGRAPHIC_FAMILY, name_id::FAMILY]),
        style: font_name(&face, &[name_id::TYPOGRAPHIC_SUBFAMILY, name_id::SUBFAMILY]),
        full_name: font_name(&face, &[name_id::FULL_NAME]),
        postscript_name: font_name(&face, &[name_id::POST_SCRIPT_NAME]),
        version: font_name(&face, &[name_id::VERSION]),
        glyph_count: face.number_of_glyphs(),
        units_per_em: face.units_per_em(),
        variable: face.is_variable(),
        sample_languages: SAMPLES
            .iter()
            .filter(|(_, sample)| supports(&face, sample))
            .map(|(language, _)| *language)
            .collect(),
    };
    Ok((face, info))
}

pub(super) fn info(input: impl Read, index: u32, out: &mut impl Write) -> io::Result<()> {
    let bytes = read(input)?;
    let (_, info) = inspect(&bytes, index)?;
    serde_json::to_writer(&mut *out, &info)?;
    writeln!(out)
}

#[derive(Default)]
struct Outline {
    path: PathBuilder,
    segments: usize,
    invalid: bool,
}

impl Outline {
    fn accept(&mut self, coords: &[f32]) -> bool {
        self.segments = self.segments.saturating_add(1);
        self.invalid |= self.segments > MAX_SEGMENTS
            || coords
                .iter()
                .any(|p| !p.is_finite() || p.abs() > 1_000_000.0);
        !self.invalid
    }
}

impl OutlineBuilder for Outline {
    fn move_to(&mut self, x: f32, y: f32) {
        if self.accept(&[x, y]) {
            self.path.move_to(x, y);
        }
    }
    fn line_to(&mut self, x: f32, y: f32) {
        if self.accept(&[x, y]) {
            self.path.line_to(x, y);
        }
    }
    fn quad_to(&mut self, x1: f32, y1: f32, x: f32, y: f32) {
        if self.accept(&[x1, y1, x, y]) {
            self.path.quad_to(x1, y1, x, y);
        }
    }
    fn curve_to(&mut self, x1: f32, y1: f32, x2: f32, y2: f32, x: f32, y: f32) {
        if self.accept(&[x1, y1, x2, y2, x, y]) {
            self.path.cubic_to(x1, y1, x2, y2, x, y);
        }
    }
    fn close(&mut self) {
        if self.accept(&[]) {
            self.path.close();
        }
    }
}

fn specimen(face: &Face<'_>, width: u32, height: u32) -> io::Result<(Pixmap, bool)> {
    let mut pixmap = Pixmap::new(width, height).ok_or(ErrorKind::OutOfMemory)?;
    pixmap.fill(Color::from_rgba8(255, 255, 255, 255));
    let mut ink = Paint::default();
    ink.set_color_rgba8(33, 40, 52, 255);
    ink.anti_alias = true;
    let mut rows: Vec<Vec<GlyphId>> = SAMPLES
        .iter()
        .map(|(_, sample)| *sample)
        .chain([
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
            "abcdefghijklmnopqrstuvwxyz",
            "0123456789 !?@#%&",
        ])
        .filter(|sample| supports(face, sample))
        .map(|sample| {
            sample
                .chars()
                .map(|c| face.glyph_index(c).unwrap_or(GlyphId(0)))
                .collect()
        })
        .collect();
    if rows.is_empty() {
        // 符號或圖示字型可能沒有一般文字碼位，顯示各自的前幾個字形。
        rows.extend(
            (1..face.number_of_glyphs().min(33))
                .collect::<Vec<_>>()
                .chunks(8)
                .map(|ids| ids.iter().copied().map(GlyphId).collect()),
        );
    }
    let em = f32::from(face.units_per_em());
    let ascent = f32::from(face.ascender()).clamp(em * 0.55, em * 1.25);
    let descent = (-f32::from(face.descender())).clamp(em * 0.18, em * 0.55);
    let margin = (width as f32 * 0.05).max(1.0);
    let row_height = height as f32 / (rows.len() + 2) as f32;
    let mut top = row_height * 0.5;
    let mut visible = false;
    for (index, row) in rows.into_iter().enumerate() {
        let band = row_height * if index == 0 { 2.0 } else { 1.0 };
        let advances: Vec<f32> = row
            .iter()
            .map(|&id| f32::from(face.glyph_hor_advance(id).unwrap_or(0)))
            .collect();
        let length = advances.iter().sum::<f32>().max(em);
        let scale =
            (band * 0.94 / (ascent + descent)).min((width as f32 - 2.0 * margin).max(1.0) / length);
        let baseline = top + (band + (ascent - descent) * scale) / 2.0;
        let mut x = margin;
        for (id, advance) in row.into_iter().zip(advances) {
            if id.0 != 0 {
                let mut outline = Outline::default();
                if face.outline_glyph(id, &mut outline).is_some()
                    && !outline.invalid
                    && let Some(path) = outline.path.finish()
                {
                    let transform = Transform::from_row(scale, 0.0, 0.0, -scale, x, baseline);
                    pixmap.fill_path(&path, &ink, FillRule::Winding, transform, None);
                    visible = true;
                }
            }
            x += advance * scale;
        }
        top += band;
    }
    Ok((pixmap, visible))
}

pub(super) fn draw(
    input: impl Read,
    index: u32,
    fit: Option<(u32, u32)>,
    out: &mut impl Write,
) -> io::Result<()> {
    let bytes = read(input)?;
    let (face, info) = inspect(&bytes, index)?;
    let (width, height) = fit.unwrap_or((800, 360));
    let (width, height) = (width.min(960), height.saturating_sub(36).clamp(1, 360));
    let (image, visible) = specimen(&face, width, height)?;
    writeln!(
        out,
        "F\t{width}\t{height}\t{}\t{}\t{}\t{}\t{}\t{}",
        info.face_index,
        info.face_count,
        info.glyph_count,
        u8::from(visible),
        super::hex(OsStr::new(&info.family)),
        super::hex(OsStr::new(&info.style))
    )?;
    let mut row = vec![0; width as usize * 4];
    for pixels in image.data().chunks_exact(row.len()) {
        for (source, dest) in pixels.chunks_exact(4).zip(row.chunks_exact_mut(4)) {
            dest.copy_from_slice(&[source[2], source[1], source[0], 0]);
        }
        out.write_all(&row)?;
    }
    Ok(())
}
