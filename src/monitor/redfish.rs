use super::bmc::{Entry, PowerAction, PowerReceipt, Query, Report};
use super::{LIMITS, Metric, MetricRows, Target};
use anyhow::{Context, Result, bail, ensure};
use reqwest::{
    Certificate, Method, StatusCode,
    blocking::{Client, RequestBuilder},
    redirect::Policy,
};
use serde_json::Value;
use std::{
    collections::{HashMap, HashSet},
    io::Read,
    time::{Duration, Instant},
};
use url::Url;

struct Resource {
    url: Url,
    data: Value,
    addressed: bool,
}
struct Service<'a> {
    base: Url,
    client: Client,
    auth: &'a Target,
    until: Instant,
    requests: usize,
    bytes_left: u64,
    exhausted: bool,
    notices: Vec<Metric>,
}

impl Service<'_> {
    fn resolve(&self, source: &Url, link: &str) -> Result<Url> {
        let url = source.join(link)?;
        ensure!(
            url.origin() == self.base.origin()
                && (url.path().starts_with("/redfish/v1/") || url.path() == "/redfish/v1")
                && url.username().is_empty()
                && url.password().is_none()
                && url.fragment().is_none(),
            "Redfish 連結離開已登錄的管理端點"
        );
        Ok(url)
    }
    fn get(&mut self, url: Url, optional: bool) -> Result<Option<Resource>> {
        let remaining = self.until.saturating_duration_since(Instant::now());
        if self.requests >= 160 || self.bytes_left == 0 || remaining.is_zero() {
            return self.limited(optional);
        }
        self.requests += 1;
        let response = self.request(Method::GET, url.clone(), remaining)?.send();
        let res = match response {
            Err(e) if optional && e.is_timeout() => {
                self.notices
                    .push(Metric::text("notice", url.path(), "讀取逾時", ""));
                return Ok(None);
            }
            other => other?,
        };
        let code = res.status().as_u16();
        if optional && matches!(code, 403 | 404 | 410) {
            self.notices.push(Metric::text(
                "notice",
                url.path(),
                &format!("HTTP {code}"),
                "",
            ));
            return Ok(None);
        }
        if code == 401 {
            bail!("Redfish 未接受登入憑證 (HTTP 401)");
        }
        ensure!(res.status().is_success(), "Redfish HTTP {code}");
        let mut bytes = vec![];
        res.take(self.bytes_left.min(1048576) + 1)
            .read_to_end(&mut bytes)?;
        ensure!(bytes.len() <= 1048576, "Redfish 回應超出限制");
        if bytes.len() as u64 > self.bytes_left {
            self.bytes_left = 0;
            return self.limited(optional);
        }
        self.bytes_left -= bytes.len() as u64;
        Ok(Some(Resource {
            url,
            data: serde_json::from_slice(&bytes)?,
            addressed: true,
        }))
    }
    fn limited(&mut self, optional: bool) -> Result<Option<Resource>> {
        ensure!(optional, "Redfish 讀取已達上限");
        if !self.exhausted {
            self.notices.push(Metric::text(
                "notice",
                "Redfish",
                "讀取已達上限，僅顯示已取得的資料",
                "",
            ));
            self.exhausted = true;
        }
        Ok(None)
    }
    fn request(&self, method: Method, url: Url, remaining: Duration) -> Result<RequestBuilder> {
        self.auth.protocol.check_enabled()?;
        Ok(self
            .client
            .request(method, url)
            .timeout(remaining.min(Duration::from_secs(6)))
            .basic_auth(&self.auth.username, Some(&self.auth.password))
            .header("Accept", "application/json"))
    }
    fn child(&mut self, parent: &Resource, name: &str) -> Result<Option<Resource>> {
        let Some(link) = parent.data[name]["@odata.id"].as_str() else {
            return Ok(None);
        };
        self.get(self.resolve(&parent.url, link)?, true)
    }
    fn visit_collection(
        &mut self,
        parent: &Resource,
        name: &str,
        mut visit: impl FnMut(&mut Self, Resource) -> Result<()>,
    ) -> Result<()> {
        let Some(mut page) = self.child(parent, name)? else {
            return Ok(());
        };
        let mut pages = HashSet::new();
        let mut ids = HashSet::new();
        loop {
            ensure!(pages.insert(page.url.clone()), "Redfish 集合分頁形成循環");
            for m in page.data["Members"]
                .as_array()
                .context("Redfish 集合缺少 Members")?
            {
                let id = m["@odata.id"]
                    .as_str()
                    .map(|s| self.resolve(&page.url, s))
                    .transpose()?;
                if let Some(url) = &id
                    && !ids.insert(url.clone())
                {
                    continue;
                }
                let expanded = m.as_object().is_some_and(|obj| {
                    obj.keys().any(|k| {
                        !k.starts_with('@') && !matches!(k.as_str(), "Id" | "Name" | "Description")
                    })
                });
                if expanded || id.is_none() {
                    visit(
                        self,
                        Resource {
                            addressed: id.is_some(),
                            url: id.unwrap_or_else(|| page.url.clone()),
                            data: m.clone(),
                        },
                    )?;
                } else if let Some(url) = id
                    && let Some(item) = self.get(url, true)?
                {
                    visit(self, item)?;
                }
            }
            let Some(link) = page.data["Members@odata.nextLink"].as_str() else {
                break;
            };
            let next = self.resolve(&page.url, link)?;
            ensure!(!pages.contains(&next), "Redfish 集合分頁形成循環");
            let Some(next_page) = self.get(next, true)? else {
                break;
            };
            page = next_page;
        }
        Ok(())
    }
}

