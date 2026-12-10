use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::BTreeSet,
    fs::{self, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::{Path, PathBuf},
};

const CPUFREQ: &str = "devices/system/cpu/cpufreq";
const PLATFORM_CLASS: &str = "class/platform-profile";
const PLATFORM: &str = "firmware/acpi/platform_profile";
const USAGE: &str = "用法 agenticos-monitor power-profile [--json] 或 power-profile set <platform|cpu> <模式> [--json]";

#[derive(Clone, Copy, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
enum Source {
    Unsupported,
    Platform,
    Cpu,
}

impl Source {
    fn name(self) -> &'static str {
        match self {
            Self::Unsupported => "unsupported",
            Self::Platform => "platform",
            Self::Cpu => "cpu",
        }
    }
}

struct Policy {
    path: PathBuf,
    active: String,
}

struct State {
    source: Source,
    choices: BTreeSet<String>,
    policies: Vec<Policy>,
}

#[derive(Serialize)]
struct Report<'a> {
    source: Source,
    active: Option<&'a str>,
    mixed: bool,
    choices: &'a BTreeSet<String>,
    policy_count: usize,
}

fn attribute(path: &Path) -> io::Result<String> {
    // sysfs 屬性以一個頁面為單位。讀到異常長度時拒絕套用。
    let mut text = String::new();
    fs::File::open(path)?.take(4097).read_to_string(&mut text)?;
    if text.len() > 4096 {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "核心屬性超出長度",
        ));
    }
    Ok(text.trim().to_owned())
}

fn token(text: &str) -> bool {
    !text.is_empty()
        && text.len() <= 31
        && text.as_bytes()[0].is_ascii_alphanumeric()
        && text
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || c == b'-' || c == b'_')
}

fn active(path: &Path) -> Result<String> {
    let value = attribute(path).with_context(|| format!("無法讀取 {}", path.display()))?;
    ensure!(token(&value), "核心回報的模式無效");
    Ok(value)
}

fn choices(path: &Path) -> Result<BTreeSet<String>> {
    let text = attribute(path).with_context(|| format!("無法讀取 {}", path.display()))?;
    let options: BTreeSet<_> = text.split_ascii_whitespace().map(str::to_owned).collect();
    ensure!(
        options.len() <= 32 && options.iter().all(|value| token(value)),
        "核心回報的模式清單無效"
    );
    Ok(options)
}

fn policies(
    root: &Path,
    source: Source,
    prefix: &str,
    mode_file: &str,
    choices_file: &str,
) -> Result<Option<State>> {
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error).with_context(|| format!("無法列出 {}", root.display())),
    };
    let mut policies = Vec::new();
    let mut common = None::<BTreeSet<String>>;
    for entry in entries {
        let entry = entry?;
        let name = entry.file_name();
        if !name
            .to_str()
            .and_then(|name| name.strip_prefix(prefix))
            .is_some_and(|id| !id.is_empty() && id.bytes().all(|c| c.is_ascii_digit()))
        {
            continue;
        }
        let dir = entry.path();
        if source == Source::Cpu {
            match attribute(&dir.join("affected_cpus")) {
                Ok(cpus) if cpus.is_empty() => continue,
                Err(error) if error.raw_os_error() == Some(libc::EBUSY) => continue,
                Ok(_) => {}
                Err(error) => return Err(error).context("無法確認 CPU 調頻策略涵蓋的核心"),
            }
        }
        let path = dir.join(mode_file);
        let current = active(&path)?;
        let mut options = choices(&dir.join(choices_file))?;
        if source == Source::Platform {
            options.remove("custom");
        }
        common = Some(match common {
            Some(existing) => existing.intersection(&options).cloned().collect(),
            None => options,
        });
        policies.push(Policy {
            path,
            active: current,
        });
    }
    policies.sort_unstable_by(|a, b| a.path.cmp(&b.path));
    Ok(common.map(|choices| State {
        source,
        choices,
        policies,
    }))
}

