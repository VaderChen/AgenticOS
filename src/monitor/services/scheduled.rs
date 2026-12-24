//! 在呼叫者權限下列出 cron 與 systemd 的排程資料。
use super::{Manager, manager_command};
use anyhow::{Result, ensure};
use serde::Serialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::{self, OpenOptions},
    io::{ErrorKind, Read},
    os::unix::fs::{OpenOptionsExt, PermissionsExt},
    path::{Path, PathBuf},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

const JOB_LIMIT: usize = 256;
const FILE_LIMIT: u64 = 64 * 1024;
const SCAN_LIMIT: usize = 512;
const TIME_LIMIT: Duration = Duration::from_secs(8);

#[derive(Clone, Serialize)]
pub struct Job {
    pub name: String,
    pub kind: &'static str,
    pub source: String,
    pub line: Option<usize>,
    pub account: Option<String>,
    pub schedule: Option<String>,
    pub target: Option<String>,
    pub state: Option<String>,
    pub startup: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub estimated_next_local: Option<String>,
    pub next_utc: Option<String>,
    pub next_monotonic: Option<String>,
    pub last_utc: Option<String>,
}

#[derive(Default, Serialize)]
pub struct Coverage {
    pub limited: bool,
    pub cron_unreadable: usize,
    pub systemd_incomplete: bool,
}

#[derive(Serialize)]
pub struct Report {
    pub jobs: Vec<Job>,
    pub coverage: Coverage,
}

impl Job {
    fn new(name: String, kind: &'static str, source: String) -> Self {
        Self {
            name,
            kind,
            source,
            line: None,
            account: None,
            schedule: None,
            target: None,
            state: None,
            startup: None,
            estimated_next_local: None,
            next_utc: None,
            next_monotonic: None,
            last_utc: None,
        }
    }

    pub fn matches(&self, filter: &str) -> bool {
        let filter = filter.to_ascii_lowercase();
        filter.is_empty()
            || [
                Some(self.kind),
                Some(self.name.as_str()),
                Some(self.source.as_str()),
                self.account.as_deref(),
                self.schedule.as_deref(),
                self.target.as_deref(),
            ]
            .into_iter()
            .flatten()
            .any(|value| value.to_ascii_lowercase().contains(&filter))
    }
}

fn bounded_command(
    binary: &str,
    args: &[&str],
    until: Instant,
    stop: Option<&AtomicBool>,
) -> Result<String> {
    let mut command = manager_command(binary)?;
    command.env("TZ", "UTC").args(args);
    let (status, bytes) =
        crate::process::bounded_output(&mut command, &[], stop, FILE_LIMIT, Some(until))?;
    ensure!(status.success(), "無法讀取 {binary} 的排程資料");
    Ok(String::from_utf8_lossy(&bytes).into_owned())
}

fn token(text: &str) -> bool {
    !text.is_empty()
        && text.len() <= 100
        && text
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-'))
}

fn cron_field(field: &str, names: &[&str]) -> bool {
    !field.is_empty()
        && field.len() <= 19
        && field
            .split(|c| matches!(c, ',' | '-' | '/' | '~'))
            .all(|part| {
                part == "*"
                    || (!part.is_empty() && part.bytes().all(|b| b.is_ascii_digit()))
                    || names.iter().any(|name| name.eq_ignore_ascii_case(part))
            })
}

struct Entry<'a> {
    schedule: String,
    account: &'a str,
    periodic: Option<&'a str>,
}

