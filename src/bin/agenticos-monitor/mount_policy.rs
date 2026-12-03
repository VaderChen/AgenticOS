//! 依開啟的路徑識別目前命名空間中實際生效的掛載。
use anyhow::{Context, Result, bail, ensure};
use rustix::fs::{Mode, OFlags, StatVfsMountFlags, fstatvfs, open};
use serde::Serialize;
use std::{
    fs::File,
    io::{BufRead, BufReader},
    os::fd::AsFd,
    path::Path,
};

#[derive(Debug, Default, Serialize)]
struct MountPolicy {
    mount_id: u64,
    mountinfo_visible: bool,
    mount_point: Option<String>,
    filesystem_type: Option<String>,
    mount_read_only: Option<bool>,
    superblock_read_only: Option<bool>,
    effective_read_only: bool,
    propagation: Option<&'static str>,
    peer_group: Option<u64>,
    master_group: Option<u64>,
    propagate_from: Option<u64>,
}

fn read_only(options: &str) -> Result<bool> {
    for option in options.split(',') {
        match option {
            "ro" => return Ok(true),
            "rw" => return Ok(false),
            _ => (),
        }
    }
    bail!("mountinfo 缺少 ro/rw 選項")
}

fn lookup(mut mounts: impl BufRead, mount_id: u64) -> Result<Option<MountPolicy>> {
    let id = mount_id.to_string();
    let mut line = Vec::new();
    loop {
        line.clear();
        if mounts.read_until(b'\n', &mut line)? == 0 {
            return Ok(None);
        }
        let row_id = line.split(|b| *b == b' ').next().unwrap_or_default();
        ensure!(
            !row_id.is_empty() && row_id.iter().all(u8::is_ascii_digit),
            "mountinfo 掛載 ID 無效"
        );
        if row_id != id.as_bytes() {
            continue;
        }
        let row = String::from_utf8_lossy(&line);
        let mut fields = row.split_ascii_whitespace();
        let path = fields.nth(4).context("mountinfo 缺少掛載點")?;
        let mount_read_only = read_only(fields.next().context("mountinfo 缺少掛載選項")?)?;
        let (mut peer_group, mut master_group, mut propagate_from) = (None, None, None);
        let mut unbindable = false;
        loop {
            let field = fields.next().context("mountinfo 缺少分隔符號")?;
            if field == "-" {
                break;
            }
            if field == "unbindable" {
                unbindable = true;
                continue;
            }
            if let Some((tag, value)) = field.split_once(':') {
                let out = match tag {
                    "shared" => &mut peer_group,
                    "master" => &mut master_group,
                    "propagate_from" => &mut propagate_from,
                    _ => continue,
                };
                *out = Some(value.parse().context("mountinfo 傳播群組 ID 無效")?);
            }
        }
        let filesystem_type = fields
            .next()
            .context("mountinfo 缺少檔案系統類型")?
            .to_owned();
        let superblock_read_only = read_only(fields.nth(1).context("mountinfo 缺少超級區塊選項")?)?;
        let propagation = match (unbindable, peer_group.is_some(), master_group.is_some()) {
            (true, _, _) => "unbindable",
            (_, true, true) => "shared+slave",
            (_, true, false) => "shared",
            (_, false, true) => "slave",
            _ => "private",
        };
        let raw_path = super::system_io::unescape(path.as_bytes());
        return Ok(Some(MountPolicy {
            mount_id,
            mountinfo_visible: true,
            mount_point: Some(String::from_utf8_lossy(&raw_path).into_owned()),
            filesystem_type: Some(filesystem_type),
            mount_read_only: Some(mount_read_only),
            superblock_read_only: Some(superblock_read_only),
            effective_read_only: mount_read_only || superblock_read_only,
            propagation: Some(propagation),
            peer_group,
            master_group,
            propagate_from,
        }));
    }
}

fn policy_for_fd(fd: impl AsFd, mount_id: u64, mounts: impl BufRead) -> Result<MountPolicy> {
    if let Some(policy) = lookup(mounts, mount_id)? {
        return Ok(policy);
    }
    // chroot 根目錄可能位於掛載點之下，核心會隱藏該項。FD 仍指向正確的掛載。
    let stats = fstatvfs(fd)
        .map_err(|error| anyhow::anyhow!("無法從路徑描述元讀取檔案系統狀態（{error}）"))?;
    Ok(MountPolicy {
        mount_id,
        effective_read_only: stats.f_flag.contains(StatVfsMountFlags::RDONLY),
        ..MountPolicy::default()
    })
}

fn for_path(path: &Path) -> Result<MountPolicy> {
    // O_PATH 不開啟裝置或等待 FIFO 的寫入端。保留 FD 到查表結束以防掛載 ID 被回收。
    let fd = open(path, OFlags::PATH | OFlags::CLOEXEC, Mode::empty())
        .map_err(|error| anyhow::anyhow!("無法解析路徑 {path:?}（{error}）"))?;
    let id = super::system_io::fd_mount_id(&fd)?.context("核心 fdinfo 未提供 mnt_id")?;
    policy_for_fd(&fd, id, BufReader::new(File::open("/proc/self/mountinfo")?))
}

