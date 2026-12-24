//! 每卷均可獨立還原。固定使用儲存模式，避免以未知壓縮率預測容量。
use super::*;
use std::os::unix::fs::{DirBuilderExt, PermissionsExt};

struct Source<'a> {
    name: &'a str,
    stamp: String,
    bytes: u64,
}

fn write_volume(
    path: &Path,
    dir: &OwnedFd,
    entries: &[Source<'_>],
    group: &[usize],
    capacity: u64,
) -> io::Result<()> {
    let mut writer = ZipWriter::new(File::create_new(path)?);
    for &i in group {
        let source = &entries[i];
        let file = open_archive(dir, OsStr::new(source.name))?;
        let meta = file.metadata()?;
        if revision(&file)? != source.stamp {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        let mut options = SimpleFileOptions::default()
            .compression_method(CompressionMethod::Stored)
            .unix_permissions(meta.mode() & 0o777)
            .large_file(source.bytes >= u32::MAX as u64);
        if let Some(time) = zip_time(meta.mtime()) {
            options = options.last_modified_time(time);
        }
        writer.start_file(source.name, options).map_err(zip_error)?;
        let bytes = io::copy(&mut file.take(source.bytes), &mut writer)?;
        if bytes != source.bytes {
            return Err(ErrorKind::UnexpectedEof.into());
        }
    }
    let output = writer.finish().map_err(zip_error)?;
    output.sync_all()?;
    if output.metadata()?.len() > capacity {
        return Err(ErrorKind::FileTooLarge.into());
    }
    drop(output);
    // 逐項讀到 EOF，檢查 ZIP 索引、長度與 CRC32。
    let mut archive = zip_reader(File::open(path)?)?;
    if archive.len() != group.len() {
        return Err(ErrorKind::InvalidData.into());
    }
    for (slot, &i) in group.iter().enumerate() {
        let mut item = archive.by_index(slot).map_err(zip_error)?;
        if item.name() != entries[i].name
            || io::copy(&mut item, &mut io::sink())? != entries[i].bytes
        {
            return Err(ErrorKind::InvalidData.into());
        }
    }
    Ok(())
}

pub(in super::super) fn pack_volumes(
    paths: &[OsString],
    capacity: u64,
    preview: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let (dir, names) = sources(paths)?;
    let mut entries = Vec::with_capacity(names.len());
    let mut sizes = Vec::with_capacity(names.len());
    // 一般 ZIP 尾端 22 B，每項標頭 30 + 46 B 並各含一次名稱。
    // 大卷另保留 ZIP64 尾端與每項兩份額外欄位（含偏移量）。
    let large = capacity >= u32::MAX as u64;
    let usable = capacity
        .checked_sub(if large { 98 } else { 22 })
        .ok_or(ErrorKind::InvalidInput)?;
    for name in names {
        let file = open_archive(&dir, name)?;
        let name = name
            .to_str()
            .filter(|s| portable(s.as_bytes()))
            .ok_or(ErrorKind::Unsupported)?;
        let bytes = file.metadata()?.len();
        let overhead = 76 + 2 * name.len() as u64 + if large { 56 } else { 0 };
        sizes.push(bytes.checked_add(overhead).ok_or(ErrorKind::FileTooLarge)?);
        entries.push(Source {
            name,
            bytes,
            stamp: revision(&file)?,
        });
    }
    let (groups, oversized) = agenticos::calc::batch_plan::partition(&sizes, usable, true);
    if preview {
        let volumes: Vec<_> = groups
            .iter()
            .enumerate()
            .map(|(i, (free, indices))| {
                serde_json::json!({"name":format!("Volume-{:03}.zip",i+1),"indices":indices,
                "bytes_upper_bound":capacity-free})
            })
            .collect();
        let report = serde_json::json!({"complete":oversized.is_empty(),"oversized":oversized,
            "capacity_bytes":capacity,"volumes":volumes,"count":volumes.len()});
        serde_json::to_writer(&mut *out, &report).map_err(io::Error::other)?;
        return writeln!(out);
    }
    if let Some(&index) = oversized.first() {
        return Err(io::Error::new(
            ErrorKind::FileTooLarge,
            format!("第 {} 項加上 ZIP 標頭超出單卷上限", index + 1),
        ));
    }
    let stage = tempfile::Builder::new()
        .prefix(".agenticos-volumes-")
        .permissions(std::fs::Permissions::from_mode(0o700))
        .tempdir_in(fd_path(&dir))?;
    let stage_fd = open_dir(stage.path())?;
    let root = stage.path().join("set");
    std::fs::DirBuilder::new().mode(0o700).create(&root)?;
    let mut parts = Vec::with_capacity(groups.len());
    for (i, (_, group)) in groups.iter().enumerate() {
        let part = format!("Volume-{:03}.zip", i + 1);
        write_volume(&root.join(&part), &dir, &entries, group, capacity)?;
        parts.push(part);
    }
    agenticos::files::checksum_manifest::create(
        &root,
        &parts,
        Some(OsStr::new("SHA256SUMS")),
        |_| Ok(()),
    )?;
    for source in entries {
        let name = OsStr::new(source.name);
        if revision(&open_archive(&dir, name)?)? != source.stamp {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
    }
    let (_, name) = publish(
        &stage_fd,
        OsStr::new("set"),
        &dir,
        OsStr::new("Backup"),
        OsStr::new(""),
    )?;
    out.write_all(
        Path::new(&paths[0])
            .with_file_name(name)
            .as_os_str()
            .as_bytes(),
    )?;
    out.write_all(b"\n")
}
