use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

mod busybox_init;
pub mod dependencies;
#[cfg(any(target_os = "linux", test))]
pub mod scheduled;

#[derive(Clone, Copy, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Manager {
    OpenRc,
    Systemd,
    Busybox,
}

impl Manager {
    pub fn detect() -> Option<Self> {
        if !cfg!(target_os = "linux") {
            return None;
        }
        if Path::new("/run/openrc").is_dir() {
            Some(Self::OpenRc)
        } else if Path::new("/run/systemd/system").is_dir() {
            Some(Self::Systemd)
        } else if Self::busybox_running() {
            Some(Self::Busybox)
        } else {
            None
        }
    }

    pub fn busybox_running() -> bool {
        cfg!(target_os = "linux")
            && busybox_init::running(Path::new("/proc"), Path::new("/sbin/init"))
    }

    pub fn command(self) -> Option<&'static str> {
        match self {
            Self::OpenRc => Some("rc-status"),
            Self::Systemd => Some("systemctl"),
            Self::Busybox => None,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::OpenRc => "OpenRC",
            Self::Systemd => "systemd",
            Self::Busybox => "BusyBox init",
        }
    }
}

pub const SYSTEMD_ACTIVE: &[&str] = &[
    "--no-pager",
    "--no-legend",
    "--plain",
    "--full",
    "--type=service",
    "--all",
    "list-units",
];
const SYSTEMD_CONFIGURED: &[&str] = &[
    "--no-pager",
    "--no-legend",
    "--full",
    "--type=service",
    "list-unit-files",
];

#[derive(Clone, Copy, PartialEq, Eq, Debug, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum State {
    Running,
    Stopped,
    Failed,
    Changing,
    Unknown,
}

impl State {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Running => "running",
            Self::Stopped => "stopped",
            Self::Failed => "failed",
            Self::Changing => "changing",
            Self::Unknown => "unknown",
        }
    }
}

#[derive(Serialize)]
pub struct Service {
    pub name: String,
    pub state: State,
    pub detail: String,
    /// OpenRC 執行層級、systemd 單元檔設定或 BusyBox init 的啟動方式。
    pub configuration: Option<Vec<String>>,
    /// OpenRC 的 default 登錄狀態，或可由 systemd 切換的持久啟動設定。
    #[serde(skip_serializing_if = "Option::is_none")]
    pub startup_enabled: Option<bool>,
    pub description: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub pid: Option<u32>,
}

pub fn view_id(name: &str) -> String {
    use sha2::{Digest, Sha256};
    let digest = format!("{:x}", Sha256::digest(name.as_bytes()));
    digest[..24].to_owned()
}

pub fn service_for_id(manager: Manager, id: &str) -> Result<Service> {
    ensure!(
        id.len() == 24 && id.bytes().all(|b| b.is_ascii_hexdigit()),
        "服務識別碼無效"
    );
    snapshot(manager)?
        .into_iter()
        .find(|s| view_id(&s.name) == id)
        .context("這項服務已從清單移除")
}

impl Service {
    fn new(name: &str) -> Self {
        Self {
            name: name.into(),
            state: State::Unknown,
            detail: String::new(),
            configuration: None,
            startup_enabled: None,
            description: String::new(),
            pid: None,
        }
    }

    fn startup_state(&self, manager: Manager) -> Option<bool> {
        if !controllable(manager, &self.name) {
            return None;
        }
        let configuration = self.configuration.as_deref()?;
        match manager {
            Manager::OpenRc => Some(configuration.iter().any(|level| level == "default")),
            Manager::Systemd => match configuration {
                [state] if state == "enabled" => Some(true),
                [state] if state == "disabled" => Some(false),
                _ => None,
            },
            Manager::Busybox => None,
        }
    }
}

fn manager_command(binary: &str) -> Result<Command> {
    let dirs = ["/usr/sbin", "/usr/bin", "/sbin", "/bin"];
    let executable = dirs
        .iter()
        .map(|dir| Path::new(dir).join(binary))
        .find(|file| file.is_file())
        .with_context(|| format!("找不到 {binary}"))?;
    let mut command = Command::new(executable);
    command
        .env_clear()
        .env("PATH", dirs.join(":"))
        .env("LC_ALL", "C");
    Ok(command)
}

