use anyhow::{Context, Result, ensure};
use std::{collections::HashMap, fmt::Write as _, fs, io::Write as _, process::Command};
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
        w > 0 && h > 0 && w * h <= 1024 * 1024,
        "開機動畫畫布尺寸超出範圍"
    );
    let frame_bytes = w * h * 3;
    let limit = (96 * 1024 * 1024 / frame_bytes).min(256);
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
        .output()
        .context("建置開機動畫需要 FFmpeg")?;
    ensure!(
        decoded.status.success(),
        "解碼開機 GIF 失敗：{}",
        String::from_utf8_lossy(&decoded.stderr)
    );
    let bytes = decoded.stdout;
    let count = bytes.len() / frame_bytes;
    ensure!(
        (1..=limit).contains(&count) && bytes.len() == count * frame_bytes,
        "開機動畫長度超出範圍"
    );
    let first = &bytes[..frame_bytes];
    let to_rgb = |p: &[u8]| u32::from_be_bytes([0, p[0], p[1], p[2]]);
    let background = to_rgb(&first[..3]);
    let mut base = Bounds::empty(w, h);
    let mut motion = Bounds::empty(w, h);
    for (i, p) in first.chunks_exact(3).enumerate() {
        if to_rgb(p) != background {
            base.include(i % w, i / w);
        }
    }
    for frame in bytes[frame_bytes..].chunks_exact(frame_bytes) {
        for (i, (a, b)) in frame.chunks_exact(3).zip(first.chunks_exact(3)).enumerate() {
            if a != b {
                motion.include(i % w, i / w);
            }
        }
    }
    // 首幀保留完整圖案，後續各幀都存相同活動區，可按時鐘直接跳到最新幀。
    let mut colors = vec![background];
    let mut lookup = HashMap::from([(background, 0u16)]);
    let mut indices = Vec::new();
    for (n, frame) in bytes.chunks_exact(frame_bytes).enumerate() {
        let [x, y, width, height] = if n == 0 { base } else { motion }.values();
        for row in y..y + height {
            for p in frame[3 * (row * w + x)..3 * (row * w + x + width)].chunks_exact(3) {
                let rgb = to_rgb(p);
                let index = match lookup.get(&rgb) {
                    Some(&i) => i,
                    None => {
                        let i = u16::try_from(colors.len()).context("開機動畫色數超出範圍")?;
                        lookup.insert(rgb, i);
                        colors.push(rgb);
                        i
                    }
                };
                indices.push(index);
            }
        }
    }
    let narrow = colors.len() <= 256;
    let pixels: Vec<u8> = if narrow {
        indices.iter().map(|&i| i as u8).collect()
    } else {
        indices.into_iter().flat_map(u16::to_le_bytes).collect()
    };
    let mut header = format!(
        "#define BOOT_W {w}\n#define BOOT_H {h}\n#define BOOT_FRAMES {count}\n#define BOOT_FRAME_MS {}\n#define BOOT_INDEX_BYTES {}\n",
        1000 / FPS,
        if narrow { 1 } else { 2 }
    );
    for (name, bounds) in [("base", base), ("motion", motion)] {
        let [x, y, width, height] = bounds.values();
        writeln!(
            header,
            "static const struct Patch {name} = {{{x},{y},{width},{height}}};"
        )?;
    }
    header.push_str("static const uint32_t colors[] = {\n");
    for rgb in colors {
        writeln!(header, "0x{rgb:06x},")?;
    }
    header.push_str("};\n");
    publish("build/boot-art.bin", &pixels)?;
    publish("build/boot-art.h", header.as_bytes())
}
