use super::{Manager, controllable, manager_command, valid_name};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::File,
    io::Read,
    path::Path,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

const CACHE_PATH: &str = "/run/openrc/deptree";
const INPUT_LIMIT: u64 = 512 * 1024;
const ENTRY_LIMIT: usize = 256;

// 共用種類、OpenRC 快取欄位、systemd 單元屬性。順序亦用於呈現。
const RELATIONS: &[(&str, &str, &str)] = &[
    ("requires", "ineed", "Requires"),
    ("required_by", "needsme", "RequiredBy"),
    ("wants", "iwant", "Wants"),
    ("wanted_by", "wantsme", "WantedBy"),
    ("uses", "iuse", ""),
    ("used_by", "usesme", ""),
    ("before", "ibefore", "Before"),
    ("after", "iafter", "After"),
    ("missing", "broken", ""),
    ("provides", "iprovide", ""),
    ("provided_by", "providedby", ""),
    ("requisite", "", "Requisite"),
    ("requisite_of", "", "RequisiteOf"),
    ("binds_to", "", "BindsTo"),
    ("bound_by", "", "BoundBy"),
    ("part_of", "", "PartOf"),
    ("consists_of", "", "ConsistsOf"),
    ("conflicts", "", "Conflicts"),
    ("conflicted_by", "", "ConflictedBy"),
    ("triggers", "", "Triggers"),
    ("triggered_by", "", "TriggeredBy"),
    ("upholds", "", "Upholds"),
    ("upheld_by", "", "UpheldBy"),
];

#[derive(Serialize)]
pub struct DependencyGroup {
    pub kind: &'static str,
    pub units: Vec<String>,
}

#[derive(Serialize)]
pub struct Dependencies {
    pub manager: Manager,
    pub service: String,
    pub groups: Vec<DependencyGroup>,
    pub limited: bool,
}

type Entries<'a> = BTreeMap<&'static str, BTreeSet<&'a str>>;

pub fn available(manager: Manager) -> bool {
    match manager {
        Manager::OpenRc => Path::new(CACHE_PATH).is_file(),
        Manager::Systemd => true,
        Manager::Busybox => false,
    }
}

pub fn read(
    service: &str,
    deadline: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Dependencies> {
    let manager = Manager::detect().context("未偵測到支援的系統服務管理器")?;
    inspect(manager, service, deadline, stop)
}

pub fn inspect(
    manager: Manager,
    service: &str,
    deadline: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Dependencies> {
    ensure!(available(manager), "此服務管理器未提供可讀取的相依資料");
    match manager {
        Manager::OpenRc => {
            ensure!(controllable(manager, service), "請指定單一、完整的服務名稱");
            let text = read_openrc_cache().context("無法讀取 OpenRC 的相依快取")?;
            Ok(report(manager, service, openrc_entries(&text, service)?))
        }
        Manager::Systemd => {
            let name = if service.ends_with(".service") {
                service.to_owned()
            } else {
                format!("{service}.service")
            };
            ensure!(controllable(manager, &name), "請指定單一、完整的服務名稱");
            let properties = std::iter::once("Id")
                .chain(std::iter::once("LoadState"))
                .chain(
                    RELATIONS
                        .iter()
                        .map(|&(_, _, prop)| prop)
                        .filter(|p| !p.is_empty()),
                )
                .collect::<Vec<_>>()
                .join(",");
            let mut command = manager_command("systemctl")?;
            command.args([
                "--no-pager",
                "--no-ask-password",
                "show",
                "--property",
                &properties,
                "--",
                &name,
            ]);
            let deadline = deadline
                .into_iter()
                .chain([Instant::now() + Duration::from_secs(4)])
                .min();
            let (status, bytes) =
                crate::process::bounded_output(&mut command, b"", stop, INPUT_LIMIT, deadline)?;
            // systemctl 對找不到的名稱仍可輸出 LoadState=not-found。
            let text = String::from_utf8(bytes).context("systemd 回傳非 UTF-8 文字")?;
            ensure!(
                status.success() || text.lines().any(|line| line == "LoadState=not-found"),
                "無法讀取 systemd 的單元屬性（{status}）"
            );
            let (name, entries) = systemd_entries(&text)?;
            Ok(report(manager, name, entries))
        }
        Manager::Busybox => anyhow::bail!("BusyBox init 未提供服務相依資料"),
    }
}

fn read_openrc_cache() -> Result<String> {
    let mut file = File::open(CACHE_PATH)?;
    let before = file.metadata()?;
    ensure!(
        before.is_file() && before.len() <= INPUT_LIMIT,
        "相依快取不是支援的檔案"
    );
    let mut text = String::new();
    (&mut file)
        .take(INPUT_LIMIT + 1)
        .read_to_string(&mut text)?;
    let after = file.metadata()?;
    ensure!(
        text.ends_with('\n')
            && text.len() as u64 == before.len()
            && before.len() == after.len()
            && before.modified()? == after.modified()?,
        "相依快取正在更新，請重新整理"
    );
    Ok(text)
}

fn openrc_entries<'a>(text: &'a str, target: &str) -> Result<Entries<'a>> {
    let mut selected_index = None;
    let mut known = false;
    let mut entries = Entries::new();
    // 快取使用 shell 指派語法。只擷取固定欄位，保留相依服務名稱的原始值。
    for line in text.lines() {
        let Some((index, key, name)) = line.strip_prefix("depinfo_").and_then(|line| {
            let (index, field) = line.split_once('_')?;
            let (key, value) = field.split_once('=')?;
            let name = value.strip_prefix('\'')?.strip_suffix('\'')?;
            (!index.is_empty() && index.bytes().all(|b| b.is_ascii_digit()) && valid_name(name))
                .then_some((index, key, name))
        }) else {
            continue;
        };
        if key == "service" {
            if name == target {
                selected_index = Some(index);
                known = true;
            } else {
                selected_index = None;
            }
            continue;
        }
        if selected_index != Some(index) {
            continue;
        }
        if let Some((field, number)) = key.rsplit_once('_')
            && !number.is_empty()
            && number.bytes().all(|b| b.is_ascii_digit())
            && let Some(&(kind, _, _)) = RELATIONS
                .iter()
                .find(|&&(_, raw, _)| !raw.is_empty() && raw == field)
        {
            entries.entry(kind).or_default().insert(name);
        }
    }
    ensure!(known, "OpenRC 相依快取中找不到指定的服務");
    Ok(entries)
}