fn command(manager: Manager, args: &[&str], deadline: Instant) -> Result<String> {
    let binary = manager.command().context("服務管理器沒有外部查詢指令")?;
    let mut cmd = manager_command(binary)?;
    cmd.args(args);
    let (status, bytes) =
        crate::process::bounded_output(&mut cmd, b"", None, 512 * 1024, Some(deadline))?;
    ensure!(status.success(), "{} 查詢失敗（結束碼 {}）", binary, status);
    String::from_utf8(bytes).context("服務管理器回傳非 UTF-8 文字")
}

pub fn controllable(manager: Manager, name: &str) -> bool {
    valid_name(name)
        && !matches!(name, "." | "..")
        && !name.starts_with('-')
        && name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.:@-\\".contains(&c))
        && match manager {
            Manager::OpenRc => !name.contains('\\'),
            Manager::Systemd => name.ends_with(".service") && !name.ends_with("@.service"),
            Manager::Busybox => false,
        }
}

#[cfg(any(target_os = "linux", test))]
fn control_command<'a>(
    manager: Manager,
    action: &'a str,
    name: &'a str,
) -> Option<(&'static str, Vec<&'a str>)> {
    match (manager, action) {
        (Manager::OpenRc, "enable") => Some(("rc-update", vec!["add", name, "default"])),
        (Manager::OpenRc, "disable") => Some(("rc-update", vec!["del", name, "default"])),
        (Manager::OpenRc, _) => Some(("rc-service", vec!["--", name, action])),
        (Manager::Systemd, _) => Some((
            "systemctl",
            vec!["--no-pager", "--no-ask-password", action, "--", name],
        )),
        (Manager::Busybox, _) => None,
    }
}

/// 執行單一服務的原生命令。桌面以清單識別碼查回完整名稱。
#[cfg(target_os = "linux")]
pub fn control(action: &str, target: &str, by_id: bool) -> Result<()> {
    use std::process::Stdio;

    ensure!(unsafe { libc::geteuid() } == 0, "服務管理需要 root 權限");
    let startup = match action {
        "enable" => Some(true),
        "disable" => Some(false),
        "start" | "stop" | "restart" => None,
        _ => anyhow::bail!("未知的服務操作"),
    };
    let manager = Manager::detect().context("未偵測到支援的系統服務管理器")?;
    ensure!(
        !matches!(manager, Manager::Busybox),
        "BusyBox init 僅提供服務狀態查詢"
    );
    if !by_id {
        ensure!(controllable(manager, target), "請指定單一、完整的服務名稱");
    }
    let service = if by_id {
        Some(service_for_id(manager, target)?)
    } else if startup.is_some() {
        Some(
            snapshot(manager)?
                .into_iter()
                .find(|service| service.name == target)
                .context("找不到指定的服務")?,
        )
    } else {
        None
    };
    let name = service
        .as_ref()
        .map_or(target, |service| service.name.as_str());
    ensure!(controllable(manager, name), "請指定單一、完整的服務名稱");
    if let Some(desired) = startup {
        let current = service
            .as_ref()
            .and_then(|service| service.startup_enabled)
            .context("這項服務的開機啟動設定無法切換")?;
        if current == desired {
            return Ok(());
        }
    }
    let (binary, args) =
        control_command(manager, action, name).context("服務管理器未提供此操作")?;
    let mut command = manager_command(binary)?;
    command.args(args);
    // 服務管理器自行等待作業完成，服務程序不會繼承桌面的輸出管線。
    command.stdin(Stdio::null()).stdout(Stdio::null());
    if by_id {
        command.stderr(Stdio::null());
    }
    let status = command
        .status()
        .with_context(|| format!("無法執行 {binary}"))?;
    ensure!(status.success(), "{binary} 回報服務操作失敗（{status}）");
    Ok(())
}

fn valid_name(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= 255
        && !name.contains('/')
        && !name.chars().any(|c| c.is_control() || c.is_whitespace())
}

