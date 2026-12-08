//! 提供給 Agent 的固定查詢和精簡資料，不傳遞控制器設定或原始 HTTP 回應。
use super::{Query, Target};
use crate::monitor::{Protocol, load, targets, valid_name};
use anyhow::{Result, bail, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use serde_json::{Map, Value, json};
use std::{io, path::Path};

pub const VIEWS: [&str; 8] = [
    "sensors",
    "inventory",
    "power",
    "events",
    "boot",
    "firmware",
    "hardware",
    "network",
];
const PAGE_SIZE: usize = 24;
const TEXT_BYTES: usize = 192;

pub fn list(directory: &Path, offset: usize) -> Result<Value> {
    let mut page = Page::at(offset);
    let ipmi = Protocol::Ipmi.enabled()?;
    let redfish = Protocol::Redfish.enabled()?;
    let mut unavailable = 0;
    for name in targets(directory)? {
        if let Ok(target) = load(directory, &name) {
            let enabled = match target.protocol {
                Protocol::Ipmi => ipmi,
                Protocol::Redfish => redfish,
            };
            page.record(
                || json!({ "controller": name, "protocol": target.protocol, "enabled": enabled }),
            );
        } else {
            unavailable += 1;
        }
    }
    let next_offset = page.next();
    Ok(json!({
        "controllers": page.rows, "next_offset": next_offset, "unavailable_count": unavailable,
        "protocols": { "ipmi": ipmi, "redfish": redfish },
    }))
}

pub fn read(directory: &Path, name: &str, view: &str, offset: usize) -> Result<Value> {
    let query = match view {
        "sensors" | "inventory" => None,
        "power" => Some(Query::Power),
        "events" => Some(Query::Events),
        "boot" => Some(Query::Boot),
        "firmware" => Some(Query::Firmware),
        "hardware" => Some(Query::Hardware),
        "network" => Some(Query::Network),
        _ => bail!("此查詢不適用於管理控制器工具"),
    };
    ensure!(valid_name(name), "請指定已登錄的控制器名稱");
    let target = match load(directory, name) {
        Ok(target) => target,
        Err(error) => {
            let missing = error
                .downcast_ref::<io::Error>()
                .is_some_and(|err| err.kind() == io::ErrorKind::NotFound);
            let reason = if missing {
                "not_registered"
            } else {
                "unavailable"
            };
            return Ok(json!({
                "controller": name, "view": view, "status": reason,
                "error": reason, "execution_state": "not_dispatched",
            }));
        }
    };
    if !target.protocol.enabled()? {
        return Ok(json!({
            "controller": name, "protocol": target.protocol, "view": view, "status": "disabled",
            "error": "disabled", "execution_state": "not_dispatched",
        }));
    }

    let clean = Redact::new(&target);
    let mut page = Page::at(offset);
    let result = if let Some(query) = query {
        target
            .bmc_query(query, |entry| {
                if let Some(lines) = entry.data["lines"].as_array() {
                    if let Some(state) = entry.data["state"].as_str() {
                        page.record(|| json!({"kind": entry.kind, "state": clean.text(state)}));
                    } else {
                        for line in lines
                            .iter()
                            .filter_map(Value::as_str)
                            .filter(|s| !s.trim().is_empty())
                        {
                            page.record(|| json!({"kind": entry.kind, "text": clean.text(line)}));
                        }
                    }
                } else {
                    page.record(
                        || json!({"kind": entry.kind, "data": clean.properties(&entry.data)}),
                    );
                }
            })
            .map(|report| report.notices.len())
    } else {
        let mut notices = 0;
        let metrics = if view == "inventory" {
            target.inventory()
        } else {
            target.read()
        };
        metrics.map(|metrics| {
            for mut row in metrics {
                if row.key == "notice" {
                    notices += 1;
                    continue;
                }
                page.record(|| {
                    row.label = clean.text(&row.label);
                    row.value = clean.text(&row.value);
                    row.unit = clean.text(&row.unit);
                    json!(row)
                });
            }
            notices
        })
    };
    let Ok(notices) = result else {
        let status = if target.protocol.enabled()? {
            "unavailable"
        } else {
            "disabled"
        };
        return Ok(json!({
            "controller": name, "protocol": target.protocol, "view": view, "status": status,
            "error": status,
        }));
    };
    let next_offset = page.next();
    Ok(json!({
        "controller": name, "protocol": target.protocol, "view": view, "status": "ok",
        "entries": page.rows, "next_offset": next_offset, "notice_count": notices,
    }))
}

struct Page {
    offset: usize,
    count: usize,
    rows: Vec<Value>,
}
impl Page {
    fn at(offset: usize) -> Self {
        Self {
            offset,
            count: 0,
            rows: Vec::new(),
        }
    }
    fn record(&mut self, row: impl FnOnce() -> Value) {
        if self.count >= self.offset && self.rows.len() < PAGE_SIZE {
            self.rows.push(row());
        }
        self.count += 1;
    }
    fn next(&self) -> Option<usize> {
        let offset = self.offset.saturating_add(self.rows.len());
        (offset < self.count).then_some(offset)
    }
}

struct Redact<'a> {
    secret: &'a str,
    username: &'a str,
    endpoint: &'a str,
    host: Option<String>,
    authorization: String,
}
impl<'a> Redact<'a> {
    fn new(target: &'a Target) -> Self {
        Self {
            secret: &target.password,
            username: &target.username,
            endpoint: &target.endpoint,
            host: target
                .url()
                .ok()
                .and_then(|url| url.host_str().map(str::to_owned)),
            authorization: STANDARD.encode(format!("{}:{}", target.username, target.password)),
        }
    }
    fn text(&self, mut text: &str) -> String {
        const HIDDEN: &str = "[已隱藏]";
        let sensitive = [
            self.authorization.as_str(),
            self.secret,
            self.username,
            self.endpoint,
            self.host.as_deref().unwrap_or_default(),
        ];
        let mut result = String::with_capacity(text.len().min(TEXT_BYTES));
        while let Some(c) = text.chars().next() {
            if let Some(secret) = sensitive
                .iter()
                .filter(|&&s| !s.is_empty() && text.starts_with(s))
                .max_by_key(|s| s.len())
            {
                if result.len() + HIDDEN.len() > TEXT_BYTES {
                    break;
                }
                result.push_str(HIDDEN);
                text = &text[secret.len()..];
            } else {
                let visible = if c.is_control() { ' ' } else { c };
                if result.len() + visible.len_utf8() > TEXT_BYTES {
                    break;
                }
                result.push(visible);
                text = &text[c.len_utf8()..];
            }
        }
        result
    }
    fn fields(&self, source: &Value, fields: &[&str]) -> Map<String, Value> {
        fields
            .iter()
            .filter_map(|&field| {
                let value = source.get(field)?;
                let output = match value {
                    Value::String(text) => Value::String(self.text(text)),
                    Value::Bool(_) | Value::Number(_) => value.clone(),
                    _ => return None,
                };
                Some((field.to_owned(), output))
            })
            .collect()
    }
    fn properties(&self, source: &Value) -> Value {
        let mut output = self.fields(
            source,
            &[
                "Id",
                "Name",
                "Manufacturer",
                "Model",
                "Version",
                "FirmwareVersion",
                "BiosVersion",
                "ManagerType",
                "ChassisType",
                "PowerState",
                "Severity",
                "Created",
                "MessageId",
                "Message",
                "Resolved",
                "CapacityBytes",
                "CapacityMiB",
                "Socket",
                "TotalCores",
                "TotalThreads",
                "OperatingSpeedMhz",
                "SpeedMbps",
                "LinkStatus",
                "InterfaceEnabled",
            ],
        );
        for (group, fields) in [
            ("Status", &["Health", "HealthRollup", "State"][..]),
            (
                "Boot",
                &[
                    "BootSourceOverrideEnabled",
                    "BootSourceOverrideTarget",
                    "BootSourceOverrideMode",
                ][..],
            ),
        ] {
            let nested = self.fields(&source[group], fields);
            if !nested.is_empty() {
                output.insert(group.to_owned(), Value::Object(nested));
            }
        }
        Value::Object(output)
    }
}
