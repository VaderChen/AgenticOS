//! BusyBox 監督的程序可能在 exec 後更名。以啟動時登錄的身分核對長期服務。

use super::{Service, State};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use std::{
    collections::BTreeMap,
    ffi::CStr,
    fs::{self, File},
    io::Read,
    path::Path,
};

const INITTAB_BYTES: u64 = 64 * 1024;
const PROC_BYTES: u64 = 4096;
const REGISTRY_PROGRAM: &str = "/sbin/tablet-service";

fn bounded_read(file: File, limit: u64) -> Result<Vec<u8>> {
    let mut buffer = Vec::new();
    file.take(limit + 1).read_to_end(&mut buffer)?;
    ensure!(buffer.len() as u64 <= limit, "開機服務資料超過讀取上限");
    Ok(buffer)
}

fn busybox_executable(path: &Path) -> bool {
    path.file_name()
        .is_some_and(|name| name == "busybox" || name == "busybox.static")
}

fn init_cmdline(procfs: &Path) -> Option<Vec<u8>> {
    bounded_read(File::open(procfs.join("1/cmdline")).ok()?, PROC_BYTES).ok()
}

fn repeated_program(cmdline: &[u8]) -> bool {
    let mut args = cmdline.split(|byte| *byte == 0);
    args.next()
        .zip(args.next())
        .is_some_and(|(first, second)| !first.is_empty() && first == second)
}

pub(super) fn running(procfs: &Path, init: &Path) -> bool {
    let Some(cmdline) = init_cmdline(procfs) else {
        return false;
    };
    let mut args = cmdline.split(|b| *b == 0);
    let Some(first) = args.next().and_then(|name| std::str::from_utf8(name).ok()) else {
        return false;
    };
    if repeated_program(&cmdline) {
        args.next();
    }
    if !Path::new(first)
        .file_name()
        .is_some_and(|name| name == "init")
        && !(busybox_executable(Path::new(first)) && args.next() == Some(b"init"))
    {
        return false;
    }
    match fs::read_link(procfs.join("1/exe")) {
        Ok(path) => busybox_executable(&path),
        // 非管理員可能看不到 PID 1 的 exe。使用本機的 init 連結確認執行檔類型。
        Err(_) => fs::canonicalize(init).is_ok_and(|path| busybox_executable(&path)),
    }
}

#[derive(Clone, Copy)]
struct Identity {
    parent: u32,
    start: u64,
    state: u8,
}

impl Identity {
    fn read(dir: &File) -> Option<Self> {
        let stat = read_proc_file(dir, c"stat")?;
        let text = std::str::from_utf8(&stat).ok()?;
        let mut fields = text.rsplit_once(')')?.1.split_ascii_whitespace();
        let state = *fields.next()?.as_bytes().first()?;
        let parent = fields.next()?.parse().ok()?;
        let start = fields.nth(17)?.parse().ok()?;
        Some(Self {
            parent,
            start,
            state,
        })
    }

    fn supervised(self) -> bool {
        self.parent == 1 && !matches!(self.state, b'Z' | b'X' | b'x')
    }
}

fn read_proc_file(dir: &File, name: &CStr) -> Option<Vec<u8>> {
    let fd = openat(dir, name, OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty()).ok()?;
    bounded_read(File::from(fd), PROC_BYTES).ok()
}

fn process(procfs: &Path, pid: u32) -> Option<File> {
    File::open(procfs.join(pid.to_string())).ok()
}

fn service_key(name: &str) -> bool {
    name.len() <= 128
        && name
            .as_bytes()
            .first()
            .is_some_and(u8::is_ascii_alphanumeric)
        && name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"._-".contains(&byte))
}

struct Entry<'a> {
    name: String,
    action: &'a str,
    register: Option<&'a str>,
    args: Vec<&'a str>,
    direct: bool,
}

fn entries(text: &str) -> impl Iterator<Item = Entry<'_>> {
    text.lines().filter_map(|line| {
        let line = line.trim();
        if line.starts_with('#') {
            return None;
        }
        let mut fields = line.splitn(4, ':');
        let tty = fields.next()?.trim();
        let tty = tty.strip_prefix("/dev/").unwrap_or(tty);
        fields.next()?; // BusyBox 忽略 runlevels。
        let action = fields.next()?.trim();
        if !matches!(action, "sysinit" | "wait" | "once" | "respawn" | "askfirst") {
            return None;
        }
        let command = fields.next()?.trim();
        let mut args: Vec<_> = command.split_ascii_whitespace().collect();
        let program = args.first()?.trim_start_matches('-');
        let base = Path::new(program).file_name()?.to_str()?;
        if !service_key(base) {
            return None;
        }
        let register = if program == REGISTRY_PROGRAM && args.len() >= 3 && service_key(args[1]) {
            Some(args[1])
        } else {
            None
        };
        let direct = !command
            .bytes()
            .any(|byte| b"'\"<>|&;()$`\\*?[]~".contains(&byte));
        let name = match register {
            Some(name) => {
                args.drain(..2);
                name.into()
            }
            None if service_key(tty) => format!("{base}@{tty}"),
            None => base.into(),
        };
        Some(Entry {
            name,
            action,
            register,
            args,
            direct,
        })
    })
}