fn cron_entry<'a>(line: &'a str, file_account: Option<&'a str>) -> Option<Entry<'a>> {
    let mut words = line.split_ascii_whitespace();
    let first = words.next()?;
    let schedule = if first.starts_with('@') {
        if !matches!(
            first,
            "@reboot"
                | "@yearly"
                | "@annually"
                | "@monthly"
                | "@weekly"
                | "@daily"
                | "@midnight"
                | "@hourly"
        ) {
            return None;
        }
        first.to_owned()
    } else {
        let fields = [
            first,
            words.next()?,
            words.next()?,
            words.next()?,
            words.next()?,
        ];
        let months = [
            "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec",
        ];
        let days = ["sun", "mon", "tue", "wed", "thu", "fri", "sat"];
        if !fields[..3].iter().all(|field| cron_field(field, &[]))
            || !cron_field(fields[3], &months)
            || !cron_field(fields[4], &days)
        {
            return None;
        }
        fields.join(" ")
    };
    let account = file_account.or_else(|| words.next().filter(|name| token(name)))?;
    let program = words.next()?;
    let mut periodic = None;
    if matches!(
        program,
        "run-parts" | "/bin/run-parts" | "/usr/bin/run-parts"
    ) {
        let path = words.next().filter(|path| {
            matches!(
                *path,
                "/etc/periodic/15min"
                    | "/etc/periodic/hourly"
                    | "/etc/periodic/daily"
                    | "/etc/periodic/weekly"
                    | "/etc/periodic/monthly"
            )
        });
        if words.next().is_none() {
            periodic = path;
        }
    }
    Some(Entry {
        schedule,
        account,
        periodic,
    })
}

struct Reader<F> {
    emit: F,
    coverage: Coverage,
    count: usize,
}

impl<F: FnMut(Job) -> Result<()>> Reader<F> {
    fn job(&mut self, job: Job) -> Result<()> {
        if self.count == JOB_LIMIT {
            self.coverage.limited = true;
            return Ok(());
        }
        (self.emit)(job)?;
        self.count += 1;
        Ok(())
    }

    fn files(&mut self, folder: &Path) -> Vec<(String, PathBuf)> {
        let entries = match fs::read_dir(folder) {
            Ok(entries) => entries,
            Err(error) if error.kind() == ErrorKind::NotFound => return Vec::new(),
            Err(_) => {
                self.coverage.cron_unreadable += 1;
                return Vec::new();
            }
        };
        let mut files = Vec::new();
        for (i, entry) in entries.enumerate() {
            if i == SCAN_LIMIT {
                self.coverage.limited = true;
                break;
            }
            if let Ok(entry) = entry
                && entry.file_type().is_ok_and(|kind| !kind.is_dir())
                && let Some(name) = entry.file_name().to_str().filter(|name| token(name))
            {
                files.push((name.to_owned(), entry.path()));
            }
        }
        files.sort_unstable();
        files
    }

    fn cron_text(
        &mut self,
        root: &Path,
        source: &str,
        account: Option<&str>,
        text: &str,
    ) -> Result<()> {
        let now = chrono::Local::now().naive_local();
        let mut local_wall_time = true;
        for (index, line) in text.lines().enumerate() {
            // 不推測其他時區的觸發時間，也不回傳環境變數的內容。
            if let Some((key, _)) = line.split_once('=')
                && matches!(key.trim(), "TZ" | "CRON_TZ")
            {
                local_wall_time = false;
                continue;
            }
            let Some(entry) = cron_entry(line, account) else {
                continue;
            };
            let mut job = Job::new(format!("{source}:{}", index + 1), "cron", source.to_owned());
            job.line = Some(index + 1);
            job.account = Some(entry.account.to_owned());
            if local_wall_time && self.count < JOB_LIMIT {
                job.estimated_next_local =
                    crate::calc::cron_preview::next_local(&entry.schedule, now);
            }
            job.schedule = Some(entry.schedule);
            let periodic = entry.periodic;
            job.target = periodic.map(str::to_owned);
            self.job(job.clone())?;
            if let Some(folder) = periodic {
                for (name, path) in self.files(&root.join(folder.trim_start_matches('/'))) {
                    if !fs::symlink_metadata(&path)
                        .is_ok_and(|meta| meta.is_file() && meta.permissions().mode() & 0o111 != 0)
                    {
                        continue;
                    }
                    let mut script = job.clone();
                    script.target = Some(format!("{folder}/{name}"));
                    script.name = name;
                    self.job(script)?;
                }
            }
            if self.coverage.limited && self.count == JOB_LIMIT {
                break;
            }
        }
        Ok(())
    }

