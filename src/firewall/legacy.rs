//! 使用 xtables 的舊核心。每個位址族各自提交，保留其他 filter 規則。
use super::{Allowance, Blocked, command_output, executable};
use anyhow::{Context, Result, ensure};
use std::{collections::BTreeSet, fmt::Write as _, path::PathBuf, process::Command};

const CHAIN: &str = "AOS_FIREWALL_INPUT";
const HOOK: &str = "-m comment --comment agenticos-firewall -j AOS_FIREWALL_INPUT";
const DROP: &str = "-m comment --comment agenticos-firewall -j DROP";

fn managed_drop(rule: &str) -> bool {
    rule == DROP || rule == "-m comment --comment \"agenticos-firewall\" -j DROP"
}

struct Family {
    save: PathBuf,
    restore: PathBuf,
}

#[derive(Default)]
pub(super) struct Chain {
    present: bool,
    hooks: Vec<usize>,
    rules: Vec<String>,
    blocked: Option<Blocked>,
}

impl PartialEq for Chain {
    fn eq(&self, other: &Self) -> bool {
        self.present == other.present && self.hooks == other.hooks && self.rules == other.rules
    }
}

impl Chain {
    pub(super) fn managed(&self) -> bool {
        !self.hooks.is_empty() || self.rules.iter().any(|rule| managed_drop(rule))
    }

    pub(super) fn active(&self) -> bool {
        self.present
            && self.hooks == [1]
            && self.rules.last().is_some_and(|rule| managed_drop(rule))
    }

    pub(super) fn blocked(&self) -> Option<Blocked> {
        self.blocked
    }
}

impl Family {
    fn new(prefix: &str) -> Option<Self> {
        Some(Self {
            save: executable(&format!("{prefix}-legacy-save"))?,
            restore: executable(&format!("{prefix}-legacy-restore"))?,
        })
    }

    fn read(&self) -> Result<Chain> {
        const DECLARATION: &str = ":AOS_FIREWALL_INPUT ";
        const RULE: &str = "-A AOS_FIREWALL_INPUT ";
        let output = command_output(Command::new(&self.save).args(["-c", "-t", "filter"]))?;
        let output = std::str::from_utf8(&output)?;
        ensure!(
            output.lines().any(|line| line == "*filter"),
            "舊式核心 filter 表格無法使用"
        );
        let mut input_position = 0;
        let mut state = Chain::default();
        for line in output.lines() {
            let (count, line) = line
                .strip_prefix('[')
                .and_then(|line| line.split_once("] "))
                .map_or((None, line), |(count, rule)| (count.split_once(':'), rule));
            if line.starts_with(DECLARATION) {
                state.present = true;
            } else if let Some(rule) = line.strip_prefix(RULE) {
                state.rules.push(rule.to_owned());
                state.blocked =
                    count
                        .filter(|_| managed_drop(rule))
                        .and_then(|(packets, bytes)| {
                            Some(Blocked {
                                packets: packets.parse().ok()?,
                                bytes: bytes.parse().ok()?,
                            })
                        });
            } else if let Some(rule) = line.strip_prefix("-A INPUT ") {
                input_position += 1;
                if rule == HOOK
                    || rule == "-m comment --comment \"agenticos-firewall\" -j AOS_FIREWALL_INPUT"
                {
                    state.hooks.push(input_position);
                }
            }
        }
        ensure!(
            !state.present || state.managed(),
            "核心已存在同名的防火牆鏈，無法確認它屬於 AgenticOS"
        );
        Ok(state)
    }