fn child_commands(procfs: &Path) -> BTreeMap<u32, Vec<u8>> {
    let list = File::open(procfs.join("1/task/1/children"))
        .ok()
        .and_then(|file| bounded_read(file, INITTAB_BYTES).ok());
    let mut children = BTreeMap::new();
    for pid in list
        .iter()
        .flat_map(|buf| buf.split(|byte| byte.is_ascii_whitespace()))
    {
        let Some(pid) = std::str::from_utf8(pid)
            .ok()
            .and_then(|s| s.parse::<u32>().ok())
        else {
            continue;
        };
        let Some(dir) = process(procfs, pid) else {
            continue;
        };
        if Identity::read(&dir).is_some_and(Identity::supervised)
            && let Some(command) = read_proc_file(&dir, c"cmdline")
        {
            children.insert(pid, command);
        }
    }
    children
}

fn matches_command(actual: &[u8], expected: &[&str], emulated: bool) -> bool {
    // 某些執行環境會在 argv 中重複程式名稱。只有 PID 1 同樣出現時才採用此形式。
    let skip = usize::from(emulated && repeated_program(actual));
    let actual: Vec<_> = actual
        .strip_suffix(b"\0")
        .unwrap_or(actual)
        .split(|byte| *byte == 0)
        .skip(skip)
        .collect();
    let argv = |args: &[&[u8]]| {
        args.iter()
            .copied()
            .eq(expected.iter().map(|arg| arg.as_bytes()))
    };
    argv(&actual)
        || (actual.first().is_some_and(|first| {
            matches!(
                *first,
                b"/bin/sh" | b"/bin/ash" | b"/bin/bash" | b"/bin/dash"
            )
        }) && argv(&actual[1..]))
}

fn registered_pid(root: &Path, key: &str, executable: &str) -> Option<(u32, u64)> {
    let file = File::open(root.join(key)).ok()?;
    let data = bounded_read(file, PROC_BYTES).ok()?;
    let mut fields = std::str::from_utf8(&data).ok()?.split_ascii_whitespace();
    let pid = fields.next()?.parse().ok().filter(|&p| p > 1)?;
    let start = fields.next()?.parse().ok()?;
    (fields.next() == Some(executable) && fields.next().is_none()).then_some((pid, start))
}

