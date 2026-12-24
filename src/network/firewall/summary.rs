//! 管理員與同步服務公布的防火牆摘要。一般帳號只需讀取 /run。
use super::{Allowance, Backend, Blocked, Config, Kind, Observed};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeSet,
    fs::{self, OpenOptions},
    io::{self, Read},
    os::unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    path::Path,
};

const FILE: &str = "/run/agenticos-firewall.status";
const LIMIT: u64 = 2048;
const ACTIVE_FRESH_MS: u64 = 18_000;
const IDLE_FRESH_MS: u64 = 45_000;

#[derive(Default, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Exceptions {
    manual: usize,
    ipmi: usize,
    redfish: usize,
    ssh: usize,
    yourdesk: usize,
    #[serde(default)]
    local_ai_api: usize,
    #[serde(default)]
    airdrop: usize,
}

impl Exceptions {
    fn count(rules: &BTreeSet<Allowance>) -> Self {
        let mut counts = Self::default();
        for rule in rules {
            match rule.service {
                "airdrop" => counts.airdrop += 1,
                "manual" => counts.manual += 1,
                "ipmi" => counts.ipmi += 1,
                "redfish" => counts.redfish += 1,
                "ssh" => counts.ssh += 1,
                "yourdesk" => counts.yourdesk += 1,
                "local-ai-api" => counts.local_ai_api += 1,
                _ => (),
            }
        }
        counts
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Report {
    version: u8,
    network_namespace: u64,
    boot_ms: u64,
    enabled: bool,
    engine: Option<Kind>,
    active: Option<bool>,
    configured_manual_rule_count: usize,
    #[serde(default)]
    paused_manual_rule_count: Option<usize>,
    #[serde(default)]
    blocked: Option<Blocked>,
    applied_exceptions: Option<Exceptions>,
}

impl Report {
    fn is_fresh(&self, age: u64) -> bool {
        let protected = self.enabled || self.active == Some(true);
        age <= if protected {
            ACTIVE_FRESH_MS
        } else {
            IDLE_FRESH_MS
        }
    }

    fn agrees_with(&self, config: &Config) -> bool {
        self.enabled == config.enabled
            && config
                .current_engine()
                .is_none_or(|engine| self.engine == Some(engine))
            && self.configured_manual_rule_count == config.rules.len()
            && self
                .paused_manual_rule_count
                .is_none_or(|count| count == config.paused_rules.len())
    }

    fn summarize(self, age: u64) -> Summary {
        Summary {
            observation: "recent",
            observed_ms_ago: Some(age),
            enabled: Some(self.enabled),
            engine: self.engine,
            active: self.active,
            configured_manual_rule_count: Some(self.configured_manual_rule_count),
            paused_manual_rule_count: self.paused_manual_rule_count,
            blocked: self.blocked.filter(|_| self.active == Some(true)),
            applied_exceptions: self.applied_exceptions,
        }
    }
}

#[derive(Serialize)]
pub(crate) struct Summary {
    pub(super) observation: &'static str,
    pub(super) observed_ms_ago: Option<u64>,
    enabled: Option<bool>,
    pub(super) engine: Option<Kind>,
    pub(super) active: Option<bool>,
    configured_manual_rule_count: Option<usize>,
    paused_manual_rule_count: Option<usize>,
    pub(super) blocked: Option<Blocked>,
    applied_exceptions: Option<Exceptions>,
}

fn boot_ms() -> Result<u64> {
    let mut clock = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    if unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut clock) } != 0 {
        return Err(io::Error::last_os_error()).context("無法讀取防火牆取樣時間");
    }
    Ok(u64::try_from(clock.tv_sec)? * 1000 + u64::try_from(clock.tv_nsec)? / 1_000_000)
}

fn namespace() -> io::Result<u64> {
    Ok(fs::metadata("/proc/self/ns/net")?.ino())
}

