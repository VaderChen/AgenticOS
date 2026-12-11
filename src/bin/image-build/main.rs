mod disk;
mod splash;
mod zhuyin;
use agenticos::machine::{Arch, executable};
use anyhow::{Context, Result, ensure};
use flate2::read::GzDecoder;
use sha2::{Digest, Sha256};
use std::{
    env,
    fs::{self, File},
    io::{self, BufRead, BufReader},
    path::{Path, PathBuf},
    process::Command,
};

// 桌面時鐘與世界時鐘共用城市名稱，精簡系統使用同一版 IANA 資料的延伸規則。
fn clock_zones() -> Result<()> {
    let mut rows = String::new();
    for line in include_str!("../../../assets/world-clock.tsv").lines() {
        let fields: Vec<_> = line.split('\t').collect();
        ensure!(fields.len() == 5, "時區資料欄位不符");
        let (_, data) = jiff_tzdb::get(fields[0]).context("缺少時區資料")?;
        let rule = data
            .strip_suffix(b"\n")
            .and_then(|s| s.rsplit(|b| *b == b'\n').next())
            .context("缺少時區規則")?;
        let rule = std::str::from_utf8(rule)?;
        ensure!(!rule.is_empty(), "時區規則為空");
        let names = fields[1..]
            .iter()
            .map(serde_json::to_string)
            .collect::<serde_json::Result<Vec<_>>>()?
            .join(",");
        rows.push_str(&format!(
            "{{{},{},{{{names}}}}},\n",
            serde_json::to_string(fields[0])?,
            serde_json::to_string(rule)?
        ));
    }
    fs::write("build/clock-zones.inc", rows)?;
    Ok(())
}
fn resources() -> Result<()> {
    let mut widths = vec![0u8; 65536];
    let mut font = vec![0; 65536 * 32];
    let gz = GzDecoder::new(File::open("assets/unifont.hex.gz")?);
    for line in BufReader::new(gz).lines() {
        let line = line?;
        let Some((cp, hex)) = line.split_once(':') else {
            continue;
        };
        let cp = usize::from_str_radix(cp, 16)?;
        if cp >= 65536 || !matches!(hex.len(), 32 | 64) {
            continue;
        }
        let size = hex.len() / 2;
        widths[cp] = (size / 2) as u8;
        for j in 0..size {
            font[cp * 32 + if size == 16 { j * 2 } else { j }] =
                u8::from_str_radix(&hex[j * 2..j * 2 + 2], 16)?;
        }
    }
    fs::write("build/font.bin", font)?;
    fs::write("build/width.bin", &widths)?;
    let mut rows = Vec::new();
    for line in fs::read_to_string("assets/cangjie5.base.dict.yaml")?.lines() {
        let mut parts = line.split('\t');
        let Some(cp) = parts.next() else { continue };
        let Some(code) = parts.next() else { continue };
        let mut chars = cp.chars();
        let Some(ch) = chars.next() else { continue };
        if chars.next().is_some()
            || ch as u32 >= 65536
            || widths[ch as usize] == 0
            || !(1..=5).contains(&code.len())
            || !code.bytes().all(|c| c.is_ascii_lowercase())
        {
            continue;
        }
        let k = code
            .bytes()
            .fold(0u32, |n, c| n * 27 + u32::from(c - b'a' + 1));
        rows.push((k, ch as u32));
    }
    rows.sort_by_key(|row| row.0);
    let mut binary = Vec::with_capacity(rows.len() * 8);
    for (k, ch) in rows {
        binary.extend(k.to_le_bytes());
        binary.extend(ch.to_le_bytes());
    }
    fs::write("build/cangjie.bin", binary)?;
    zhuyin::build(&widths)?;
    let source = fs::read_to_string("kernel/strings.tsv")?;
    let mut lines = source.lines();
    let tags = lines
        .next()
        .context("缺少字串表頭")?
        .split('\t')
        .skip(1)
        .collect::<Vec<_>>();
    ensure!(tags == agenticos::LANGUAGES, "桌面與服務的語言清單不一致");
    let columns = tags.len() + 1;
    let records: Vec<Vec<&str>> = lines.map(|l| l.split('\t').collect()).collect();
    ensure!(
        columns > 1
            && records
                .iter()
                .all(|r| r.len() == columns && r.iter().all(|s| !s.is_empty())),
        "缺少翻譯"
    );
    let column = |j: usize| {
        records
            .iter()
            .map(|r| serde_json::to_string(r[j]))
            .collect::<serde_json::Result<Vec<_>>>()
            .map(|v| v.join(","))
    };
    let ids = records
        .iter()
        .map(|r| format!("T_{}", r[0]))
        .collect::<Vec<_>>()
        .join(",");
    let codes = tags
        .iter()
        .map(serde_json::to_string)
        .collect::<serde_json::Result<Vec<_>>>()?
        .join(",");
    let mut out = format!(
        "#pragma once\nenum {{{ids},T_COUNT}};\nenum {{UI_LANGUAGE_COUNT={}}};\n#ifdef CATALOG_DATA\nstatic const char *locale_tags[]={{{codes}}};\nstatic const char *keys[]={{{}}};\nstatic const char *catalog[][T_COUNT]={{\n",
        tags.len(),
        column(0)?
    );
    for j in 1..columns {
        out.push_str(&format!("{{{}}},\n", column(j)?));
    }
    out.push_str("};\n#endif\n");
    out.push_str(&format!(
        "#define AGENTICOS_RELEASE {}\n",
        serde_json::to_string(include_str!("../../../VERSION").trim())?
    ));
    fs::write("build/strings.h", out)?;
    clock_zones()?;
    splash::build()
}
fn tool(var: &str, candidates: &[&str]) -> Result<PathBuf> {
    if let Some(v) = env::var_os(var) {
        return Ok(v.into());
    }
    candidates
        .iter()
        .find_map(|c| executable(c))
        .with_context(|| format!("找不到 {}，可用 {var} 指定", candidates[0]))
}
fn run(cmd: &mut Command) -> Result<()> {
    let status = cmd
        .status()
        .with_context(|| format!("無法執行 {:?}", cmd.get_program()))?;
    ensure!(status.success(), "{:?} 建置失敗", cmd.get_program());
    Ok(())
}
fn efi(arch: Arch) -> &'static str {
    match arch {
        Arch::X64 => "BOOTX64.EFI",
        Arch::Arm64 => "BOOTAA64.EFI",
    }
}
fn build(arch: Arch, notice: &[u8]) -> Result<()> {
    let (name, triple, short) = match arch {
        Arch::X64 => ("x64", "x86_64", "BOOTX64 EFI"),
        Arch::Arm64 => ("arm64", "aarch64", "BOOTAA64EFI"),
    };
    let dir = Path::new("build").join(name);
    fs::create_dir_all(&dir)?;
    let cc = tool("CC", &["clang"])?;
    let target = format!("--target={triple}-pc-windows-msvc");
    let mut objects = Vec::new();
    let messages = dir.join("messages.obj");
    run(
        Command::new(env::var_os("RUSTC").unwrap_or_else(|| "rustc".into()))
            .args([
                "--edition",
                "2024",
                "--crate-type",
                "lib",
                "--emit=obj",
                "-C",
                "panic=abort",
                "-C",
                "opt-level=s",
                "--target",
                &format!("{triple}-unknown-uefi"),
            ])
            .arg("kernel/messages.rs")
            .arg("-o")
            .arg(&messages),
    )?;
    objects.push(messages);
    for srcdir in ["boot", "kernel", "kernel/drivers", &format!("arch/{name}")] {
        let mut files = fs::read_dir(srcdir)?
            .map(|e| e.map(|e| e.path()))
            .collect::<io::Result<Vec<_>>>()?;
        files.sort();
        for src in files
            .into_iter()
            .filter(|s| s.extension().is_some_and(|e| e == "c"))
        {
            let obj = dir
                .join(src.file_name().context("缺少檔名")?)
                .with_extension("obj");
            let mut cmd = Command::new(&cc);
            cmd.args([
                &target,
                "-std=c11",
                "-ffreestanding",
                "-DAGENTICOS_UEFI",
                "-fno-stack-protector",
                "-fno-builtin",
                "-mgeneral-regs-only",
                "-mno-stack-arg-probe",
                "-Os",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Ibuild",
            ]);
            if arch == Arch::X64 {
                cmd.arg("-mno-red-zone");
            }
            run(cmd.arg("-c").arg(src).arg("-o").arg(&obj))?;
            objects.push(obj);
        }
    }
    let start = dir.join("start.obj");
    match arch {
        Arch::X64 => run(Command::new(tool("NASM", &["nasm"])?)
            .args(["-f", "win64", "arch/x64/start.asm", "-o"])
            .arg(&start))?,
        Arch::Arm64 => run(Command::new(&cc)
            .args([&target, "-c", "arch/arm64/start.S", "-o"])
            .arg(&start))?,
    }
    let linked = dir.join(efi(arch));
    let lld = tool(
        "LD_LLD",
        &[
            "lld-link",
            "/opt/homebrew/opt/lld@21/bin/lld-link",
            "/opt/homebrew/opt/lld/bin/lld-link",
        ],
    )?;
    run(Command::new(lld)
        .args([
            "/subsystem:efi_application",
            "/entry:efi_main",
            "/nodefaultlib",
            &format!("/machine:{name}"),
            "/timestamp:0",
            &format!("/out:{}", linked.display()),
        ])
        .arg(start)
        .args(objects))?;
    let image = format!("dist/AgenticOS-{}.img", arch.name());
    disk::write(Path::new(&image), short, &fs::read(&linked)?, notice)?;
    fs::copy(linked, Path::new("dist").join(efi(arch)))?;
    println!("{image}");
    Ok(())
}
fn main() -> Result<()> {
    if env::args().skip(1).eq(["--resources"]) {
        fs::create_dir_all("build")?;
        return resources();
    }
    let args: Vec<Arch> = env::args()
        .skip(1)
        .map(|s| s.parse())
        .collect::<Result<_>>()?;
    let targets = if args.is_empty() {
        &Arch::BOTH[..]
    } else {
        &args
    };
    fs::create_dir_all("build")?;
    fs::create_dir_all("dist")?;
    resources()?;
    let mut notice = Vec::new();
    for path in [
        "assets/NOTICE.txt",
        "assets/OFL.txt",
        "assets/VIRTIO-LICENSE.txt",
        "assets/GPL-2.0.txt",
        "kernel/third_party/md4c/LICENSE.md",
    ] {
        notice.extend(fs::read(path)?);
        notice.push(b'\n');
    }
    for &arch in targets {
        build(arch, &notice)?;
    }
    fs::write("dist/NOTICE.txt", notice)?;
    let mut sums = String::new();
    for arch in Arch::BOTH {
        for name in [format!("AgenticOS-{}.img", arch.name()), efi(arch).into()] {
            let p = Path::new("dist").join(&name);
            if p.try_exists()? {
                let mut sha = Sha256::new();
                io::copy(&mut File::open(p)?, &mut sha)?;
                sums.push_str(&format!("{:x}  {name}\n", sha.finalize()));
            }
        }
    }
    fs::write("dist/SHA256SUMS", sums)?;
    Ok(())
}