impl<'a> Service<'a> {
    fn new(t: &'a Target) -> Result<Self> {
        let mut builder = Client::builder()
            .https_only(true)
            .redirect(Policy::none())
            .no_proxy()
            .connect_timeout(Duration::from_secs(4));
        if let Some(pem) = &t.ca_pem {
            let certs = Certificate::from_pem_bundle(pem.as_bytes())?;
            ensure!(!certs.is_empty(), "CA 檔案缺少 PEM 憑證");
            for cert in certs {
                builder = builder.add_root_certificate(cert);
            }
        }
        Ok(Self {
            base: t.url()?.join("/redfish/v1/")?,
            client: builder.build()?,
            auth: t,
            until: Instant::now() + Duration::from_secs(35),
            requests: 0,
            bytes_left: 8 * 1024 * 1024,
            exhausted: false,
            notices: vec![],
        })
    }

    fn root(&mut self) -> Result<Resource> {
        self.get(self.base.clone(), false)?
            .context("Redfish 服務根目錄無法讀取")
    }
}

pub(super) fn query(t: &Target, query: Query, mut visit: impl FnMut(&Entry)) -> Result<Report> {
    let mut service = Service::new(t)?;
    let root = service.root()?;
    let mut result = Report::default();
    let mut seen = HashSet::new();
    let mut add = |kind: &'static str, item: Resource| {
        if item.addressed && !seen.insert((kind, item.url.clone())) {
            return;
        }
        let entry = Entry {
            kind,
            uri: item
                .addressed
                .then(|| item.url[url::Position::BeforePath..].to_owned()),
            data: item.data,
        };
        visit(&entry);
        result.entries.push(entry);
    };
    if matches!(query, Query::Firmware)
        && let Some(update) = service.child(&root, "UpdateService")?
    {
        for (property, kind) in [
            ("FirmwareInventory", "firmware"),
            ("SoftwareInventory", "software"),
        ] {
            service.visit_collection(&update, property, |_, item| {
                add(kind, item);
                Ok(())
            })?;
        }
    }
    for (scope, kind) in [
        ("Systems", "system"),
        ("Chassis", "chassis"),
        ("Managers", "manager"),
    ] {
        if matches!(query, Query::Power | Query::Boot) && scope != "Systems"
            || matches!(query, Query::Firmware) && scope != "Managers"
        {
            continue;
        }
        service.visit_collection(&root, scope, |service, resource| {
            match query {
                Query::Power | Query::Boot => {
                    let m = &resource.data;
                    let (kind, fields) = if matches!(query, Query::Power) {
                        ("power", &["Id", "Name", "PowerState", "Status"][..])
                    } else {
                        ("boot", &["Id", "Name", "Boot", "Bios", "BiosVersion"][..])
                    };
                    let data = fields
                        .iter()
                        .filter_map(|&key| m.get(key).map(|value| (key.to_owned(), value.clone())))
                        .collect::<serde_json::Map<_, _>>();
                    add(
                        kind,
                        Resource {
                            data: Value::Object(data),
                            ..resource
                        },
                    );
                }
                Query::Firmware => add(kind, resource),
                Query::Events => {
                    service.visit_collection(&resource, "LogServices", |service, log| {
                        service.visit_collection(&log, "Entries", |_, entry| {
                            add("event", entry);
                            Ok(())
                        })?;
                        add("log-service", log);
                        Ok(())
                    })?;
                }
                Query::Network | Query::Hardware => {
                    let collections = if matches!(query, Query::Network) {
                        &[
                            ("EthernetInterfaces", "ethernet-interface"),
                            ("NetworkInterfaces", "network-interface"),
                            ("NetworkAdapters", "network-adapter"),
                        ][..]
                    } else {
                        &[
                            ("Processors", "processor"),
                            ("Memory", "memory"),
                            ("Storage", "storage"),
                            ("PCIeDevices", "pcie-device"),
                        ][..]
                    };
                    for &(property, kind) in collections {
                        service.visit_collection(&resource, property, |service, item| {
                            if kind == "storage" {
                                service.visit_collection(
                                    &item,
                                    "Controllers",
                                    |_, controller| {
                                        add("storage-controller", controller);
                                        Ok(())
                                    },
                                )?;
                                for link in item.data["Drives"].as_array().into_iter().flatten() {
                                    if let Some(uri) = link["@odata.id"].as_str()
                                        && let Some(drive) =
                                            service.get(service.resolve(&item.url, uri)?, true)?
                                    {
                                        add("drive", drive);
                                    }
                                }
                            }
                            add(kind, item);
                            Ok(())
                        })?;
                    }
                    if matches!(query, Query::Hardware) {
                        add(kind, resource);
                    }
                }
            }
            Ok(())
        })?;
    }
    result.notices = service
        .notices
        .into_iter()
        .map(|notice| format!("{} · {}", notice.label, notice.value))
        .collect();
    if result.entries.is_empty() && result.notices.is_empty() {
        result.notices.push("控制器未回傳此類資源".into());
    }
    Ok(result)
}