pub(super) fn snapshot(inittab: &Path, procfs: &Path, registry: &Path) -> Result<Vec<Service>> {
    let config = bounded_read(
        File::open(inittab).context("無法讀取 /etc/inittab")?,
        INITTAB_BYTES,
    )?;
    let config = std::str::from_utf8(&config).context("開機服務設定不是 UTF-8")?;
    let settings: Vec<_> = entries(config).collect();
    let mut claimed = std::collections::BTreeSet::new();
    let rows: Vec<_> = settings
        .iter()
        .map(|entry| {
            let mut service = Service::new(&entry.name);
            service.configuration = Some(vec![entry.action.into()]);
            service.detail = "not_observed".into();
            if let Some(key) = entry.register {
                if let Some((pid, start)) = registered_pid(registry, key, entry.args[0])
                    && let Some(current) = process(procfs, pid).as_ref().and_then(Identity::read)
                {
                    if current.start == start && current.supervised() {
                        if claimed.insert(pid) {
                            service.pid = Some(pid);
                        }
                    } else {
                        service.state = State::Stopped;
                        service.detail = "prior_process_ended".into();
                    }
                }
            }
            service
        })
        .collect();
    let mut legacy = settings
        .iter()
        .any(|e| e.register.is_none() && e.direct)
        .then(|| child_commands(procfs))
        .unwrap_or_default();
    legacy.retain(|pid, _| !claimed.contains(pid));
    let emulated =
        !legacy.is_empty() && init_cmdline(procfs).is_some_and(|cmd| repeated_program(&cmd));
    let mut services = BTreeMap::new();
    for (entry, mut service) in settings.into_iter().zip(rows) {
        if entry.register.is_none()
            && entry.direct
            && let Some((&pid, _)) = legacy
                .iter()
                .find(|(_, cmd)| matches_command(cmd, &entry.args, emulated))
        {
            service.pid = Some(pid);
            legacy.remove(&pid);
        }
        if let Some(pid) = service.pid {
            service.state = State::Running;
            service.detail = format!("PID {pid}");
        }
        let mut serial = 1;
        while services.contains_key(&service.name) {
            serial += 1;
            service.name = format!("{}.{}", entry.name, serial);
        }
        services.insert(service.name.clone(), service);
    }
    Ok(services.into_values().collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn recognizes_busybox_applet_and_exact_arguments_with_a_repeated_program_name() -> Result<()> {
        let root = tempfile::tempdir()?;
        fs::create_dir(root.path().join("1"))?;
        std::os::unix::fs::symlink("/bin/busybox", root.path().join("1/exe"))?;
        let cmdline = root.path().join("1/cmdline");
        fs::write(&cmdline, b"/bin/busybox\0/bin/busybox\0init\0")?;
        assert!(running(root.path(), Path::new("/sbin/init")));
        fs::write(&cmdline, b"/bin/busybox\0sleep\0")?;
        assert!(!running(root.path(), Path::new("/sbin/init")));
        let command = b"/bin/sleep\0/bin/sleep\x00719\0";
        assert!(matches_command(command, &["/bin/sleep", "719"], true));
        assert!(!matches_command(command, &["/bin/sleep", "719"], false));
        Ok(())
    }

    #[test]
    fn inventory_does_not_treat_shutdown_actions_or_shell_fragments_as_supervised_commands() {
        let p10 = include_str!("../../../linux/tablet/tablet.inittab");
        let jobs = entries(p10).collect::<Vec<_>>();
        assert_eq!(
            jobs.iter()
                .filter(|entry| entry.action == "respawn")
                .map(|entry| entry.register.unwrap())
                .collect::<Vec<_>>(),
            [
                "syslog",
                "agenticos-firewall",
                "tablet-session",
                "tablet-wifi",
                "agenticos-time",
                "tablet-bluetooth",
                "tablet-getty",
            ]
        );
        assert!(
            jobs.iter()
                .all(|entry| !matches!(entry.name.as_str(), "reboot" | "sync"))
        );
        let shell = entries("tty1::askfirst:/bin/sh -c 'printf value'")
            .next()
            .unwrap();
        assert_eq!(shell.name, "sh@tty1");
        assert!(!shell.direct);
    }

    #[test]
    fn checks_start_time_and_reuses_a_live_pid_at_most_once() -> Result<()> {
        let root = tempfile::tempdir()?;
        let proc = root.path().join("proc");
        let registry = root.path().join("run");
        fs::create_dir_all(proc.join("1/task/1"))?;
        fs::create_dir_all(&registry)?;
        for (pid, parent, start, cmd) in [
            (11, 1, 902, b"/bin/worker\0".as_slice()),
            (9, 1, 120, b"/bin/sh\0/sbin/legacy\0".as_slice()),
            (15, 3, 207, b"/bin/runner\0".as_slice()),
        ] {
            let dir = proc.join(pid.to_string());
            fs::create_dir(&dir)?;
            fs::write(
                dir.join("stat"),
                format!(
                    "{pid} (name) with ) S {parent} {}{start}\n",
                    "0 ".repeat(17)
                ),
            )?;
            fs::write(dir.join("cmdline"), cmd)?;
        }
        fs::write(proc.join("1/task/1/children"), "9 11 15 ")?;
        fs::write(registry.join("worker"), "11 902 /sbin/launcher\n")?;
        fs::write(registry.join("expired"), "11 901 /sbin/launcher\n")?;
        fs::write(registry.join("other-parent"), "15 207 /sbin/launcher\n")?;
        let inittab = root.path().join("inittab");
        fs::write(
            &inittab,
            "::respawn:/sbin/tablet-service worker /sbin/launcher\n::respawn:/sbin/tablet-service expired /sbin/launcher\n::respawn:/sbin/tablet-service other-parent /sbin/launcher\n::respawn:/sbin/legacy\n::respawn:/sbin/legacy\n::sysinit:/sbin/old\n",
        )?;
        let data = snapshot(&inittab, &proc, &registry)?;
        let row = |name| data.iter().find(|s| s.name == name).unwrap();
        assert_eq!(row("worker").pid, Some(11));
        assert_eq!(row("legacy").pid, Some(9));
        assert_eq!(row("legacy.2").state, State::Unknown);
        assert_eq!(row("expired").state, State::Stopped);
        assert_eq!(row("other-parent").pid, None);
        assert_eq!(row("old").state, State::Unknown);
        Ok(())
    }
}
