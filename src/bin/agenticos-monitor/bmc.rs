use agenticos::monitor::{
    self, Metric, Protocol,
    bmc::{Entry, PowerAction, Query},
};
use anyhow::{Result, bail, ensure};
use serde_json::Value;
use std::{
    io::{self, Write},
    path::Path,
};

pub const USAGE: &str = "agenticos-monitor bmc protocols [--json]\n\
agenticos-monitor bmc NAME power|boot|events|hardware|firmware|network [--json|--json-lines]\n\
agenticos-monitor bmc NAME resource REDFISH_URI [--json]\n\
agenticos-monitor bmc NAME power on|shutdown|off|restart|reset|cycle [REDFISH_SYSTEM_URI] [--json]";

pub fn run(args: &[String], directory: &Path) -> Result<()> {
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    match args.as_slice() {
        ["agent-list", offset] => {
            println!("{}", monitor::bmc::agent::list(directory, offset.parse()?)?);
            return Ok(());
        }
        ["agent-read", target, view, offset] => {
            println!(
                "{}",
                monitor::bmc::agent::read(directory, target, view, offset.parse()?)?
            );
            return Ok(());
        }
        [name, operation, "--ui-events"] => return ui_events(directory, name, query(operation)?),
        _ => {}
    }
    if matches!(args.as_slice(), [] | ["--help"] | ["-h"]) {
        println!("{USAGE}");
        return Ok(());
    }
    let (format, args) = match args.split_last() {
        Some((&flag @ ("--json" | "--json-lines"), rest)) => (flag, rest),
        _ => ("", args.as_slice()),
    };
    let mut output = io::stdout().lock();
    if args == ["protocols"] {
        ensure!(format != "--json-lines", "{USAGE}");
        let rows = [
            ("ipmi", Protocol::Ipmi.enabled()?),
            ("redfish", Protocol::Redfish.enabled()?),
        ];
        if format == "--json" {
            serde_json::to_writer(
                &mut output,
                &rows
                    .into_iter()
                    .collect::<std::collections::BTreeMap<_, _>>(),
            )?;
            writeln!(output)?;
        } else {
            for (name, enabled) in rows {
                writeln!(
                    output,
                    "{name}\t{}",
                    if enabled { "enabled" } else { "disabled" }
                )?;
            }
        }
        return Ok(());
    }
    let [name, operation, tail @ ..] = args else {
        bail!("{USAGE}")
    };
    let target = monitor::load(directory, name)?;
    match (*operation, tail) {
        ("resource", [uri]) if format != "--json-lines" => {
            let data = target.redfish_resource(uri)?;
            if format == "--json" {
                serde_json::to_writer(&mut output, &data)?;
            } else {
                serde_json::to_writer_pretty(&mut output, &data)?;
            }
            writeln!(output)?;
        }
        ("power", [action] | [action, _]) if format != "--json-lines" => {
            let action = match *action {
                "on" => PowerAction::On,
                "shutdown" => PowerAction::GracefulShutdown,
                "off" => PowerAction::ForceOff,
                "restart" => PowerAction::GracefulRestart,
                "reset" => PowerAction::ForceRestart,
                "cycle" => PowerAction::PowerCycle,
                _ => bail!("{USAGE}"),
            };
            let receipt = target.bmc_power(action, tail.get(1).copied())?;
            if format == "--json" {
                serde_json::to_writer(&mut output, &receipt)?;
                writeln!(output)?;
            } else {
                writeln!(output, "已送出電源指令")?;
                if let Some(uri) = receipt.task_uri {
                    writeln!(output, "{uri}")?;
                }
            }
        }
        (_, []) => {
            let query = query(operation)?;
            let mut streamed = Ok(());
            let report = target.bmc_query(query, |entry| {
                if format == "--json-lines" && streamed.is_ok() {
                    streamed = write_row(&mut output, entry);
                }
            })?;
            streamed?;
            if format == "--json" {
                serde_json::to_writer(&mut output, &report)?;
                writeln!(output)?;
            } else {
                if format != "--json-lines" {
                    for entry in &report.entries {
                        writeln!(
                            output,
                            "{} {}",
                            entry.kind,
                            entry.uri.as_deref().unwrap_or("")
                        )?;
                        if let Some(lines) = entry.data["lines"].as_array() {
                            for line in lines.iter().filter_map(|value| value.as_str()) {
                                writeln!(output, "{}", super::clean(line))?;
                            }
                        } else {
                            serde_json::to_writer_pretty(&mut output, &entry.data)?;
                            writeln!(output)?;
                        }
                    }
                }
                for notice in report.notices {
                    eprintln!("{}", super::clean(&notice));
                }
            }
        }
        _ => bail!("{USAGE}"),
    }
    output.flush()?;
    Ok(())
}

fn query(operation: &str) -> Result<Query> {
    Ok(match operation {
        "power" => Query::Power,
        "boot" => Query::Boot,
        "events" => Query::Events,
        "hardware" => Query::Hardware,
        "firmware" => Query::Firmware,
        "network" => Query::Network,
        _ => bail!("{USAGE}"),
    })
}