fn read(sys: &Path) -> Result<State> {
    if let Some(state) = policies(
        &sys.join(PLATFORM_CLASS),
        Source::Platform,
        "platform-profile-",
        "profile",
        "choices",
    )? {
        return Ok(state);
    }
    let platform = sys.join(PLATFORM);
    match attribute(&platform) {
        Ok(current) => {
            ensure!(token(&current), "核心回報的韌體模式無效");
            let mut options = choices(&sys.join("firmware/acpi/platform_profile_choices"))?;
            // custom 可代表各韌體驅動目前使用不同模式。
            options.remove("custom");
            return Ok(State {
                source: Source::Platform,
                choices: options,
                policies: vec![Policy {
                    path: platform,
                    active: current,
                }],
            });
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(error).context("無法讀取韌體模式"),
    }

    Ok(policies(
        &sys.join(CPUFREQ),
        Source::Cpu,
        "policy",
        "scaling_governor",
        "scaling_available_governors",
    )?
    .unwrap_or_else(|| State {
        source: Source::Unsupported,
        choices: BTreeSet::new(),
        policies: Vec::new(),
    }))
}

fn report(state: &State) -> Report<'_> {
    let first = state.policies.first().map(|policy| policy.active.as_str());
    let mixed = state
        .policies
        .iter()
        .any(|policy| Some(policy.active.as_str()) != first);
    Report {
        source: state.source,
        active: if mixed { None } else { first },
        mixed,
        choices: &state.choices,
        policy_count: state.policies.len(),
    }
}

fn write_profile(path: &Path, value: &str) -> io::Result<()> {
    let mut file = OpenOptions::new().write(true).truncate(true).open(path)?;
    file.write_all(format!("{value}\n").as_bytes())
}

fn set(
    sys: &Path,
    source: &str,
    value: &str,
    mut write: impl FnMut(&Path, &str) -> io::Result<()>,
) -> Result<State> {
    let state = read(sys)?;
    ensure!(source == state.source.name(), "電源模式來源已變更");
    ensure!(state.choices.contains(value), "裝置沒有提供指定的模式");
    let mut attempted = Vec::new();
    let result = (|| {
        for policy in &state.policies {
            ensure!(active(&policy.path)? == policy.active, "核心調頻狀態已變更");
            if policy.active == value {
                continue;
            }
            attempted.push(policy);
            write(&policy.path, value)
                .with_context(|| format!("無法套用 {}", policy.path.display()))?;
        }
        let after = read(sys)?;
        ensure!(
            after.source == state.source
                && after
                    .policies
                    .iter()
                    .map(|policy| &policy.path)
                    .eq(state.policies.iter().map(|policy| &policy.path))
                && report(&after).active == Some(value),
            "無法確認所有策略已套用"
        );
        Ok(after)
    })();
    if let Err(error) = result {
        let mut restored = true;
        for policy in attempted.into_iter().rev() {
            // 僅回復本次寫入的值。其他工具同時更改時保留其設定。
            let recovered = match active(&policy.path) {
                Ok(current) if current == policy.active => true,
                Ok(current) if current == value => {
                    write(&policy.path, &policy.active).is_ok()
                        && active(&policy.path).is_ok_and(|current| current == policy.active)
                }
                _ => false,
            };
            restored &= recovered;
        }
        if !restored {
            return Err(error).context("部分電源模式未能回復，請重新查詢");
        }
        return Err(error);
    }
    result
}