fn openrc_rows(text: &str) -> impl Iterator<Item = (&str, &str)> {
    text.lines().filter_map(|line| {
        let (name, status) = line.split_once('=')?;
        valid_name(name.trim()).then_some((name.trim(), status.trim()))
    })
}

fn openrc_services(states: &str, levels: Option<&str>) -> Vec<Service> {
    let mut services = BTreeMap::new();
    for (name, detail) in openrc_rows(states) {
        let mut service = Service::new(name);
        service.detail = detail.into();
        service.state = match detail.split_ascii_whitespace().next() {
            Some("started") => State::Running,
            Some("stopped" | "inactive") => State::Stopped,
            Some("crashed" | "failed" | "unsupervised") => State::Failed,
            Some("starting" | "stopping" | "scheduled") => State::Changing,
            _ => State::Unknown,
        };
        service.configuration = levels.map(|_| Vec::new());
        services.insert(name, service);
    }
    if let Some(levels) = levels {
        let mut level = None;
        for line in levels.lines().map(str::trim) {
            if let Some(section) = line.strip_prefix('[').and_then(|s| s.strip_suffix(']')) {
                // Dynamic / Stacked 由 OpenRC 額外列出。這裡保留直接登錄的層級。
                level = valid_name(section).then_some(section);
            } else if let Some(level) = level
                && let Some((name, _)) = openrc_rows(line).next()
                && let Some(config) = services
                    .get_mut(name)
                    .and_then(|s| s.configuration.as_mut())
                && !config.iter().any(|known| known == level)
            {
                config.push(level.into());
            }
        }
    }
    services.into_values().collect()
}

fn systemd_services(loaded: &str, configuration: Option<&str>) -> Vec<Service> {
    let mut services = BTreeMap::new();
    for line in loaded.lines() {
        let mut columns = line.split_ascii_whitespace();
        let (Some(name), Some(load), Some(active), Some(sub)) = (
            columns.next(),
            columns.next(),
            columns.next(),
            columns.next(),
        ) else {
            continue;
        };
        if !valid_name(name) || !name.ends_with(".service") {
            continue;
        }
        let mut service = Service::new(name);
        service.state = match active {
            "active" => State::Running,
            "inactive" => State::Stopped,
            "failed" => State::Failed,
            "activating" | "deactivating" | "reloading" | "refreshing" | "maintenance" => {
                State::Changing
            }
            _ => State::Unknown,
        };
        service.detail = format!("{load} / {active} / {sub}");
        service.description = columns.collect::<Vec<_>>().join(" ");
        services.insert(name, service);
    }
    if let Some(configuration) = configuration {
        for line in configuration.lines() {
            let mut columns = line.split_ascii_whitespace();
            let (Some(name), Some(state)) = (columns.next(), columns.next()) else {
                continue;
            };
            if !valid_name(name) || !name.ends_with(".service") {
                continue;
            }
            services
                .entry(name)
                .or_insert_with(|| Service::new(name))
                .configuration = Some(vec![state.into()]);
        }
    }
    services.into_values().collect()
}

