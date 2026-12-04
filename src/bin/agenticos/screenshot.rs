use anyhow::{Context, Result, ensure};
use std::{
    env, fs,
    io::{self, Read, Write},
    os::unix::{ffi::OsStrExt, fs::DirBuilderExt},
    path::{Path, PathBuf},
};

fn private_directory(path: &Path) -> Result<()> {
    match fs::DirBuilder::new().mode(0o700).create(path) {
        Ok(()) => (),
        Err(err) if err.kind() == io::ErrorKind::AlreadyExists => {
            ensure!(fs::symlink_metadata(path)?.is_dir(), "擷取目錄無法使用");
        }
        Err(err) => return Err(err.into()),
    }
    Ok(())
}

pub fn encode(mut args: impl Iterator<Item = String>) -> Result<()> {
    let width: u32 = args.next().context("缺少圖片寬度")?.parse()?;
    let height: u32 = args.next().context("缺少圖片高度")?.parse()?;
    let pixels = u64::from(width) * u64::from(height);
    ensure!(
        pixels > 0 && pixels <= 4096 * 4096 && args.next().is_none(),
        "圖片尺寸無效"
    );

    let pictures = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?).join("Pictures");
    private_directory(&pictures)?;
    let folder = pictures.join("Screenshots");
    private_directory(&folder)?;

    let mut staged = tempfile::Builder::new()
        .prefix(".screenshot-")
        .tempfile_in(&folder)?;
    let mut encoder = png::Encoder::new(staged.as_file_mut(), width, height);
    encoder.set_color(png::ColorType::Rgb);
    encoder.set_depth(png::BitDepth::Eight);
    encoder.set_compression(png::Compression::Fast);
    let mut png = encoder.write_header()?;
    let mut rows = png.stream_writer()?;
    let mut input = io::stdin().lock();
    let expected = pixels * 3;
    ensure!(
        io::copy(&mut (&mut input).take(expected), &mut rows)? == expected,
        "畫面資料不完整"
    );
    ensure!(input.read(&mut [0])? == 0, "畫面資料長度不符");
    rows.finish()?;
    png.finish()?;
    staged.as_file().sync_all()?;

    let stamp = chrono::Local::now().format("%Y-%m-%d_%H-%M-%S-%3f");
    let path = folder.join(format!("Screenshot_{stamp}.png"));
    staged.persist_noclobber(&path)?;
    io::stdout().lock().write_all(path.as_os_str().as_bytes())?;
    Ok(())
}
