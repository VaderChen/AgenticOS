//! 已登錄管理控制器的系統管理介面。
pub mod agent;

use super::{Protocol, Target, ipmi, redfish};
use anyhow::{Result, bail, ensure};
use serde::Serialize;
use serde_json::Value;

#[derive(Clone, Copy)]
pub enum Query {
    Power,
    Boot,
    Events,
    Hardware,
    Firmware,
    Network,
}

#[derive(Default, Serialize)]
pub struct Report {
    pub entries: Vec<Entry>,
    pub notices: Vec<String>,
}

#[derive(Serialize)]
pub struct Entry {
    pub kind: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub uri: Option<String>,
    pub data: Value,
}

#[derive(Clone, Copy)]
pub enum PowerAction {
    On,
    GracefulShutdown,
    ForceOff,
    GracefulRestart,
    ForceRestart,
    PowerCycle,
}

#[derive(Serialize)]
pub struct PowerReceipt {
    pub receipt: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub task_uri: Option<String>,
}

impl Target {
    pub fn bmc_query(&self, query: Query, visit: impl FnMut(&Entry)) -> Result<Report> {
        self.validate()?;
        self.protocol.check_enabled()?;
        match self.protocol {
            Protocol::Ipmi => ipmi::query(self, query, visit),
            Protocol::Redfish => redfish::query(self, query, visit),
        }
    }

    pub fn redfish_resource(&self, uri: &str) -> Result<Value> {
        self.validate()?;
        ensure!(
            self.protocol == Protocol::Redfish,
            "資源 URI 需要 Redfish 控制器"
        );
        self.protocol.check_enabled()?;
        redfish::resource(self, uri)
    }

    pub fn bmc_power(&self, action: PowerAction, system: Option<&str>) -> Result<PowerReceipt> {
        self.validate()?;
        self.protocol.check_enabled()?;
        match (&self.protocol, system) {
            (Protocol::Redfish, Some(uri)) => redfish::power(self, action, uri),
            (Protocol::Ipmi, None) => ipmi::power(self, action),
            (Protocol::Redfish, None) => bail!("請指定 Redfish 系統的資源 URI"),
            (Protocol::Ipmi, Some(_)) => bail!("IPMI 控制器只管理單一機箱"),
        }
    }
}