pub fn snapshot(manager: Manager) -> Result<Vec<Service>> {
    let deadline = Instant::now() + Duration::from_secs(8);
    let mut rows = match manager {
        Manager::OpenRc => {
            let states = command(
                manager,
                &["--nocolor", "--format", "ini", "--servicelist"],
                deadline,
            )?;
            let levels = command(
                manager,
                &["--nocolor", "--format", "ini", "--all"],
                deadline,
            )
            .ok();
            openrc_services(&states, levels.as_deref())
        }
        Manager::Systemd => {
            let loaded = command(manager, SYSTEMD_ACTIVE, deadline)?;
            let configured = command(manager, SYSTEMD_CONFIGURED, deadline).ok();
            systemd_services(&loaded, configured.as_deref())
        }
        Manager::Busybox => busybox_init::snapshot(
            Path::new("/etc/inittab"),
            Path::new("/proc"),
            Path::new("/run/agenticos-init"),
        )?,
    };
    for service in &mut rows {
        service.startup_enabled = service.startup_state(manager);
    }
    Ok(rows)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn control_accepts_one_service_and_never_a_manager_pattern() {
        assert!(controllable(Manager::OpenRc, "net.eth0"));
        assert!(controllable(Manager::Systemd, "worker@profile.service"));
        assert!(controllable(Manager::Systemd, "worker@foo\\x2dbar.service"));
        for invalid in [
            "-a.service",
            "*.service",
            "a?.service",
            "[a].service",
            "a b.service",
            "/tmp/a.service",
            "worker@.service",
            "other.target",
        ] {
            assert!(!controllable(Manager::Systemd, invalid), "{invalid}");
        }
        assert!(!controllable(Manager::Busybox, "agenticos"));
        assert!(!controllable(Manager::OpenRc, ".."));
    }

    #[test]
    fn openrc_lists_stopped_services_and_excludes_dynamic_groups_from_boot_configuration() {
        let states = "foo = stopped\nsshd = started 01:02:03 (1)\nnet = crashed\n";
        let levels = "[default]\nsshd = started\n[boot]\nfoo = stopped\nsshd = started\n[Dynamic manual]\nnet = crashed\n";
        let list = openrc_services(states, Some(levels));
        assert_eq!(list[0].name, "foo");
        assert_eq!(list[0].state, State::Stopped);
        assert_eq!(list[0].startup_state(Manager::OpenRc), Some(false));
        assert_eq!(list[1].state, State::Failed);
        assert!(list[1].configuration.as_ref().unwrap().is_empty());
        assert_eq!(list[2].state, State::Running);
        assert_eq!(list[2].startup_state(Manager::OpenRc), Some(true));
        assert_eq!(
            list[2].configuration.as_ref().unwrap(),
            &["default", "boot"]
        );
        let without_levels = openrc_services(states, None);
        assert_eq!(without_levels[0].startup_state(Manager::OpenRc), None);
    }

    #[test]
    fn systemd_distinguishes_an_installed_unit_from_a_loaded_runtime_state() {
        let loaded = "sshd.service loaded active running Secure Shell\nman-db.service loaded inactive dead Manual index\n";
        let configured = "sshd.service enabled enabled\n.other\njob@.service disabled enabled\n";
        let list = systemd_services(loaded, Some(configured));
        assert_eq!(list[0].name, "job@.service");
        assert_eq!(list[0].state, State::Unknown);
        assert_eq!(list[0].startup_state(Manager::Systemd), None);
        assert_eq!(list[1].state, State::Stopped);
        assert_eq!(list[2].state, State::Running);
        assert_eq!(list[2].description, "Secure Shell");
        assert_eq!(list[2].configuration.as_ref().unwrap(), &["enabled"]);
        assert_eq!(list[2].startup_state(Manager::Systemd), Some(true));
    }

    #[test]
    fn systemd_only_offers_changes_to_persistent_enablement() {
        let rows = systemd_services(
            "",
            Some(
                "a.service disabled enabled\nb.service static -\nc.service masked enabled\n\
                 d.service enabled-runtime enabled\ne.service generated -\nf.service linked enabled\n",
            ),
        );
        assert_eq!(rows[0].startup_state(Manager::Systemd), Some(false));
        assert!(
            rows[1..]
                .iter()
                .all(|row| row.startup_state(Manager::Systemd).is_none())
        );
    }

    #[test]
    fn startup_actions_only_change_the_native_startup_configuration() {
        assert_eq!(
            control_command(Manager::OpenRc, "enable", "sshd"),
            Some(("rc-update", vec!["add", "sshd", "default"]))
        );
        assert_eq!(
            control_command(Manager::OpenRc, "disable", "sshd"),
            Some(("rc-update", vec!["del", "sshd", "default"]))
        );
        assert_eq!(
            control_command(Manager::Systemd, "disable", "sshd.service"),
            Some((
                "systemctl",
                vec![
                    "--no-pager",
                    "--no-ask-password",
                    "disable",
                    "--",
                    "sshd.service"
                ]
            ))
        );
        assert_eq!(
            control_command(Manager::OpenRc, "restart", "sshd"),
            Some(("rc-service", vec!["--", "sshd", "restart"]))
        );
        assert_eq!(control_command(Manager::Busybox, "enable", "sshd"), None);
    }
}