pub(super) fn print(path: &Path, json: bool) -> Result<()> {
    let p = for_path(path)?;
    if json {
        println!("{}", serde_json::to_string(&p)?);
    } else {
        let mode = |ro| match ro {
            Some(true) => "唯讀",
            Some(false) => "讀寫",
            None => "未知",
        };
        if !p.mountinfo_visible {
            println!("目前的掛載表未列出此掛載；生效模式取自開啟的路徑描述元。");
        }
        println!(
            "掛載點\t{}\n掛載 ID\t{}\n檔案系統\t{}",
            super::clean(p.mount_point.as_deref().unwrap_or("未知")),
            p.mount_id,
            p.filesystem_type.as_deref().unwrap_or("未知")
        );
        println!(
            "掛載模式\t{}\n超級區塊模式\t{}\n生效模式\t{}\n掛載傳播\t{}",
            mode(p.mount_read_only),
            mode(p.superblock_read_only),
            mode(Some(p.effective_read_only)),
            p.propagation.unwrap_or("未知")
        );
        for (label, id) in [
            ("共享群組", p.peer_group),
            ("上游群組", p.master_group),
            ("傳播來源", p.propagate_from),
        ] {
            if let Some(id) = id {
                println!("{label}\t{id}");
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mount_policy_distinguishes_mount_and_superblock() -> Result<()> {
        for (options, super_opts, fields, propagation) in [
            (
                "ro",
                "rw,errors=remount-ro",
                "shared:2 master:3 propagate_from:4 future:99",
                "shared+slave",
            ),
            ("rw,nosuid", "ro", "shared:2", "shared"),
            ("rw", "rw", "master:3", "slave"),
            ("rw", "rw", "unbindable", "unbindable"),
            ("rw", "rw", "", "private"),
        ] {
            let line =
                format!("42 1 8:1 /x /mnt\\040A {options} {fields} - ext4 /dev/x {super_opts}\n");
            let buffer = format!("142 1 1:2 / /unrelated ro - proc proc ro\n{line}");
            let p = lookup(buffer.as_bytes(), 42)?.context("應找到掛載")?;
            assert!(p.mountinfo_visible);
            assert_eq!(
                (p.mount_point.as_deref(), p.propagation),
                (Some("/mnt A"), Some(propagation))
            );
            assert_eq!(p.mount_read_only, Some(options == "ro"));
            assert_eq!(p.superblock_read_only, Some(super_opts == "ro"));
            assert_eq!(p.effective_read_only, options == "ro" || super_opts == "ro");
            assert_eq!(p.peer_group, fields.contains("shared:").then_some(2));
            assert_eq!(p.master_group, fields.contains("master:").then_some(3));
            assert_eq!(
                p.propagate_from,
                fields.contains("propagate_from:").then_some(4)
            );
        }
        for row in [
            "bad mount id\n",
            "42 1 8:1 / /mnt rw\n",
            "42 1 8:1 / /mnt rw - ext4\n",
            "42 1 8:1 / /mnt rw shared:nil - ext4 /dev/x rw\n",
            "42 1 8:1 / /mnt rw - ext4 /dev/x errors=remount-ro\n",
        ] {
            assert!(lookup(row.as_bytes(), 42).is_err());
        }
        Ok(())
    }

    #[test]
    fn hidden_mount_uses_fd_without_guessing_details() -> Result<()> {
        use std::io::{BufReader, Error, ErrorKind, Read};
        struct Denied;
        impl Read for Denied {
            fn read(&mut self, _: &mut [u8]) -> std::io::Result<usize> {
                Err(Error::from(ErrorKind::PermissionDenied))
            }
        }
        for path in ["/", "/tmp"] {
            let fd = open(path, OFlags::PATH | OFlags::CLOEXEC, Mode::empty())?;
            let reference = rustix::fs::statvfs(path)?
                .f_flag
                .contains(StatVfsMountFlags::RDONLY);
            for table in ["", "21 18 0:3 / /proc rw - proc proc rw\n"] {
                let p = policy_for_fd(&fd, 18, table.as_bytes())?;
                assert_eq!(p.mount_id, 18);
                assert!(!p.mountinfo_visible);
                assert_eq!(p.effective_read_only, reference);
                assert!(
                    p.mount_point.is_none()
                        && p.filesystem_type.is_none()
                        && p.mount_read_only.is_none()
                        && p.superblock_read_only.is_none()
                        && p.propagation.is_none()
                        && p.peer_group.is_none()
                        && p.master_group.is_none()
                        && p.propagate_from.is_none()
                );
            }
            assert!(policy_for_fd(&fd, 18, b"18 1 0:1 / / malformed\n".as_slice()).is_err());
            let err = policy_for_fd(&fd, 18, BufReader::new(Denied)).unwrap_err();
            assert_eq!(
                err.downcast_ref::<Error>().unwrap().kind(),
                ErrorKind::PermissionDenied
            );
        }
        Ok(())
    }
}