    fn restore(&self, previous: &Chain, next: &Chain, test: bool) -> Result<()> {
        if previous == next {
            return Ok(());
        }
        let mut body = String::from("*filter\n");
        if next.present {
            writeln!(body, ":{CHAIN} - [0:0]")?;
        }
        for _ in &previous.hooks {
            writeln!(body, "-D INPUT {HOOK}")?;
        }
        if next.present {
            for rule in &next.rules {
                writeln!(body, "-A {CHAIN} {rule}")?;
            }
            for position in &next.hooks {
                writeln!(body, "-I INPUT {position} {HOOK}")?;
            }
        } else if previous.present {
            writeln!(body, "-F {CHAIN}\n-X {CHAIN}")?;
        }
        body.push_str("COMMIT\n");
        let mut command = Command::new(&self.restore);
        command
            .args(["--wait", "1", "--noflush"])
            .env("LC_ALL", "C");
        if test {
            command.arg("--test");
        }
        let (status, _) = crate::process::bounded_output(
            &mut command,
            body.as_bytes(),
            None,
            4096,
            Some(super::deadline()),
        )?;
        ensure!(
            status.success(),
            "{} 無法套用 AgenticOS 防火牆規則",
            self.restore.display()
        );
        Ok(())
    }
}

pub(super) struct Legacy {
    v4: Family,
    v6: Family,
}

impl Legacy {
    pub(super) fn new() -> Option<Self> {
        Some(Self {
            v4: Family::new("iptables")?,
            v6: Family::new("ip6tables")?,
        })
    }

    pub(super) fn snapshot(&self) -> Result<[Chain; 2]> {
        Ok([self.v4.read()?, self.v6.read()?])
    }

    pub(super) fn apply(
        &self,
        enabled: bool,
        rules: &BTreeSet<Allowance>,
        test: bool,
    ) -> Result<()> {
        let previous_v4 = self.v4.read()?;
        let previous_v6 = self.v6.read()?;
        let next_v4 = desired(enabled, rules, true);
        let next_v6 = desired(enabled, rules, false);
        self.v4.restore(&previous_v4, &next_v4, true)?;
        self.v6.restore(&previous_v6, &next_v6, true)?;
        if test {
            return Ok(());
        }
        self.v4.restore(&previous_v4, &next_v4, false)?;
        if let Err(error) = self.v6.restore(&previous_v6, &next_v6, false) {
            let current_v4 = self.v4.read()?;
            self.v4
                .restore(&current_v4, &previous_v4, false)
                .with_context(|| format!("IPv6 套用失敗，原 IPv4 規則也無法還原：{error}"))?;
            return Err(error).context("IPv6 套用失敗，已還原原 IPv4 規則");
        }
        Ok(())
    }
}

fn desired(enabled: bool, rules: &BTreeSet<Allowance>, v4: bool) -> Chain {
    if !enabled {
        return Chain::default();
    }
    // RETURN 讓現有 INPUT 規則仍可拒絕流量，最後的 DROP 只擋未列入放行的封包。
    let mut commands = vec![
        "-i lo -j RETURN".into(),
        "-m conntrack --ctstate INVALID -j DROP".into(),
        "-m conntrack --ctstate RELATED,ESTABLISHED -j RETURN".into(),
    ];
    commands.extend(
        if v4 {
            [
                "-p icmp -j RETURN",
                "-p udp -m udp --sport 67 --dport 68 -j RETURN",
            ]
        } else {
            [
                "-p ipv6-icmp -j RETURN",
                "-s fe80::/10 -p udp -m udp --sport 547 --dport 546 -j RETURN",
            ]
        }
        .map(str::to_owned),
    );
    for rule in rules {
        if rule
            .source
            .is_some_and(|source| source.address.is_ipv4() != v4)
            || rule
                .destination
                .is_some_and(|destination| destination.is_ipv4() != v4)
        {
            continue;
        }
        let mut command = String::new();
        if let Some(source) = rule.source {
            write!(command, "-s {source} ").unwrap();
        }
        if let Some(destination) = rule.destination.filter(|address| !address.is_unspecified()) {
            write!(command, "-d {destination} ").unwrap();
        }
        if let Some(name) = &rule.interface {
            write!(command, "-i {name} ").unwrap();
        }
        write!(
            command,
            "-p {0} -m {0} --dport {1} -m comment --comment {2} -j RETURN",
            rule.protocol,
            rule.ports(':'),
            rule.service
        )
        .unwrap();
        commands.push(command);
    }
    commands.push(DROP.into());
    Chain {
        present: true,
        hooks: vec![1],
        rules: commands,
        blocked: None,
    }
}