fn emit(state: &State, format: &str, out: &mut impl Write) -> Result<()> {
    let report = report(state);
    let current = report.active.unwrap_or("-");
    match format {
        "--json" => writeln!(out, "{}", serde_json::to_string(&report)?)?,
        "--ui" => {
            writeln!(
                out,
                "v1\t{}\t{current}\t{}",
                report.source.name(),
                report.policy_count
            )?;
            for mode in report.choices {
                writeln!(out, "{mode}")?;
            }
        }
        "" => {
            writeln!(out, "來源\t{}", report.source.name())?;
            writeln!(
                out,
                "目前模式\t{}",
                if report.mixed {
                    "各策略不同"
                } else {
                    current
                }
            )?;
            writeln!(out, "策略數\t{}", report.policy_count)?;
            for mode in report.choices {
                writeln!(out, "可用模式\t{mode}")?;
            }
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}

pub fn print(args: &[String]) -> Result<()> {
    let sys = Path::new("/sys");
    let (state, format) = match args {
        [] => (read(sys)?, ""),
        [format] if matches!(format.as_str(), "--json" | "--ui") => (read(sys)?, format.as_str()),
        [op, source, mode, tail @ ..]
            if op == "set" && matches!(source.as_str(), "platform" | "cpu") =>
        {
            let format = match tail {
                [] => "",
                [format] if matches!(format.as_str(), "--json" | "--ui") => format,
                _ => bail!("{USAGE}"),
            };
            ensure!(token(mode), "{USAGE}");
            ensure!(
                unsafe { libc::geteuid() } == 0,
                "變更電源模式需要系統管理員權限"
            );
            let lock = OpenOptions::new()
                .write(true)
                .create(true)
                .truncate(false)
                .mode(0o600)
                .custom_flags(libc::O_NOFOLLOW)
                .open("/run/agenticos-power-profile.lock")?;
            lock.try_lock().context("另一項電源模式更新正在進行")?;
            (set(sys, source, mode, write_profile)?, format)
        }
        _ => bail!("{USAGE}"),
    };
    emit(&state, format, &mut io::stdout().lock())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cpu(sys: &Path, id: u32, online: bool, mode: &str, options: &str) -> Result<PathBuf> {
        let dir = sys.join(CPUFREQ).join(format!("policy{id}"));
        fs::create_dir_all(&dir)?;
        fs::write(dir.join("affected_cpus"), if online { "0\n" } else { "\n" })?;
        fs::write(dir.join("scaling_available_governors"), options)?;
        let path = dir.join("scaling_governor");
        fs::write(&path, mode)?;
        Ok(path)
    }

    #[test]
    fn platform_takes_precedence_and_reports_custom() -> Result<()> {
        let tmp = tempfile::tempdir()?;
        let sys = tmp.path();
        assert_eq!(read(sys)?.source.name(), "unsupported");
        cpu(sys, 0, true, "schedutil", "schedutil performance")?;
        fs::create_dir_all(sys.join("firmware/acpi"))?;
        fs::write(sys.join(PLATFORM), "custom\n")?;
        fs::write(
            sys.join("firmware/acpi/platform_profile_choices"),
            "quiet balanced custom\n",
        )?;
        let state = read(sys)?;
        let snapshot = report(&state);
        assert_eq!(snapshot.source.name(), "platform");
        assert_eq!(snapshot.active, Some("custom"));
        assert_eq!(snapshot.choices.len(), 2);
        assert!(set(sys, "cpu", "performance", write_profile).is_err());
        assert_eq!(
            report(&set(sys, "platform", "balanced", write_profile)?).active,
            Some("balanced")
        );
        Ok(())
    }

    #[test]
    fn only_common_modes_are_allowed_and_partial_change_rolls_back() -> Result<()> {
        let tmp = tempfile::tempdir()?;
        let sys = tmp.path();
        let first = cpu(sys, 0, true, "schedutil", "ondemand schedutil performance")?;
        let second = cpu(sys, 4, true, "powersave", "powersave schedutil performance")?;
        let offline = cpu(sys, 8, false, "powersave", "powersave")?;
        let state = read(sys)?;
        let snapshot = report(&state);
        assert!(snapshot.mixed);
        assert_eq!(snapshot.policy_count, 2);
        assert_eq!(
            snapshot
                .choices
                .iter()
                .map(String::as_str)
                .collect::<Vec<_>>(),
            ["performance", "schedutil"]
        );
        assert!(set(sys, "cpu", "ondemand", write_profile).is_err());
        let fail_second = |path: &Path, value: &str| {
            if path == second {
                Err(io::ErrorKind::PermissionDenied.into())
            } else {
                write_profile(path, value)
            }
        };
        assert!(set(sys, "cpu", "performance", fail_second).is_err());
        assert_eq!(active(&first)?, "schedutil");
        assert_eq!(active(&second)?, "powersave");
        assert_eq!(
            report(&set(sys, "cpu", "performance", write_profile)?).active,
            Some("performance")
        );
        assert_eq!(active(&offline)?, "powersave");
        Ok(())
    }
}