    fn cron_file(&mut self, root: &Path, path: &Path, account: Option<&str>) -> Result<bool> {
        let read = || -> std::io::Result<Vec<u8>> {
            let file = OpenOptions::new()
                .read(true)
                .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
                .open(path)?;
            if !file.metadata()?.is_file() {
                return Err(ErrorKind::InvalidData.into());
            }
            let mut bytes = Vec::new();
            file.take(FILE_LIMIT + 1).read_to_end(&mut bytes)?;
            Ok(bytes)
        };
        let bytes = match read() {
            Ok(bytes) => bytes,
            Err(error) if error.kind() == ErrorKind::NotFound => return Ok(false),
            Err(_) => {
                self.coverage.cron_unreadable += 1;
                return Ok(false);
            }
        };
        if bytes.len() as u64 > FILE_LIMIT {
            self.coverage.limited = true;
            return Ok(false);
        }
        let source = path.strip_prefix(root).unwrap_or(path);
        self.cron_text(
            root,
            &format!("/{}", source.display()),
            account,
            &String::from_utf8_lossy(&bytes),
        )?;
        Ok(true)
    }

    fn cron(&mut self, root: &Path, current: Option<&str>) -> Result<bool> {
        self.cron_file(root, &root.join("etc/crontab"), None)?;
        for (_, file) in self.files(&root.join("etc/cron.d")) {
            self.cron_file(root, &file, None)?;
        }
        let mut found_current = false;
        for (account, file) in self.files(&root.join("etc/crontabs")) {
            let read = self.cron_file(root, &file, Some(&account))?;
            found_current |= read && current == Some(account.as_str());
        }
        Ok(found_current)
    }

    fn timers(&mut self, until: Instant, stop: Option<&AtomicBool>) -> Result<()> {
        let run = |args: &[&str]| bounded_command("systemctl", args, until, stop);
        let mut inventory = BTreeMap::<String, Option<String>>::new();
        for operation in ["list-unit-files", "list-units"] {
            let result = run(&[
                "--no-pager",
                "--no-legend",
                "--plain",
                "--full",
                "--type=timer",
                "--all",
                operation,
            ]);
            let Ok(result) = result else {
                self.coverage.systemd_incomplete = true;
                check_stop(stop)?;
                continue;
            };
            for line in result.lines() {
                let mut fields = line.split_ascii_whitespace();
                if let Some(name) = fields.next().filter(|name| timer_name(name)) {
                    let startup = (operation == "list-unit-files")
                        .then(|| fields.next())
                        .flatten()
                        .map(str::to_owned);
                    inventory.entry(name.to_owned()).or_insert(startup);
                }
            }
        }
        let names: Vec<_> = inventory.keys().take(JOB_LIMIT).cloned().collect();
        self.coverage.limited |= inventory.len() > names.len();
        let mut emitted = BTreeSet::new();
        for batch in names.chunks(32) {
            let mut args = vec![
                "--no-pager",
                "--all",
                "--property=Id,Names,LoadState,ActiveState,UnitFileState,FragmentPath,Unit,NextElapseUSecRealtime,NextElapseUSecMonotonic,LastTriggerUSec",
                "show",
                "--",
            ];
            args.extend(batch.iter().map(String::as_str));
            let result = run(&args);
            if result.is_err() {
                self.coverage.systemd_incomplete = true;
            }
            check_stop(stop)?;
            let mut seen = BTreeSet::new();
            for block in result.as_deref().unwrap_or("").split("\n\n") {
                let Some((mut job, aliases)) = timer_detail(block) else {
                    continue;
                };
                if !aliases
                    .split_ascii_whitespace()
                    .any(|name| inventory.contains_key(name))
                    && !inventory.contains_key(&job.name)
                {
                    continue;
                }
                seen.extend(aliases.split_ascii_whitespace().map(str::to_owned));
                seen.insert(job.name.clone());
                if job.startup.is_none() {
                    job.startup = inventory.get(&job.name).cloned().flatten();
                }
                if emitted.insert(job.name.clone()) {
                    self.job(job)?;
                }
            }
            for name in batch.iter().filter(|name| !seen.contains(name.as_str())) {
                if emitted.insert(name.clone()) {
                    let mut job = Job::new(name.clone(), "systemd", "systemd".into());
                    job.startup = inventory[name].clone();
                    self.job(job)?;
                }
            }
        }
        Ok(())
    }
}