pub(super) fn resource(t: &Target, uri: &str) -> Result<Value> {
    let mut service = Service::new(t)?;
    let url = service.resolve(&service.base, uri)?;
    Ok(service
        .get(url, false)?
        .context("Redfish 資源無法讀取")?
        .data)
}

pub(super) fn power(t: &Target, action: PowerAction, uri: &str) -> Result<PowerReceipt> {
    let mut service = Service::new(t)?;
    let url = service.resolve(&service.base, uri)?;
    ensure!(
        url.query().is_none()
            && url
                .path()
                .trim_end_matches('/')
                .strip_prefix("/redfish/v1/Systems/")
                .is_some_and(|id| !id.is_empty() && !id.contains('/')),
        "請指定單一 ComputerSystem 資源 URI"
    );
    let system = service
        .get(url, false)?
        .context("Redfish 系統資源無法讀取")?;
    let reset = &system.data["Actions"]["#ComputerSystem.Reset"];
    let endpoint = service.resolve(
        &system.url,
        reset["target"].as_str().context("系統未公布電源動作")?,
    )?;
    let reset_type = match action {
        PowerAction::On => "On",
        PowerAction::GracefulShutdown => "GracefulShutdown",
        PowerAction::ForceOff => "ForceOff",
        PowerAction::GracefulRestart => "GracefulRestart",
        PowerAction::ForceRestart => "ForceRestart",
        PowerAction::PowerCycle => "PowerCycle",
    };
    let action_info = if let Some(link) = reset["@Redfish.ActionInfo"].as_str() {
        service.get(service.resolve(&system.url, link)?, true)?
    } else {
        None
    };
    let allowed = reset["ResetType@Redfish.AllowableValues"]
        .as_array()
        .or_else(|| {
            action_info.as_ref()?.data["Parameters"]
                .as_array()?
                .iter()
                .find(|value| value["Name"] == "ResetType")?["AllowableValues"]
                .as_array()
        });
    ensure!(
        allowed.is_none_or(|values| values.iter().any(|value| value == reset_type)),
        "此系統未支援 {reset_type}"
    );
    let response = service
        .request(Method::POST, endpoint.clone(), Duration::from_secs(6))?
        .json(&serde_json::json!({ "ResetType": reset_type }))
        .send()?;
    ensure!(
        response.status().is_success(),
        "Redfish 電源指令 HTTP {}",
        response.status().as_u16()
    );
    let task_uri = response
        .headers()
        .get(reqwest::header::LOCATION)
        .and_then(|value| value.to_str().ok())
        .and_then(|link| service.resolve(&endpoint, link).ok())
        .map(|url| url[url::Position::BeforePath..].to_owned());
    Ok(PowerReceipt {
        receipt: if response.status() == StatusCode::ACCEPTED {
            "accepted"
        } else {
            "submitted"
        },
        task_uri,
    })
}

