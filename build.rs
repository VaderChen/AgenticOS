//! 內建畫面更新清單以文字維護，編譯時合併重複的識別碼與摘要。
use std::{env, fs, path::PathBuf};

fn digest(text: &str) -> [u8; 32] {
    assert!(
        text.len() == 64
            && text
                .bytes()
                .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
    );
    std::array::from_fn(|i| u8::from_str_radix(&text[2 * i..2 * i + 2], 16).unwrap())
}

// Python 能直接執行壓縮封裝。一次性工作目錄不需展開全部模組或留下位元碼。
fn office_archive() -> std::io::Result<()> {
    use std::io::Write;
    let path = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("office.pyz");
    let mut archive = zip::ZipWriter::new(fs::File::create(path)?);
    let options = zip::write::SimpleFileOptions::default()
        .compression_method(zip::CompressionMethod::Deflated)
        .last_modified_time(zip::DateTime::default());
    archive.start_file("__main__.py", options)?;
    archive.write_all(b"from agentic_office_engine import main\nmain()\n")?;
    for (file, member) in [
        ("engine.py", "agentic_office_engine.py"),
        ("preserve.py", "office_preserve.py"),
        ("slide_append.py", "office_slide_append.py"),
        ("batch.py", "batch.py"),
    ] {
        let source = format!("linux/office/{file}");
        println!("cargo:rerun-if-changed={source}");
        archive.start_file(member, options)?;
        archive.write_all(&fs::read(source)?)?;
    }
    archive.finish()?;
    Ok(())
}

fn main() {
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("linux") {
        office_archive().expect("無法封裝 Office 引擎");
    }
    const PATH: &str = "apps/bundled-view-updates.tsv";
    println!("cargo:rerun-if-changed={PATH}");
    let source = fs::read_to_string(PATH).unwrap();
    let mut names = Vec::new();
    let mut hashes = Vec::new();
    let mut rows = Vec::new();
    for line in source
        .lines()
        .filter(|s| !s.is_empty() && !s.starts_with('#'))
    {
        let mut fields = line.split('\t');
        let name = fields.next().unwrap();
        let from = digest(fields.next().expect("缺少舊版摘要"));
        let to = digest(fields.next().expect("缺少新版摘要"));
        assert!(!name.is_empty() && fields.next().is_none());
        names.push(name);
        hashes.extend([from, to]);
        rows.push((name, from, to));
    }
    names.sort_unstable();
    names.dedup();
    hashes.sort_unstable();
    hashes.dedup();
    let index = |i: usize| u16::try_from(i).expect("內建更新索引超過 u16");
    let mut routes = rows
        .into_iter()
        .map(|(name, from, to)| {
            (
                index(names.binary_search(&name).unwrap()),
                index(hashes.binary_search(&from).unwrap()),
                index(hashes.binary_search(&to).unwrap()),
            )
        })
        .collect::<Vec<_>>();
    routes.sort_unstable();
    routes.dedup();
    let output = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("view_updates.rs");
    fs::write(output, format!(
        "static NAMES: &[&str] = &{names:?};\nstatic HASHES: &[[u8; 32]] = &{hashes:?};\nstatic ROUTES: &[(u16,u16,u16)] = &{routes:?};\n"
    )).unwrap();
}