fn timer_name(name: &str) -> bool {
    name.len() <= 255
        && name.ends_with(".timer")
        && !name.ends_with("@.timer")
        && !name.starts_with('-')
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"_.:@-\\".contains(&b))
}

fn timer_detail(block: &str) -> Option<(Job, &str)> {
    let fields: BTreeMap<_, _> = block
        .lines()
        .filter_map(|line| line.split_once('='))
        .collect();
    let field = |key| {
        fields
            .get(key)
            .copied()
            .filter(|value| !value.is_empty() && *value != "n/a")
    };
    let id = field("Id").filter(|name| timer_name(name))?;
    if field("LoadState") == Some("not-found") {
        return None;
    }
    let trigger = |key| {
        field(key)
            .filter(|value| !matches!(*value, "0" | "infinity"))
            .map(str::to_owned)
    };
    let source = field("FragmentPath").unwrap_or("systemd");
    let mut job = Job::new(id.into(), "systemd", source.into());
    job.target = field("Unit").map(str::to_owned);
    job.state = field("ActiveState").map(str::to_owned);
    job.startup = field("UnitFileState").map(str::to_owned);
    job.next_utc = trigger("NextElapseUSecRealtime");
    job.next_monotonic = trigger("NextElapseUSecMonotonic");
    job.last_utc = trigger("LastTriggerUSec");
    Some((job, field("Names").unwrap_or(id)))
}

fn check_stop(stop: Option<&AtomicBool>) -> Result<()> {
    ensure!(
        !stop.is_some_and(|stop| stop.load(Ordering::Acquire)),
        crate::fault("reply_stopped")
    );
    Ok(())
}

pub fn visit(
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    emit: impl FnMut(Job) -> Result<()>,
) -> Result<Coverage> {
    let until = until
        .unwrap_or_else(|| Instant::now() + TIME_LIMIT)
        .min(Instant::now() + TIME_LIMIT);
    let mut reader = Reader {
        emit,
        coverage: Coverage::default(),
        count: 0,
    };
    let identity = bounded_command("id", &["-un"], until, stop).ok();
    let current = identity
        .as_deref()
        .map(str::trim)
        .filter(|name| token(name));
    check_stop(stop)?;
    if !reader.cron(Path::new("/"), current)?
        && let Some(account) = current
        && let Ok(output) = bounded_command("crontab", &["-l"], until, stop)
    {
        reader.cron_text(Path::new("/"), "crontab -l", Some(account), &output)?;
    }
    check_stop(stop)?;
    if matches!(Manager::detect(), Some(Manager::Systemd)) {
        reader.timers(until, stop)?;
    }
    Ok(reader.coverage)
}

