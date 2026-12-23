//! 每個工作階段維護自己的待辦工作。只記錄排程條件，未模擬開機或啟動系統服務。
use super::*;
pub(super) const SCHEDULER: &str = "Landroid/app/job/JobScheduler;";
const INFO: &str = "Landroid/app/job/JobInfo;";
const BUILDER: &str = "Landroid/app/job/JobInfo$Builder;";
const EXTRA: &str = "Landroid/os/PersistableBundle;";
#[derive(Default, Clone)]
struct Description {
    number: u32,
    service: u32,
    extras: u32,
    network: u32,
    request: u32,
    charging: bool,
    idle: bool,
    storage: bool,
    battery: bool,
    persisted: bool,
    important: bool,
    latency: Option<u64>,
    deadline: Option<u64>,
    period: Option<u64>,
    backoff: Option<(u64, u32)>,
}
#[derive(Default)]
pub(super) struct Jobs {
    descriptions: HashMap<u32, Description>,
    pending: std::collections::BTreeMap<u32, u32>,
}
pub(super) fn handles(m: &Member) -> bool {
    matches!(m.owner.as_str(), SCHEDULER | INFO | BUILDER)
        && !matches!(
            m.name.as_str(),
            "getClass" | "hashCode" | "equals" | "toString"
        )
}
impl App {
    fn job_description(&self, id: u32) -> Result<&Description> {
        self.services
            .jobs
            .descriptions
            .get(&id)
            .context("無效的工作設定")
    }
    pub(super) fn jobs_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, rest) = args.split_first().context("缺少排程物件")?;
        let op = (m.name.as_str(), m.sig.as_str(), rest);
        if m.owner == SCHEDULER {
            let pending = &mut self.services.jobs.pending;
            return Ok(match op {
                ("getAllPendingJobs", "()Ljava/util/List;", []) => {
                    let ids = pending.values().copied().collect::<Vec<_>>();
                    self.charge(4 * ids.len())?;
                    let list = self.named("Ljava/util/ArrayList;", "")?;
                    self.obj_mut(list)?.items = ids;
                    list.into()
                }
                ("getPendingJob", "(I)Landroid/app/job/JobInfo;", [n]) => {
                    pending.get(n).copied().unwrap_or(0).into()
                }
                ("cancel", "(I)V", [n]) => {
                    pending.remove(n);
                    0
                }
                ("cancelAll", "()V", []) => {
                    pending.clear();
                    0
                }
                ("schedule", "(Landroid/app/job/JobInfo;)I", [job]) => {
                    let number = self.job_description(*job)?.number;
                    ensure!(self.obj(*job)?.ty == INFO, "需要已建置的工作");
                    let pending = &mut self.services.jobs.pending;
                    if pending.len() >= 100 && !pending.contains_key(&number) {
                        return self
                            .exception("Ljava/lang/IllegalStateException;", "超過待辦工作上限");
                    }
                    pending.insert(number, *job);
                    1
                }
                _ => bail!("尚未支援此排程操作"),
            });
        }
        if m.owner == INFO {
            let job = self.job_description(id)?;
            return Ok(match op {
                ("getId", "()I", []) => job.number.into(),
                ("getService", "()Landroid/content/ComponentName;", []) => job.service.into(),
                ("getExtras", "()Landroid/os/PersistableBundle;", []) => job.extras.into(),
                ("getNetworkType", "()I", []) => job.network.into(),
                ("getTriggerContentUris", "()[Landroid/app/job/JobInfo$TriggerContentUri;", []) => {
                    0
                }
                ("isImportantWhileForeground", "()Z", []) => job.important.into(),
                ("getRequiredNetwork", "()Landroid/net/NetworkRequest;", []) => job.request.into(),
                ("isPersisted", "()Z", []) => job.persisted.into(),
                ("isRequireCharging", "()Z", []) => job.charging.into(),
                ("isRequireDeviceIdle", "()Z", []) => job.idle.into(),
                ("isRequireBatteryNotLow", "()Z", []) => job.battery.into(),
                ("isRequireStorageNotLow", "()Z", []) => job.storage.into(),
                ("isPeriodic", "()Z", []) => job.period.is_some().into(),
                ("getIntervalMillis", "()J", []) => job.period.unwrap_or(0),
                ("getMinLatencyMillis", "()J", []) => job.latency.unwrap_or(0),
                ("getMaxExecutionDelayMillis", "()J", []) => job.deadline.unwrap_or(0),
                ("getInitialBackoffMillis", "()J", []) => job.backoff.map_or(30000, |b| b.0),
                ("getBackoffPolicy", "()I", []) => job.backoff.map_or(1, |b| b.1).into(),
                _ => bail!("尚未支援此工作屬性"),
            });
        }
        match op {
            ("<init>", "(ILandroid/content/ComponentName;)V", [number, service]) => {
                if *service == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少服務元件");
                }
                ensure!(
                    self.obj(*service)?.ty == "Landroid/content/ComponentName;",
                    "工作元件無效"
                );
                self.charge(192)?;
                self.services.jobs.descriptions.insert(
                    id,
                    Description {
                        number: *number,
                        service: *service,
                        ..Default::default()
                    },
                );
                Ok(0)
            }
            ("build", "()Landroid/app/job/JobInfo;", []) => {
                let mut config = self.job_description(id)?.clone();
                if config.period.is_some()
                    && (config.latency.is_some() || config.deadline.is_some())
                    || config.idle && config.backoff.is_some()
                    || config.important && (config.latency.is_some() || config.period.is_some())
                {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "不相容的排程條件");
                }
                let copy = self.named(EXTRA, "")?;
                if config.extras != 0 {
                    self.bundle(
                        &Member::new(EXTRA, "<init>", "(Landroid/os/PersistableBundle;)V"),
                        &[copy, config.extras],
                    )?;
                }
                config.extras = copy;
                let job = self.named(INFO, "")?;
                self.charge(192)?;
                self.services.jobs.descriptions.insert(job, config);
                Ok(job.into())
            }
            (name, sig, args) => {
                let job = self
                    .services
                    .jobs
                    .descriptions
                    .get_mut(&id)
                    .context("缺少工作設定")?;
                match (
                    name,
                    sig.strip_suffix("Landroid/app/job/JobInfo$Builder;")
                        .unwrap_or(""),
                    args,
                ) {
                    ("setExtras", "(Landroid/os/PersistableBundle;)", [bundle]) => {
                        job.extras = *bundle
                    }
                    ("setRequiredNetworkType", "(I)", [n]) => {
                        job.network = *n;
                        job.request = 0;
                    }
                    ("setRequiredNetwork", "(Landroid/net/NetworkRequest;)", [r]) => {
                        job.network = if *r == 0 { 0 } else { 1 };
                        job.request = *r;
                    }
                    ("setRequiresCharging", "(Z)", [v]) => job.charging = *v != 0,
                    ("setRequiresDeviceIdle", "(Z)", [v]) => job.idle = *v != 0,
                    ("setRequiresBatteryNotLow", "(Z)", [v]) => job.battery = *v != 0,
                    ("setRequiresStorageNotLow", "(Z)", [v]) => job.storage = *v != 0,
                    ("setImportantWhileForeground", "(Z)", [v]) => job.important = *v != 0,
                    ("setPersisted", "(Z)", [v]) => job.persisted = *v != 0,
                    ("setMinimumLatency", "(J)", [_, _]) => job.latency = Some(api::pair(args, 0)?),
                    ("setOverrideDeadline", "(J)", [_, _]) => {
                        job.deadline = Some(api::pair(args, 0)?)
                    }
                    ("setPeriodic", "(J)", [_, _]) => {
                        job.period = Some((api::pair(args, 0)? as i64).max(900000) as u64)
                    }
                    ("setBackoffCriteria", "(JI)", [_, _, policy]) => {
                        job.backoff =
                            Some(((api::pair(args, 0)? as i64).max(10000) as u64, *policy))
                    }
                    _ => bail!("尚未支援此工作建置操作"),
                }
                Ok(id.into())
            }
        }
    }
}