fn ui_events(directory: &Path, name: &str, query: Query) -> Result<()> {
    super::ui_sources(directory)?;
    let target = monitor::load(directory, name)?;
    if !target.protocol.enabled()? {
        println!("ERR\tbmc_disabled");
        return Ok(());
    }
    println!("BEGIN\tbmc");
    io::stdout().flush()?;
    let mut rows = DisplayRows::default();
    let result = target.bmc_query(query, |entry| {
        rows.entry(entry);
        let _ = io::stdout().flush();
    });
    match result {
        Ok(report) => {
            for notice in report.notices {
                rows.row("notice", target.protocol.name(), &notice);
            }
            if rows.limited {
                super::ui_metric(
                    &Metric::text("bmc_limit", "", "", ""),
                    true,
                    Some(rows.count),
                );
            }
            println!("END");
        }
        Err(_) if !target.protocol.enabled()? => println!("ERR\tbmc_disabled"),
        Err(_) if rows.count > 0 => {
            super::ui_metric(
                &Metric::text("bmc_partial", "", "", ""),
                true,
                Some(rows.count),
            );
            println!("END");
        }
        Err(_) => println!("ERR\tbmc_unavailable"),
    }
    io::stdout().flush()?;
    Ok(())
}

#[derive(Default)]
struct DisplayRows {
    count: usize,
    limited: bool,
}

impl DisplayRows {
    const LIMIT: usize = 512;
    const FIELD_BYTES: usize = 119; // 對應活動監視器每一列的文字欄位。

    fn row(&mut self, key: &str, label: &str, mut text: &str) {
        let label = super::clean(fit_field(label, Self::FIELD_BYTES));
        if text.is_empty() {
            return;
        }
        while !text.is_empty() {
            if self.count == Self::LIMIT {
                self.limited = true;
                return;
            }
            let part = fit_field(text, Self::FIELD_BYTES);
            let row = Metric::text(key, &label, &super::clean(part), "");
            super::ui_metric(&row, true, Some(self.count));
            self.count += 1;
            text = &text[part.len()..];
        }
    }

    fn field(&mut self, source: &str, field: &str, value: &Value) {
        let label = format!("{} · {field}", fit_field(source, 72));
        match value {
            Value::String(text) => self.row("bmc_record", &label, text),
            Value::Bool(_) | Value::Number(_) => self.row("bmc_record", &label, &value.to_string()),
            _ => {}
        }
    }

    fn entry(&mut self, entry: &Entry) {
        let data = &entry.data;
        if let Some(lines) = data["lines"].as_array() {
            for line in lines
                .iter()
                .filter_map(Value::as_str)
                .map(str::trim)
                .filter(|s| !s.is_empty())
            {
                if matches!(entry.kind, "events" | "log-service") && line.contains('|') {
                    self.row("bmc_record", "SEL", line);
                } else if let Some((name, value)) = line.split_once(':') {
                    self.row("bmc_record", name.trim(), value.trim());
                } else {
                    self.row("bmc_record", entry.kind, line);
                }
            }
            return;
        }
        let name = data["Name"]
            .as_str()
            .or_else(|| data["Id"].as_str())
            .unwrap_or(entry.kind);
        if entry.kind == "event" {
            let when = data["Created"].as_str().unwrap_or(name);
            let severity = data["Severity"].as_str().unwrap_or("");
            if let Some(message) = data["Message"]
                .as_str()
                .or_else(|| data["MessageId"].as_str())
            {
                self.row("bmc_record", &format!("{when} {severity}"), message);
                return;
            }
        }
        for property in [
            "Name",
            "Model",
            "Manufacturer",
            "SerialNumber",
            "PartNumber",
            "PowerState",
            "FirmwareVersion",
            "Version",
            "BiosVersion",
            "CapacityBytes",
            "CapacityMiB",
            "TotalCores",
            "TotalThreads",
            "Socket",
            "OperatingSpeedMhz",
            "SpeedMbps",
            "LinkStatus",
            "InterfaceEnabled",
            "MACAddress",
            "DateTime",
            "Severity",
            "MessageId",
        ] {
            self.field(name, property, &data[property]);
        }
        for (group, keys) in [
            ("Status", &["State", "Health", "HealthRollup"][..]),
            (
                "Boot",
                &[
                    "BootSourceOverrideEnabled",
                    "BootSourceOverrideTarget",
                    "BootSourceOverrideMode",
                ][..],
            ),
        ] {
            for &property in keys {
                self.field(name, property, &data[group][property]);
            }
        }
        for family in ["IPv4Addresses", "IPv6Addresses"] {
            for item in data[family].as_array().into_iter().flatten() {
                self.field(name, family, &item["Address"]);
            }
        }
    }
}

fn fit_field(value: &str, bytes: usize) -> &str {
    let mut end = value.len().min(bytes);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    &value[..end]
}

fn write_row(output: &mut impl Write, row: &Entry) -> Result<()> {
    serde_json::to_writer(&mut *output, row)?;
    writeln!(output)?;
    output.flush()?;
    Ok(())
}