pub fn read(filter: &str, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Report> {
    ensure!(
        filter.len() <= 256 && !filter.chars().any(char::is_control),
        "排程搜尋詞無效"
    );
    let mut jobs = Vec::new();
    let coverage = visit(until, stop, |job| {
        if job.matches(filter) {
            jobs.push(job);
        }
        Ok(())
    })?;
    Ok(Report { jobs, coverage })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cron_inventory_emits_periodic_targets_and_keeps_command_text_local() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        fs::create_dir_all(root.join("etc/cron.d"))?;
        fs::create_dir_all(root.join("etc/crontabs"))?;
        fs::create_dir_all(root.join("etc/periodic/daily"))?;
        fs::write(
            root.join("etc/crontab"),
            "KEY = local-credential\n@reboot root /usr/local/bin/maintenance --key local-credential\n",
        )?;
        fs::write(
            root.join("etc/cron.d/monthly"),
            "25 5 1 JAN-MAR MON root /usr/bin/backup\n",
        )?;
        fs::write(
            root.join("etc/cron.d/monthly.bak"),
            "@daily root /usr/bin/obsolete\n",
        )?;
        fs::write(
            root.join("etc/crontabs/root"),
            "0 2 * * * run-parts /etc/periodic/daily\n",
        )?;
        let script = root.join("etc/periodic/daily/upgrade");
        fs::write(&script, "do not run")?;
        fs::set_permissions(&script, fs::Permissions::from_mode(0o755))?;
        fs::write(root.join("etc/periodic/daily/disabled"), "not executable")?;
        std::os::unix::fs::symlink(&script, root.join("etc/periodic/daily/shortcut"))?;
        let mut jobs = Vec::new();
        let mut reader = Reader {
            count: 0,
            coverage: Coverage::default(),
            emit: |job| {
                jobs.push(job);
                Ok(())
            },
        };
        assert!(reader.cron(root, Some("root"))?);
        assert_eq!(reader.count, 4);
        assert_eq!(reader.coverage.cron_unreadable, 0);
        let report = serde_json::to_string(&jobs)?;
        assert!(!report.contains("local-credential") && !report.contains("/usr/bin/backup"));
        assert_eq!(jobs[0].line, Some(2));
        assert!(jobs[0].estimated_next_local.is_none());
        assert!(
            jobs[2]
                .estimated_next_local
                .as_deref()
                .unwrap()
                .ends_with("T02:00")
        );
        assert_eq!(jobs[2].estimated_next_local, jobs[3].estimated_next_local);
        assert_eq!(jobs[1].schedule.as_deref(), Some("25 5 1 JAN-MAR MON"));
        assert_eq!(
            jobs[3].target.as_deref(),
            Some("/etc/periodic/daily/upgrade")
        );
        assert!(jobs[3].matches("UPGRADE"));
        Ok(())
    }

    #[test]
    fn cron_estimates_respect_file_scope() -> Result<()> {
        let mut jobs = Vec::new();
        let mut reader = Reader {
            count: 0,
            coverage: Coverage::default(),
            emit: |job| {
                jobs.push(job);
                Ok(())
            },
        };
        reader.cron_text(
            Path::new("/"),
            "a",
            Some("lab"),
            "@hourly task\n CRON_TZ = Asia/Tokyo\n@daily other",
        )?;
        reader.cron_text(Path::new("/"), "b", Some("lab"), "@daily third")?;
        assert!(jobs[0].estimated_next_local.is_some());
        assert!(jobs[1].estimated_next_local.is_none());
        assert!(
            jobs[2]
                .estimated_next_local
                .as_deref()
                .unwrap()
                .ends_with("T00:00")
        );
        Ok(())
    }

    #[test]
    fn systemd_timer_details_keep_no_deadline_distinct_from_a_monotonic_timer() {
        let (job, aliases) = timer_detail(concat!(
            "Id=maintenance.timer\nNames=maintenance.timer cleanup.timer\nLoadState=loaded\n",
            "FragmentPath=/etc/systemd/system/maintenance.timer\n",
            "ActiveState=active\nUnit=maintenance.service\nNextElapseUSecRealtime=\n",
            "NextElapseUSecMonotonic=2min\nLastTriggerUSec=Wed 2026-12-09 07:00:00 UTC\n",
        ))
        .unwrap();
        assert_eq!(job.target.as_deref(), Some("maintenance.service"));
        assert_eq!(job.state.as_deref(), Some("active"));
        assert_eq!(job.last_utc.as_deref(), Some("Wed 2026-12-09 07:00:00 UTC"));
        assert_eq!(job.next_monotonic.as_deref(), Some("2min"));
        assert!(job.next_utc.is_none());
        assert!(job.matches("/etc/systemd/system/"));
        assert_eq!(aliases, "maintenance.timer cleanup.timer");
        for missing in ["0", "infinity"] {
            let (job, _) = timer_detail(&format!(
                "Id=calendar.timer\nNextElapseUSecRealtime=Fri 2026-12-11 00:00:00 UTC\nNextElapseUSecMonotonic={missing}\nLastTriggerUSec={missing}\n"
            ))
            .unwrap();
            assert_eq!(job.next_utc.as_deref(), Some("Fri 2026-12-11 00:00:00 UTC"));
            assert!(job.next_monotonic.is_none() && job.last_utc.is_none());
        }
        assert!(timer_detail("Id=removed.timer\nLoadState=not-found").is_none());
        assert!(!timer_name("test@.timer"));
    }
}