fn systemd_entries(text: &str) -> Result<(&str, Entries<'_>)> {
    let mut entries = Entries::new();
    let mut name = None;
    let mut load = None;
    for (key, value) in text.lines().filter_map(|line| line.split_once('=')) {
        match key {
            "Id" => name = Some(value),
            "LoadState" => load = Some(value),
            _ => {
                if let Some(&(kind, _, _)) = RELATIONS
                    .iter()
                    .find(|&&(_, _, raw)| !raw.is_empty() && raw == key)
                {
                    entries.entry(kind).or_default().extend(
                        value
                            .split_ascii_whitespace()
                            .filter(|unit| valid_name(unit)),
                    );
                }
            }
        }
    }
    ensure!(
        load.is_some_and(|state| !state.is_empty() && state != "not-found"),
        "systemd 找不到指定的服務"
    );
    let name = name
        .filter(|name| controllable(Manager::Systemd, name))
        .context("systemd 回傳無效的服務名稱")?;
    Ok((name, entries))
}

fn report(manager: Manager, service: &str, mut entries: Entries<'_>) -> Dependencies {
    let mut remaining = ENTRY_LIMIT;
    let mut limited = false;
    let mut groups = Vec::new();
    for &(kind, _, _) in RELATIONS {
        let Some(units) = entries.remove(kind) else {
            continue;
        };
        limited |= units.len() > remaining;
        let units: Vec<_> = units
            .into_iter()
            .take(remaining)
            .map(str::to_owned)
            .collect();
        remaining -= units.len();
        if !units.is_empty() {
            groups.push(DependencyGroup { kind, units });
        }
    }
    Dependencies {
        manager,
        service: service.into(),
        groups,
        limited,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn openrc_groups_cached_direct_and_reverse_relationships_by_service_index() {
        let input = concat!(
            "depinfo_4_service='sshd'\n",
            "depinfo_4_ineed_2='net'\n",
            "depinfo_4_needsme_0='agenticos-console'\n",
            "depinfo_4_iuse_0='logger'\n",
            "depinfo_4_iuse_1='logger'\n",
            "depinfo_4_iafter_0='entropy'\n",
            "depinfo_4_broken_0='net'\n",
            "depinfo_5_ineed_0='other'\n",
            "depinfo_6_service='empty'\n",
            "depinfo_4_ineed_3='not-selected'\n",
        );
        let entries = openrc_entries(input, "sshd").unwrap();
        assert_eq!(entries["requires"], BTreeSet::from(["net"]));
        assert_eq!(
            entries["required_by"],
            BTreeSet::from(["agenticos-console"])
        );
        assert_eq!(entries["uses"], BTreeSet::from(["logger"]));
        assert_eq!(entries["after"], BTreeSet::from(["entropy"]));
        assert_eq!(entries["missing"], BTreeSet::from(["net"]));
        assert!(openrc_entries(input, "empty").unwrap().is_empty());
        assert!(openrc_entries(input, "absent").is_err());
    }

    #[test]
    fn systemd_separates_ordering_from_activation_and_keeps_non_service_units() {
        let (name, entries) = systemd_entries(
            "Id=sample.service\nLoadState=loaded\nRequires=net.service network.target\n\
            After=net.service syslog.socket\nWants=\nTriggeredBy=sample.timer\nConflicts=other.service\n",
        ).unwrap();
        assert_eq!(name, "sample.service");
        assert_eq!(
            entries["requires"],
            BTreeSet::from(["net.service", "network.target"])
        );
        assert_eq!(
            entries["after"],
            BTreeSet::from(["net.service", "syslog.socket"])
        );
        assert_eq!(entries["triggered_by"], BTreeSet::from(["sample.timer"]));
        assert!(systemd_entries("Id=missing.service\nLoadState=not-found\n").is_err());
    }

    #[test]
    fn result_is_bounded_without_marking_an_exact_fit_as_truncated() {
        let names: Vec<_> = (0..=ENTRY_LIMIT)
            .map(|i| format!("worker-{i}.service"))
            .collect();
        for total in [ENTRY_LIMIT, ENTRY_LIMIT + 1] {
            let text = names[..total].iter().map(String::as_str).collect();
            let data = report(
                Manager::Systemd,
                "example.service",
                BTreeMap::from([("after", text)]),
            );
            assert_eq!(data.groups[0].units.len(), ENTRY_LIMIT);
            assert_eq!(data.limited, total > ENTRY_LIMIT);
        }
    }
}