struct Snapshot<'a> {
    rows: MetricRows<'a>,
    sources: HashMap<(String, String), usize>,
}
fn health(status: &Value) -> Option<&'static str> {
    match status["Health"]
        .as_str()
        .or_else(|| status["HealthRollup"].as_str())?
    {
        "OK" => Some("ok"),
        "Warning" => Some("warning"),
        "Critical" => Some("critical"),
        _ => None,
    }
}
fn name<'a>(v: &'a Value, fallback: &'a str) -> &'a str {
    v["DeviceName"]
        .as_str()
        .or_else(|| v["Name"].as_str())
        .unwrap_or(fallback)
}
impl Snapshot<'_> {
    fn sensor(
        &mut self,
        source: &Url,
        raw: &Value,
        property: &str,
        label: &str,
        unit: &str,
        id: Option<&str>,
    ) {
        let Some(reading) = raw.get(property) else {
            return;
        };
        let active = !matches!(
            raw["Status"]["State"].as_str(),
            Some("Absent" | "Disabled" | "UnavailableOffline" | "StandbyOffline")
        );
        let n = reading.as_f64().filter(|_| active);
        let value = match n {
            Some(v) if v.fract() == 0.0 => format!("{v:.1}"),
            Some(v) => v.to_string(),
            None => "—".into(),
        };
        let mut row = Metric::text("sensor", label, &value, unit);
        row.available = Some(n.is_some());
        row.health = health(&raw["Status"]);
        for (field, (modern, legacy)) in LIMITS.into_iter().zip([
            ("LowerFatal", "LowerThresholdFatal"),
            ("LowerCritical", "LowerThresholdCritical"),
            ("LowerCaution", "LowerThresholdNonCritical"),
            ("UpperCaution", "UpperThresholdNonCritical"),
            ("UpperCritical", "UpperThresholdCritical"),
            ("UpperFatal", "UpperThresholdFatal"),
        ]) {
            if let Some(v) = raw["Thresholds"][modern]["Reading"]
                .as_f64()
                .or_else(|| raw[legacy].as_f64())
            {
                row.thresholds.insert(field, v);
            }
        }
        if let Some(id) = id.and_then(|v| source.join(v).ok()) {
            let unit_key = match unit {
                "Cel" | "°C" => "Cel",
                "RPM" | "{rev}/min" => "RPM",
                other => other,
            };
            let key = (id.to_string(), unit_key.to_owned());
            if let Some(&index) = self.sources.get(&key) {
                let prior = &mut self.rows.values[index];
                if prior.available == Some(false) && row.available == Some(true) {
                    prior.value = row.value;
                    prior.available = row.available;
                }
                if prior.health.is_none() {
                    prior.health = row.health;
                }
                for (k, v) in row.thresholds {
                    prior.thresholds.entry(k).or_insert(v);
                }
                self.rows.updated(index);
                return;
            }
            self.sources.insert(key, self.rows.values.len());
        }
        self.rows.push(row);
    }
    fn excerpt(&mut self, source: &Resource, object: &Value, fallback: &str, unit: &str) {
        self.sensor(
            &source.url,
            object,
            "Reading",
            name(object, fallback),
            unit,
            object["DataSourceUri"].as_str(),
        );
    }
    fn inventory(&mut self, item: &Resource, fallback: &str, fields: &[(&str, &str)]) {
        let title = name(&item.data, fallback);
        for &(property, caption) in fields {
            if let Some(value) = item.data[property].as_str() {
                self.rows.push(Metric::text(
                    "inventory",
                    &format!("{title} · {caption}"),
                    value,
                    "",
                ));
            }
        }
        if let Some(value) = item.data["Status"]["Health"].as_str() {
            let mut row = Metric::text("inventory", &format!("{title} · Health"), value, "");
            row.health = health(&item.data["Status"]);
            self.rows.push(row);
        }
    }
}

