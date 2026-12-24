//! 只統計對外生成請求。回應串流持有名額直到讀完或連線取消。
use serde::{Deserialize, Serialize};
use std::{
    fs::{self, OpenOptions, Permissions},
    io::{self, Read},
    os::unix::fs::{OpenOptionsExt, PermissionsExt},
    path::Path,
    sync::{Arc, Mutex},
    time::Instant,
};

const DIR: &str = "/run/agenticos-local-ai";
const FILE: &str = "api-load.json";

#[derive(Default, Clone, Serialize, Deserialize)]
pub(crate) struct Load {
    pub busy: bool,
    pub completed: u64,
    pub failed: u64,
    pub cancelled: u64,
    pub busy_rejections: u64,
    pub last_duration_ms: Option<u64>,
    pub last_http_status: Option<u16>,
}
#[derive(Serialize, Deserialize)]
struct Snapshot {
    pid: u32,
    start_ticks: u64,
    load: Load,
}
impl Snapshot {
    // /run 位於記憶體。更新失敗時不影響推論，也不繼續使用舊值。
    fn publish(&self) {
        if self.start_ticks == 0 {
            return;
        }
        let path = Path::new(DIR).join(FILE);
        let save = || -> io::Result<()> {
            let mut temp = tempfile::NamedTempFile::new_in(DIR)?;
            serde_json::to_writer(&mut temp, self)?;
            temp.as_file()
                .set_permissions(Permissions::from_mode(0o644))?;
            temp.persist(&path)?;
            Ok(())
        };
        if save().is_err() {
            let _ = fs::remove_file(path);
        }
    }
}

fn start(pid: u32) -> Option<u64> {
    let stat = fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    let (_, fields) = stat.rsplit_once(") ")?;
    let mut fields = fields.split_whitespace();
    if matches!(fields.next(), None | Some("Z" | "X" | "x")) {
        return None;
    }
    fields.nth(18)?.parse().ok()
}
pub(crate) fn read() -> Option<Load> {
    if !super::enabled() {
        return None;
    }
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(Path::new(DIR).join(FILE))
        .ok()?;
    if !file.metadata().ok()?.is_file() {
        return None;
    }
    let record: Snapshot = serde_json::from_reader(file.take(2048)).ok()?;
    if start(record.pid)? != record.start_ticks {
        return None;
    }
    Some(record.load)
}

pub(super) struct Meter(Mutex<Snapshot>);
impl Meter {
    pub fn new() -> Arc<Self> {
        let pid = std::process::id();
        let state = Snapshot {
            pid,
            start_ticks: start(pid).unwrap_or_default(),
            load: Load::default(),
        };
        state.publish();
        Arc::new(Self(Mutex::new(state)))
    }
    pub fn snapshot(&self) -> Load {
        self.0.lock().unwrap().load.clone()
    }
    pub fn admit(self: &Arc<Self>) -> Option<Request> {
        let mut state = self.0.lock().unwrap();
        if state.load.busy {
            state.load.busy_rejections += 1;
            state.publish();
            return None;
        }
        state.load.busy = true;
        state.publish();
        Some(Request {
            meter: self.clone(),
            started: Instant::now(),
            status: None,
            outcome: Outcome::Cancelled,
        })
    }
}
enum Outcome {
    Completed,
    Failed,
    Cancelled,
}
pub(super) struct Request {
    meter: Arc<Meter>,
    started: Instant,
    status: Option<u16>,
    outcome: Outcome,
}
impl Request {
    pub fn failed(&mut self) {
        self.outcome = Outcome::Failed;
    }
    pub fn response(&mut self, status: u16) {
        self.status = Some(status);
        if !(200..300).contains(&status) {
            self.failed()
        }
    }
    pub fn eof(&mut self) {
        if matches!(self.status, Some(200..=299)) {
            self.outcome = Outcome::Completed;
        }
    }
}
impl Drop for Request {
    fn drop(&mut self) {
        let mut state = self.meter.0.lock().unwrap();
        let load = &mut state.load;
        load.busy = false;
        match self.outcome {
            Outcome::Completed => load.completed += 1,
            Outcome::Failed => load.failed += 1,
            Outcome::Cancelled => load.cancelled += 1,
        }
        load.last_duration_ms = Some(self.started.elapsed().as_millis() as u64);
        load.last_http_status = self.status;
        state.publish();
    }
}
