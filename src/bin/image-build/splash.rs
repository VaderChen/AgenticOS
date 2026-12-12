use anyhow::{Context, Result, ensure};
use sha2::{Digest, Sha256};
use std::{
    collections::HashMap,
    fmt::Write as _,
    fs,
    io::{Read, Seek, Write as _},
    process::Command,
};
use tempfile::NamedTempFile;

const SOURCE: &str = "assets/boot/agenticos.gif";
const FPS: usize = 20;

fn publish(path: &str, data: &[u8]) -> Result<()> {
    if fs::read(path).is_ok_and(|existing| existing == data) {
        return Ok(());
    }
    let mut output = NamedTempFile::new_in("build")?;
    output.write_all(data)?;
    output.persist(path)?;
    Ok(())
}

#[derive(Clone, Copy)]
struct Bounds {
    left: usize,
    top: usize,
    right: usize,
    bottom: usize,
}

impl Bounds {
    fn empty(w: usize, h: usize) -> Self {
        Self {
            left: w,
            top: h,
            right: 0,
            bottom: 0,
        }
    }
    fn include(&mut self, x: usize, y: usize) {
        self.left = self.left.min(x);
        self.top = self.top.min(y);
        self.right = self.right.max(x + 1);
        self.bottom = self.bottom.max(y + 1);
    }
    fn values(self) -> [usize; 4] {
        if self.right == 0 {
            [0; 4]
        } else {
            [
                self.left,
                self.top,
                self.right - self.left,
                self.bottom - self.top,
            ]
        }
    }
}

pub fn build() -> Result<()> {
    let gif = fs::read(SOURCE)?;
    ensure!(
        gif.len() >= 10 && matches!(&gif[..6], b"GIF87a" | b"GIF89a"),
        "開機美術檔需要 GIF 格式"
    );
    let w = u16::from_le_bytes([gif[6], gif[7]]) as usize;
    let h = u16::from_le_bytes([gif[8], gif[9]]) as usize;
    ensure!(
        w > 0 && h > 0 && w * h <= 4096 * 2160,
        "開機動畫畫布尺寸超出範圍"
    );
    let frame_bytes = w * h * 3;
    let limit = (768 * 1024 * 1024 / frame_bytes).min(256);
    let mut raw = tempfile::tempfile_in("build")?;
    let decoded = Command::new("ffmpeg")
        .args([
            "-nostdin",
            "-v",
            "error",
            "-ignore_loop",
            "1",
            "-i",
            SOURCE,
            "-vf",
            &format!("fps={FPS}"),
            "-frames:v",
            &(limit + 1).to_string(),
            "-pix_fmt",
            "rgb24",
            "-f",
            "rawvideo",
            "pipe:1",
        ])
        .stdout(raw.try_clone()?)
        .output()
        .context("建置開機動畫需要 FFmpeg")?;
    ensure!(
        decoded.status.success(),
        "解碼開機 GIF 失敗：{}",
        String::from_utf8_lossy(&decoded.stderr)
    );
    let length = raw.metadata()?.len() as usize;
    let count = length / frame_bytes;
    ensure!(
        (1..=limit).contains(&count) && length == count * frame_bytes,
        "開機動畫長度超出範圍"
    );
    raw.rewind()?;
    let mut first = vec![0; frame_bytes];
    let mut frame = vec![0; frame_bytes];
    raw.read_exact(&mut first)?;
    let to_rgb = |p: &[u8]| u32::from_be_bytes([0, p[0], p[1], p[2]]);
    let background = to_rgb(&first[..3]);
    let mut base = Bounds::empty(w, h);
    let mut motion = Bounds::empty(w, h);
    for (i, p) in first.chunks_exact(3).enumerate() {
        if to_rgb(p) != background {
            base.include(i % w, i / w);
        }
    }
    for _ in 1..count {
        raw.read_exact(&mut frame)?;
        for (i, (a, b)) in frame.chunks_exact(3).zip(first.chunks_exact(3)).enumerate() {
            if a != b {
                motion.include(i % w, i / w);
            }
        }
    }
    // 首幀保留完整圖案，後續各幀都存相同活動區，可按時鐘直接跳到最新幀。
    let mut colors = vec![background];
    let mut lookup = HashMap::from([(background, 0u16)]);
    let mut pixels = Vec::new();
    let mut offsets = Vec::new();
    raw.rewind()?;
    for n in 0..count {
        raw.read_exact(&mut frame)?;
        offsets.push(pixels.len());
        let [x, y, width, height] = if n == 0 { base } else { motion }.values();
        for row in y..y + height {
            let mut columns = frame[3 * (row * w + x)..3 * (row * w + x + width)]
                .chunks_exact(3)
                .peekable();
            while let Some(pixel) = columns.next() {
                let mut run = 1u16;
                while columns.next_if(|&next| next == pixel).is_some() {
                    run += 1;
                }
                let rgb = to_rgb(pixel);
                let index = match lookup.get(&rgb) {
                    Some(&i) => i,
                    None => {
                        let i = u16::try_from(colors.len()).context("開機動畫色數超出範圍")?;
                        lookup.insert(rgb, i);
                        colors.push(rgb);
                        i
                    }
                };
                pixels.extend_from_slice(&run.to_le_bytes());
                pixels.extend_from_slice(&index.to_le_bytes());
            }
        }
    }
    let mut header = format!(
        "#define BOOT_W {w}\n#define BOOT_H {h}\n#define BOOT_FRAMES {count}\n#define BOOT_FRAME_MS {}\n#define BOOT_ART_BYTES {}\n#define BOOT_ART_SHA256 \"{:x}\"\n#ifndef __ASSEMBLER__\n",
        1000 / FPS,
        pixels.len(),
        Sha256::digest(&pixels)
    );
    for (name, bounds) in [("base", base), ("motion", motion)] {
        let [x, y, width, height] = bounds.values();
        writeln!(
            header,
            "static const struct Patch {name} = {{{x},{y},{width},{height}}};"
        )?;
    }
    header.push_str("static const size_t offsets[] = {\n");
    for offset in offsets {
        writeln!(header, "{offset},")?;
    }
    header.push_str("};\n");
    header.push_str("static const uint32_t colors[] = {\n");
    for rgb in colors {
        writeln!(header, "0x{rgb:06x},")?;
    }
    header.push_str("};\n#endif\n");
    // 同時核對壓縮資料摘要、色盤、範圍、偏移及播放時序。
    let render_hash = Sha256::digest(header.as_bytes());
    writeln!(header, "#define BOOT_RENDER_SHA256 \"{render_hash:x}\"")?;
    publish("build/boot-art.bin", &pixels)?;
    publish("build/boot-art.h", header.as_bytes())
}
