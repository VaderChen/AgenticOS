#[path = "../tests/support/mod.rs"]
mod support;
use anyhow::{Context, Result};
use std::{env, fs::OpenOptions, io::Write, path::PathBuf};
fn main() -> Result<()> {
    let root = PathBuf::from(env::args_os().nth(1).context("需指定測試目錄")?);
    for (name, marker, size) in [
        ("base.img", 1, 1 << 20),
        ("one.img", 2, 8192),
        ("two.img", 3, 16384),
    ] {
        OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(root.join(name))?
            .write_all(&support::image(marker, size))?;
    }
    Ok(())
}