fn chassis_sensors(s: &mut Service<'_>, c: &Resource, out: &mut Snapshot<'_>) -> Result<()> {
    s.visit_collection(c, "Sensors", |_, sensor| {
        let m = &sensor.data;
        out.sensor(
            &sensor.url,
            m,
            "Reading",
            name(m, "Sensor"),
            m["ReadingUnits"].as_str().unwrap_or(""),
            sensor.addressed.then(|| sensor.url.as_str()),
        );
        Ok(())
    })?;
    if let Some(env) = s.child(c, "EnvironmentMetrics")? {
        for (key, unit) in [
            ("TemperatureCelsius", "°C"),
            ("PowerWatts", "W"),
            ("EnergykWh", "kWh"),
            ("HumidityPercent", "%"),
        ] {
            out.excerpt(&env, &env.data[key], key, unit);
        }
        for f in env.data["FanSpeedsPercent"]
            .as_array()
            .into_iter()
            .flatten()
        {
            out.excerpt(&env, f, "Fan", "%");
        }
    }
    if let Some(thermal) = s.child(c, "ThermalSubsystem")? {
        s.visit_collection(&thermal, "Fans", |_, fan| {
            let m = &fan.data["SpeedPercent"];
            let title = name(&fan.data, "Fan");
            out.excerpt(&fan, m, title, "%");
            out.sensor(
                &fan.url,
                m,
                "SpeedRPM",
                title,
                "RPM",
                m["DataSourceUri"].as_str(),
            );
            Ok(())
        })?;
        if let Some(t) = s.child(&thermal, "ThermalMetrics")? {
            for m in t.data["TemperatureReadingsCelsius"]
                .as_array()
                .into_iter()
                .flatten()
            {
                out.excerpt(&t, m, "Temperature", "°C");
            }
        }
    }
    if let Some(power) = s.child(c, "PowerSubsystem")? {
        s.visit_collection(&power, "PowerSupplies", |s, psu| {
            if let Some(metrics) = s.child(&psu, "Metrics")? {
                for (key, caption) in [("InputPowerWatts", "Input"), ("OutputPowerWatts", "Output")]
                {
                    out.excerpt(
                        &metrics,
                        &metrics.data[key],
                        &format!("{} · {caption}", name(&psu.data, "PSU")),
                        "W",
                    );
                }
            }
            Ok(())
        })?;
    }
    for (group, arrays) in [
        (
            "Thermal",
            &[
                ("Temperatures", "ReadingCelsius", "°C"),
                ("Fans", "Reading", "RPM"),
            ][..],
        ),
        (
            "Power",
            &[
                ("PowerControl", "PowerConsumedWatts", "W"),
                ("Voltages", "ReadingVolts", "V"),
            ][..],
        ),
    ] {
        if let Some(resource) = s.child(c, group)? {
            for &(array, key, unit) in arrays {
                for row in resource.data[array].as_array().into_iter().flatten() {
                    out.sensor(
                        &resource.url,
                        row,
                        key,
                        name(row, array),
                        row["ReadingUnits"].as_str().unwrap_or(unit),
                        row["@odata.id"].as_str(),
                    );
                }
            }
        }
    }
    Ok(())
}

pub(super) fn read(
    t: &Target,
    inventory_only: bool,
    on_row: &mut dyn FnMut(usize, &Metric),
) -> Result<Vec<Metric>> {
    let mut s = Service::new(t)?;
    let root = s.root()?;
    let mut out = Snapshot {
        rows: MetricRows::new(on_row),
        sources: HashMap::new(),
    };
    if let Some(v) = root.data["RedfishVersion"].as_str() {
        out.rows.push(Metric::text("protocol", "Redfish", v, ""));
    }
    s.visit_collection(&root, "Systems", |_, system| {
        out.inventory(
            &system,
            "System",
            &[("Model", "Model"), ("PowerState", "Power")],
        );
        let m = &system.data;
        let title = name(m, "System");
        if let Some(v) = m["ProcessorSummary"]["Count"].as_u64() {
            out.rows.push(Metric::text(
                "processors",
                &format!("{title} · CPU"),
                &v.to_string(),
                "",
            ));
        }
        if let Some(v) = m["MemorySummary"]["TotalSystemMemoryGiB"].as_f64() {
            out.rows.push(Metric::number(
                "memory_capacity",
                &format!("{title} · RAM"),
                v,
                "GiB",
            ));
        }
        Ok(())
    })?;
    s.visit_collection(&root, "Chassis", |s, c| {
        if inventory_only {
            out.inventory(
                &c,
                "Chassis",
                &[
                    ("Model", "Model"),
                    ("Manufacturer", "Manufacturer"),
                    ("ChassisType", "Type"),
                    ("PowerState", "Power"),
                ],
            );
        } else {
            chassis_sensors(s, &c, &mut out)?;
        }
        Ok(())
    })?;
    if inventory_only {
        s.visit_collection(&root, "Managers", |_, m| {
            out.inventory(
                &m,
                "BMC",
                &[
                    ("Model", "Model"),
                    ("ManagerType", "Type"),
                    ("FirmwareVersion", "Firmware"),
                ],
            );
            Ok(())
        })?;
    }
    for notice in s.notices {
        out.rows.push(notice);
    }
    ensure!(
        !out.rows.values.is_empty(),
        "此控制器沒有回傳可讀取的設備或感測器"
    );
    Ok(out.rows.values)
}
