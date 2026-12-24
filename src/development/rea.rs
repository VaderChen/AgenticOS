//! REA 只解碼資料，不載入或執行目標程式。
use anyhow::{Context, Result, bail, ensure};
use capstone::prelude::*;
use object::{Object, ObjectSection, SectionKind};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub const ID: &str = "development.rea";
const MAX_FILE: usize = 64 * 1024 * 1024;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    arch: String,
    hex: String,
    #[serde(default)]
    address: String,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

fn decode(arch: &str, bytes: &[u8], base: u64, offset: usize, limit: usize) -> Result<Value> {
    ensure!((1..=256).contains(&limit), "每頁可解碼 1 至 256 條指令");
    ensure!(offset < bytes.len(), "位移超出資料範圍");
    ensure!(
        base.checked_add((bytes.len() - 1) as u64).is_some(),
        "位址溢位"
    );
    let engine = Capstone::new();
    let mut cs = match arch {
        "x64" => engine.x86().mode(arch::x86::ArchMode::Mode64).build(),
        "x86" => engine.x86().mode(arch::x86::ArchMode::Mode32).build(),
        "arm64" => engine.arm64().mode(arch::arm64::ArchMode::Arm).build(),
        "arm" => engine.arm().mode(arch::arm::ArchMode::Arm).build(),
        "thumb" => engine.arm().mode(arch::arm::ArchMode::Thumb).build(),
        _ => bail!("不支援的指令集"),
    }?;
    cs.set_skipdata(true)?;
    let mut rows = Vec::new();
    let mut cursor = offset;
    let address = base + offset as u64;
    let instructions = cs.disasm_count(&bytes[offset..], address, limit)?;
    for ins in instructions.iter() {
        let raw = ins
            .bytes()
            .iter()
            .map(|b| format!("{b:02X}"))
            .collect::<Vec<_>>()
            .join(" ");
        rows.push(
            json!({"offset":cursor,"address":format!("0x{:X}",ins.address()),
            "bytes":raw,"mnemonic":ins.mnemonic(),"operands":ins.op_str(),"data":ins.id().0 == 0}),
        );
        cursor += ins.bytes().len();
    }
    // 固定長度架構的尾端可能不足一條指令，仍保留所有原始資料。
    while cursor < bytes.len() && rows.len() < limit {
        let b = bytes[cursor];
        rows.push(json!({"offset":cursor,"address":format!("0x{:X}",base + cursor as u64),
            "bytes":format!("{b:02X}"),"mnemonic":".byte","operands":format!("0x{b:02x}"),"data":true}));
        cursor += 1;
    }
    Ok(
        json!({"arch":arch,"size":bytes.len(),"offset":offset,"rows":rows,
        "next_offset":(cursor < bytes.len()).then_some(cursor)}),
    )
}

pub(crate) fn tool(input: &str) -> Result<Value> {
    ensure!(input.len() <= 256 * 1024, "輸入過長");
    let r: Request = serde_json::from_str(input)?;
    let hex: Vec<_> = r.hex.bytes().filter(|b| !b.is_ascii_whitespace()).collect();
    ensure!(
        !hex.is_empty() && hex.len() % 2 == 0 && hex.iter().all(u8::is_ascii_hexdigit),
        "請輸入完整的十六進位位元組"
    );
    let bytes = hex
        .chunks_exact(2)
        .map(|pair| u8::from_str_radix(std::str::from_utf8(pair).unwrap(), 16))
        .collect::<Result<Vec<_>, _>>()?;
    let base = r.address.trim();
    let base = if base.is_empty() {
        0
    } else {
        u64::from_str_radix(
            base.strip_prefix("0x")
                .or_else(|| base.strip_prefix("0X"))
                .unwrap_or(base),
            16,
        )?
    };
    decode(&r.arch, &bytes, base, r.offset, r.limit.unwrap_or(64))
}

fn file(path: &str, offset: usize) -> Result<Value> {
    let mut bytes = Vec::new();
    let f = std::fs::File::open(path)?;
    ensure!(f.metadata()?.is_file(), "請選擇一般檔案");
    f.take((MAX_FILE + 1) as u64).read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= MAX_FILE, "檔案上限為 64 MiB");
    let obj = object::File::parse(bytes.as_slice())?;
    ensure!(obj.is_little_endian(), "僅支援小端序");
    let arch = match obj.architecture() {
        object::Architecture::X86_64 => "x64",
        object::Architecture::I386 => "x86",
        object::Architecture::Aarch64 => "arm64",
        object::Architecture::Arm => "arm",
        _ => bail!("不支援的指令集"),
    };
    let section = obj
        .section_by_name(".text")
        .or_else(|| {
            obj.sections()
                .find(|s| s.kind() == SectionKind::Text && s.size() > 0)
        })
        .context("找不到程式碼區段")?;
    let mut report = decode(arch, section.data()?, section.address(), offset, 128)?;
    report["section"] = json!(section.name()?);
    report["format"] = json!(format!("{:?}", obj.format()));
    Ok(report)
}

pub fn cli(args: &[String]) -> Result<()> {
    let result = match args {
        [help] if help == "--help" => {
            println!(
                "agenticos --rea --file 檔案 [位元組位移]\nagenticos --rea '{{\"arch\":\"arm64\",\"hex\":\"00 04 00 11 c0 03 5f d6\",\"address\":\"0x1000\"}}'\n支援 x64、x86、arm64、arm、thumb。省略參數時從標準輸入讀取 JSON。"
            );
            return Ok(());
        }
        [flag, path] if flag == "--file" => file(path, 0)?,
        [flag, path, offset] if flag == "--file" => file(path, offset.parse()?)?,
        [raw] => tool(raw)?,
        [] => {
            let mut raw = String::new();
            io::stdin().take(256 * 1024 + 1).read_to_string(&mut raw)?;
            tool(&raw)?
        }
        _ => bail!("請參考 --rea --help"),
    };
    println!("{result}");
    Ok(())
}