fn read_report(path: &Path) -> Result<Report> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
        .open(path)?;
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.uid() == 0 && meta.mode() & 0o022 == 0,
        "防火牆摘要的檔案權限有誤"
    );
    let mut bytes = Vec::new();
    file.take(LIMIT + 1).read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= LIMIT, "防火牆摘要過大");
    let report: Report = serde_json::from_slice(&bytes)?;
    ensure!(
        matches!(report.version, 1 | 2) && report.network_namespace == namespace()?,
        "防火牆摘要不屬於目前的網路命名空間"
    );
    Ok(report)
}

// 呼叫端持有防火牆的規則鎖，確保較早的取樣不會覆蓋剛提交的設定。
pub(super) fn publish(
    config: &Config,
    observed: Option<Observed>,
    applied: Option<&BTreeSet<Allowance>>,
) -> Result<()> {
    let path = Path::new(FILE);
    let report = Report {
        version: 2,
        network_namespace: namespace()?,
        boot_ms: boot_ms()?,
        enabled: config.enabled,
        engine: observed
            .map(|state| state.engine)
            .or(config.current_engine()),
        active: observed.map(|state| state.active),
        configured_manual_rule_count: config.rules.len(),
        paused_manual_rule_count: Some(config.paused_rules.len()),
        blocked: observed.and_then(|state| state.blocked),
        applied_exceptions: applied
            .filter(|_| observed.is_some_and(|state| state.active))
            .map(Exceptions::count),
    };
    let mut stage = tempfile::NamedTempFile::new_in("/run")?;
    stage
        .as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    serde_json::to_writer(&mut stage, &report)?;
    stage.persist(path)?;
    Ok(())
}

pub(super) fn invalidate() {
    let _ = fs::remove_file(FILE);
}

fn cached(config: Option<&Config>) -> (Option<Summary>, Option<u64>) {
    let reading = read_report(Path::new(FILE))
        .ok()
        .and_then(|report| Some((boot_ms().ok()?.checked_sub(report.boot_ms)?, report)));
    match reading {
        Some((age, report))
            if report.is_fresh(age) && config.is_none_or(|config| report.agrees_with(config)) =>
        {
            (Some(report.summarize(age)), None)
        }
        Some((age, _)) => (None, Some(age)),
        None => (None, None),
    }
}

pub(crate) fn read() -> Summary {
    let (reading, age) = cached(None);
    if let Some(report) = reading {
        return report;
    }
    let config = Config::read().ok();
    let observed = if unsafe { libc::geteuid() } == 0 {
        config
            .as_ref()
            .and_then(|config| Backend::observe(config.current_engine()))
    } else {
        None
    };
    query_current(config.as_ref(), age, observed)
}

pub(super) fn for_status(config: &Config) -> Summary {
    let privileged = unsafe { libc::geteuid() } == 0;
    let (cached, age) = if privileged {
        (None, None)
    } else {
        cached(Some(config))
    };
    cached.unwrap_or_else(|| {
        let observed = Backend::observe(config.current_engine());
        query_current(Some(config), age, observed)
    })
}

fn query_current(
    config: Option<&Config>,
    stale_age: Option<u64>,
    observed: Option<Observed>,
) -> Summary {
    let configured_engine = config.and_then(Config::current_engine);
    Summary {
        observation: if observed.is_some() {
            "live"
        } else if stale_age.is_some() {
            "stale"
        } else {
            "unavailable"
        },
        observed_ms_ago: if observed.is_some() {
            Some(0)
        } else {
            stale_age
        },
        enabled: config.map(|config| config.enabled),
        engine: observed.map(|state| state.engine).or(configured_engine),
        active: observed.map(|state| state.active),
        configured_manual_rule_count: config.map(|config| config.rules.len()),
        paused_manual_rule_count: config.map(|config| config.paused_rules.len()),
        blocked: observed.and_then(|state| state.blocked),
        applied_exceptions: None,
    }
}
