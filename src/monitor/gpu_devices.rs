//! Discover Linux graphics adapters and read the counters provided by their drivers.
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::{self, File},
    io::{self, Read},
    path::{Path, PathBuf},
    process::Command,
    time::{Duration, Instant},
};

const DEVICE_LIMIT: usize = 64;
const PAGE_SIZE: usize = 8;

#[derive(Default, Clone)]
struct Adapter {
    drm: Vec<String>,
    kgsl: Option<String>,
}

#[derive(Default, Serialize)]
pub struct Metrics {
    pub utilization_percent: Option<f64>,
    pub memory_busy_percent: Option<f64>,
    pub vram_used_bytes: Option<u64>,
    pub vram_total_bytes: Option<u64>,
    pub vram_free_bytes: Option<u64>,
    pub vram_free_source: Option<&'static str>,
    pub gtt_used_bytes: Option<u64>,
    pub gtt_total_bytes: Option<u64>,
    pub clock_hz: Option<u64>,
    pub requested_clock_hz: Option<u64>,
    pub temperature_millicelsius: Option<i32>,
}

#[derive(Serialize)]
pub struct Device {
    pub id: String,
    pub name: String,
    pub driver: Option<String>,
    pub pci_address: Option<String>,
    pub vendor_id: Option<String>,
    pub device_id: Option<String>,
    pub nodes: Vec<String>,
    pub runtime_status: Option<String>,
    pub source: &'static str,
    #[serde(flatten)]
    pub metrics: Metrics,
}

#[derive(Serialize)]
pub struct Report {
    pub adapters: Vec<Device>,
    pub total: usize,
    pub next_cursor: Option<usize>,
    pub limited: bool,
}

fn device_label(text: &str) -> Option<String> {
    let mut value: String = text
        .trim()
        .chars()
        .map(|ch| if ch.is_control() { ' ' } else { ch })
        .collect();
    let mut end = value.len().min(112);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    value.truncate(end);
    (!value.is_empty()).then_some(value)
}

fn read_text(path: &Path) -> Option<String> {
    let mut bytes = String::new();
    File::open(path)
        .ok()?
        .take(512)
        .read_to_string(&mut bytes)
        .ok()?;
    device_label(&bytes)
}

fn read_number<T: std::str::FromStr>(root: &Path, name: &str) -> Option<T> {
    read_text(&root.join(name))?.parse().ok()
}

fn percent(value: &str) -> Option<f64> {
    let value = value
        .trim()
        .trim_end_matches('%')
        .trim()
        .parse::<f64>()
        .ok()?;
    (0.0..=100.0).contains(&value).then_some(value)
}

pub(crate) fn pci_address(value: &str) -> Option<String> {
    let (domain, rest) = value.split_once(':')?;
    let (bus, rest) = rest.split_once(':')?;
    let (device, function) = rest.split_once('.')?;
    if !matches!(domain.len(), 4 | 8) || bus.len() != 2 || device.len() != 2 || function.len() != 1
    {
        return None;
    }
    let domain = u32::from_str_radix(domain, 16).ok()?;
    let bus = u8::from_str_radix(bus, 16).ok()?;
    let device = u8::from_str_radix(device, 16).ok()?;
    let function = u8::from_str_radix(function, 16).ok()?;
    (device < 32 && function < 8)
        .then(|| format!("{domain:04x}:{bus:02x}:{device:02x}.{function:x}"))
}

fn hex_attr(root: &Path, name: &str) -> Option<String> {
    let value = read_text(&root.join(name))?;
    let number = u16::from_str_radix(value.strip_prefix("0x")?, 16).ok()?;
    Some(format!("{number:04x}"))
}

fn entries(root: PathBuf) -> Result<Vec<(String, PathBuf)>> {
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(err) => return Err(err.into()),
    };
    let mut names = Vec::new();
    for entry in entries {
        let entry = entry?;
        if let Ok(name) = entry.file_name().into_string() {
            names.push((name, entry.path()));
        }
    }
    names.sort_unstable_by(|left, right| left.0.cmp(&right.0));
    Ok(names)
}

fn indexed_name(name: &str, prefix: &str) -> bool {
    name.strip_prefix(prefix).is_some_and(|digits| {
        !digits.is_empty() && digits.bytes().all(|byte| byte.is_ascii_digit())
    })
}

fn discover(sys: &Path) -> Result<BTreeMap<PathBuf, Adapter>> {
    let mut adapters = BTreeMap::<PathBuf, Adapter>::new();
    for (name, node) in entries(sys.join("class/drm"))? {
        if (indexed_name(&name, "card") || indexed_name(&name, "renderD"))
            && let Ok(device) =
                fs::canonicalize(node.join("device")).or_else(|_| fs::canonicalize(node))
        {
            adapters.entry(device).or_default().drm.push(name);
        }
    }
    for (name, node) in entries(sys.join("class/kgsl"))? {
        if (indexed_name(&name, "kgsl-3d") || indexed_name(&name, "kgsl-2d"))
            && let Ok(device) = fs::canonicalize(node)
        {
            adapters.entry(device).or_default().kgsl = Some(name);
        }
    }
    for (name, node) in entries(sys.join("bus/pci/devices"))? {
        // 顯示與 3D 控制器即使沒有綁定 DRM 也能辨識，例如直通或尚未載入驅動。
        if pci_address(&name).is_some()
            && read_text(&node.join("class")).is_some_and(|value| value.starts_with("0x03"))
            && let Ok(device) = fs::canonicalize(node)
        {
            adapters.entry(device).or_default();
        }
    }
    Ok(adapters)
}

pub(super) fn kgsl_utilization(device: &Path) -> Option<f64> {
    read_text(&device.join("gpu_busy_percentage"))
        .and_then(|value| percent(&value))
        .or_else(|| {
            let text = read_text(&device.join("gpubusy"))?;
            let mut counts = text.split_whitespace();
            let busy: u64 = counts.next()?.parse().ok()?;
            let total: u64 = counts.next()?.parse().ok()?;
            (total > 0 && busy <= total).then_some(100.0 * busy as f64 / total as f64)
        })
}

fn hwmon(device: &Path, field: &str) -> Option<String> {
    entries(device.join("hwmon"))
        .ok()?
        .into_iter()
        .find_map(|(name, path)| {
            indexed_name(&name, "hwmon")
                .then(|| read_text(&path.join(field)))
                .flatten()
        })
}

fn sysfs_metrics(device: &Path, card: Option<&str>, driver: Option<&str>, kgsl: bool) -> Metrics {
    let temperature = hwmon(device, "temp1_input")
        .and_then(|reading| reading.parse().ok())
        .filter(|temperature: &i32| *temperature >= -273_150);
    if kgsl {
        return Metrics {
            utilization_percent: kgsl_utilization(device),
            requested_clock_hz: read_number(device, "gpuclk"),
            temperature_millicelsius: temperature,
            ..Metrics::default()
        };
    }
    let amd_clock = || {
        if driver != Some("amdgpu") {
            return None;
        }
        hwmon(device, "freq1_input")?.parse().ok()
    };
    let intel_clock = || {
        let card = device.join("drm").join(card?);
        ["gt_act_freq_mhz", "gt/gt0/rps_act_freq_mhz"]
            .iter()
            .find_map(|field| read_number::<u64>(&card, field))
            .and_then(|freq| freq.checked_mul(1_000_000))
    };
    let vram_used_bytes = read_number::<u64>(device, "mem_info_vram_used");
    let vram_total_bytes = read_number::<u64>(device, "mem_info_vram_total");
    // sysfs 的讀值來自不同時間點，計數不一致時不可當作耗盡。
    let vram_free_bytes = vram_total_bytes
        .zip(vram_used_bytes)
        .and_then(|(total, used)| total.checked_sub(used));
    Metrics {
        utilization_percent: read_text(&device.join("gpu_busy_percent"))
            .and_then(|value| percent(&value)),
        memory_busy_percent: read_text(&device.join("mem_busy_percent"))
            .and_then(|value| percent(&value)),
        vram_used_bytes,
        vram_total_bytes,
        vram_free_bytes,
        vram_free_source: vram_free_bytes.map(|_| "estimated"),
        gtt_used_bytes: read_number(device, "mem_info_gtt_used"),
        gtt_total_bytes: read_number(device, "mem_info_gtt_total"),
        clock_hz: intel_clock().or_else(amd_clock),
        temperature_millicelsius: temperature,
        ..Metrics::default()
    }
}

fn nvidia_csv(text: &str) -> BTreeMap<String, (String, Metrics)> {
    text.lines()
        .take(DEVICE_LIMIT)
        .filter_map(|line| {
            let fields: Vec<_> = line.splitn(8, ',').map(str::trim).collect();
            let [address, gpu, memory, total, used, free, temperature, name] = fields.as_slice()
            else {
                return None;
            };
            let mib = |field: &str| field.parse::<u64>().ok()?.checked_mul(1024 * 1024);
            // NVIDIA 的保留顯存不能算入剩餘空間，以驅動直接回報的值為準。
            let vram_total_bytes = mib(total);
            let vram_free_bytes = mib(free).filter(|n| vram_total_bytes.is_none_or(|t| *n <= t));
            let temperature = temperature
                .parse::<i32>()
                .ok()
                .and_then(|value| value.checked_mul(1000))
                .filter(|value| *value >= -273_150);
            Some((
                pci_address(address)?,
                (
                    device_label(name).unwrap_or_default(),
                    Metrics {
                        utilization_percent: percent(gpu),
                        memory_busy_percent: percent(memory),
                        vram_total_bytes,
                        vram_free_bytes,
                        vram_free_source: vram_free_bytes.map(|_| "nvidia-smi"),
                        vram_used_bytes: mib(used),
                        temperature_millicelsius: temperature,
                        ..Metrics::default()
                    },
                ),
            ))
        })
        .collect()
}

pub(super) fn nvidia_query(address: Option<&str>) -> Option<BTreeMap<String, (String, Metrics)>> {
    query_until(address, None, None)
}

type NvidiaData = BTreeMap<String, (String, Metrics)>;

// 同一輪多卡查詢共用一次 nvidia-smi，查詢失敗也只嘗試一次。
fn batch(
    enabled: bool,
    until: Option<Instant>,
    stop: Option<&std::sync::atomic::AtomicBool>,
) -> impl FnMut(&str) -> Option<(String, Metrics)> + '_ {
    let mut cache = None;
    move |id| {
        if !enabled {
            return None;
        }
        cache
            .get_or_insert_with(|| query_until(None, until, stop).unwrap_or_default())
            .remove(id)
    }
}

fn query_until(
    address: Option<&str>,
    until: Option<Instant>,
    stop: Option<&std::sync::atomic::AtomicBool>,
) -> Option<NvidiaData> {
    let timeout = Instant::now() + Duration::from_millis(800);
    let mut command = Command::new(crate::process::executable("nvidia-smi")?);
    crate::process::stop_with_parent(&mut command);
    if let Some(id) = address {
        command.args(["--id", id]);
    }
    command.env_clear().env("LC_ALL", "C").args([
        "--query-gpu=pci.bus_id,utilization.gpu,utilization.memory,memory.total,memory.used,memory.free,temperature.gpu,name",
        "--format=csv,noheader,nounits",
    ]);
    let (status, output) = crate::process::bounded_output(
        &mut command,
        &[],
        stop,
        16384,
        Some(until.map_or(timeout, |t| t.min(timeout))),
    )
    .ok()?;
    if !status.success() {
        return None;
    }
    Some(nvidia_csv(std::str::from_utf8(&output).ok()?))
}
fn nvidia_read(address: &str) -> Option<(String, Metrics)> {
    nvidia_query(Some(address))?.remove(address)
}

fn identity(device: &Path, adapter: &Adapter) -> (String, Option<String>, &'static str) {
    let pci_address = device
        .file_name()
        .and_then(|name| pci_address(name.to_str()?));
    let card = adapter.drm.iter().find(|node| node.starts_with("card"));
    let kind = if adapter.kgsl.is_some() {
        "kgsl"
    } else if adapter.drm.is_empty() {
        "pci"
    } else {
        "drm"
    };
    let id = pci_address
        .as_ref()
        .or(card)
        .or(adapter.kgsl.as_ref())
        .or(adapter.drm.first())
        .cloned()
        .unwrap_or_else(|| kind.into());
    (id, pci_address, kind)
}

fn collect(
    device: &Path,
    adapter: Adapter,
    query: &mut impl FnMut(&str) -> Option<(String, Metrics)>,
) -> Device {
    let (id, pci_address, kind) = identity(device, &adapter);
    let card = adapter.drm.iter().find(|node| node.starts_with("card"));
    let driver = fs::read_link(device.join("driver"))
        .ok()
        .and_then(|path| path.file_name()?.to_str().map(str::to_owned))
        .or_else(|| adapter.kgsl.as_ref().map(|_| "kgsl".into()));
    let runtime_status = read_text(&device.join("power/runtime_status"));
    let asleep = matches!(runtime_status.as_deref(), Some("suspended" | "suspending"));
    let mut metrics = if asleep {
        Metrics::default()
    } else {
        sysfs_metrics(
            device,
            card.map(String::as_str),
            driver.as_deref(),
            adapter.kgsl.is_some(),
        )
    };
    let mut source = kind;
    let mut name = ["gpu_model", "product_name", "label"]
        .iter()
        .find_map(|field| read_text(&device.join(field)));
    if !asleep
        && driver.as_deref() == Some("nvidia")
        && let Some((model, reading)) = pci_address.as_deref().and_then(query)
    {
        source = "nvidia-smi";
        if !model.is_empty() {
            name = Some(model);
        }
        metrics = reading;
    }
    let name = name.unwrap_or_else(|| match &driver {
        Some(driver) => format!("{id} · {driver}"),
        None => id.clone(),
    });
    let mut nodes: Vec<_> = adapter
        .drm
        .into_iter()
        .take(8)
        .map(|node| format!("/dev/dri/{node}"))
        .collect();
    if let Some(node) = adapter.kgsl {
        nodes.push(format!("/dev/{node}"));
    }
    Device {
        id,
        name,
        driver,
        pci_address,
        nodes,
        runtime_status,
        source,
        metrics,
        vendor_id: hex_attr(device, "vendor"),
        device_id: hex_attr(device, "device"),
    }
}

fn read_at(sys: &Path, cursor: usize, nvidia: bool) -> Result<Report> {
    let adapters = discover(sys).context("無法讀取 Linux 顯示裝置")?;
    let total = adapters.len();
    let visible = total.min(DEVICE_LIMIT);
    ensure!(cursor <= visible, "GPU 分頁位置無效，請從第一頁重新查詢");
    let end = (cursor + PAGE_SIZE).min(visible);
    let mut query = batch(nvidia, None, None);
    Ok(Report {
        adapters: adapters
            .into_iter()
            .skip(cursor)
            .take(end - cursor)
            .map(|(path, adapter)| collect(&path, adapter, &mut query))
            .collect(),
        total,
        next_cursor: (end < visible).then_some(end),
        limited: visible < total,
    })
}

// 只用列舉得到的路徑讀取指定卡，不以清單順序或使用者提供的路徑定位。
fn adapter_at(sys: &Path, id: &str, nvidia: bool) -> Result<Device> {
    let id = id.trim();
    ensure!(!id.is_empty() && id.len() <= 64, "請指定 GPU 裝置 ID");
    let canonical = pci_address(id);
    let wanted = canonical.as_deref().unwrap_or(id);
    let mut found = discover(sys)
        .context("無法讀取 Linux 顯示裝置")?
        .into_iter()
        .take(DEVICE_LIMIT)
        .filter(|(path, adapter)| identity(path, adapter).0 == wanted);
    let (path, adapter) = found
        .next()
        .context("找不到指定的 GPU，請重新查詢 GPU 裝置清單")?;
    ensure!(found.next().is_none(), "GPU 裝置 ID 不唯一");
    Ok(collect(&path, adapter, &mut |id| {
        if nvidia { nvidia_read(id) } else { None }
    }))
}

pub fn read_adapter(id: &str) -> Result<Device> {
    adapter_at(Path::new("/sys"), id, true)
}

pub fn read(cursor: usize) -> Result<Report> {
    read_at(Path::new("/sys"), cursor, true)
}

pub fn visit(mut row: impl FnMut(Device) -> io::Result<()>) -> Result<bool> {
    let adapters = discover(Path::new("/sys")).context("無法讀取 Linux 顯示裝置")?;
    let limited = adapters.len() > DEVICE_LIMIT;
    let mut query = batch(true, None, None);
    for (path, adapter) in adapters.into_iter().take(DEVICE_LIMIT) {
        row(collect(&path, adapter, &mut query))?;
    }
    Ok(limited)
}

// 固定第一次列舉的裝置，避免熱插拔或分頁改變時混入其他卡的讀值。
pub fn activity(
    cursor: usize,
    until: Option<Instant>,
    stop: Option<&std::sync::atomic::AtomicBool>,
) -> Result<serde_json::Value> {
    let start = Instant::now();
    let all = discover(Path::new("/sys")).context("無法讀取 Linux 顯示裝置")?;
    let total = all.len();
    let visible = total.min(DEVICE_LIMIT);
    ensure!(cursor <= visible, "GPU 分頁位置無效，請從第一頁重新查詢");
    let end = (cursor + PAGE_SIZE).min(visible);
    let page: Vec<_> = all.into_iter().skip(cursor).take(end - cursor).collect();
    let mut rows = Vec::new();
    let mut readings = vec![Vec::new(); page.len()];
    let mut offsets = Vec::new();
    let check = || -> Result<()> {
        ensure!(
            !stop.is_some_and(|s| s.load(std::sync::atomic::Ordering::Acquire)),
            crate::fault("interrupted")
        );
        ensure!(until.is_none_or(|t| Instant::now() < t), "GPU 取樣逾時");
        Ok(())
    };
    for _ in 0..3 {
        if page.is_empty() {
            break;
        }
        check()?;
        let tick = Instant::now();
        offsets.push(start.elapsed().as_millis());
        let mut query = batch(true, until, stop);
        rows.clear();
        for ((path, adapter), samples) in page.iter().zip(&mut readings) {
            let card = collect(path, adapter.clone(), &mut query);
            samples.push(card.metrics.utilization_percent);
            rows.push(card);
        }
        check()?;
        if offsets.len() < 3 {
            while let Some(left) = Duration::from_millis(250).checked_sub(tick.elapsed()) {
                check()?;
                std::thread::sleep(left.min(Duration::from_millis(25)));
            }
        }
    }
    let mut adapters = Vec::new();
    let mut busiest = Vec::new();
    let mut best = 0.0;
    for (card, samples) in rows.into_iter().zip(readings) {
        let (count, mean, peak) = summarize(&samples);
        // 只有整段都有資料且觀測到正負載時才比較，保留並列。
        if let Some(value) = mean.filter(|v| count == samples.len() && *v > 0.0) {
            if value > best {
                best = value;
                busiest.clear();
            }
            if value == best {
                busiest.push(card.id.clone());
            }
        }
        adapters.push(serde_json::json!({
            "id":card.id, "name":card.name, "driver":card.driver,
            "samples_percent":samples, "valid_samples":count, "mean_percent":mean,
            "peak_percent":peak, "latest_vram_used_bytes":card.metrics.vram_used_bytes
        }));
    }
    Ok(serde_json::json!({
        "adapters":adapters, "sample_offsets_ms":offsets, "elapsed_ms":start.elapsed().as_millis(),
        "busiest_on_page":busiest, "total":total, "limited":visible < total,
        "next_cursor":(end < visible).then_some(end)
    }))
}

fn summarize(samples: &[Option<f64>]) -> (usize, Option<f64>, Option<f64>) {
    let values = samples.iter().flatten().copied();
    let count = values.clone().count();
    let mean = (count > 0).then(|| values.clone().sum::<f64>() / count as f64);
    (count, mean, values.reduce(f64::max))
}

#[test]
fn gpu_activity_keeps_idle_and_unknown_distinct() {
    assert_eq!(summarize(&[None, None]), (0, None, None));
    assert_eq!(
        summarize(&[Some(0.), None, Some(80.)]),
        (2, Some(40.), Some(80.))
    );
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    fn write(root: &Path, file: &str, value: &str) -> io::Result<()> {
        let path = root.join(file);
        fs::create_dir_all(path.parent().unwrap())?;
        fs::write(path, value)
    }

    #[test]
    fn merges_drm_nodes_and_preserves_unbound_and_suspended_adapters() -> Result<()> {
        let root = tempfile::tempdir()?;
        let root = root.path();
        fs::create_dir_all(root.join("class/drm"))?;
        fs::create_dir_all(root.join("bus/pci/devices"))?;
        let active = root.join("devices/0000:01:00.0");
        let suspended = root.join("devices/0000:02:00.0");
        for (device, runtime) in [(&active, "active"), (&suspended, "suspended")] {
            write(device, "class", "0x030000")?;
            write(device, "vendor", "0x1002")?;
            write(device, "device", "0x744c")?;
            write(device, "power/runtime_status", runtime)?;
            write(device, "mem_info_vram_total", "8589934592")?;
            write(device, "gpu_busy_percent", "0")?;
            symlink(
                device,
                root.join("bus/pci/devices")
                    .join(device.file_name().unwrap()),
            )?;
        }
        write(&active, "mem_info_vram_used", "0")?;
        write(&active, "mem_info_gtt_total", "2048")?;
        write(&active, "mem_busy_percent", "101")?;
        write(&active, "hwmon/hwmon1/temp1_input", "42000")?;
        write(&active, "hwmon/hwmon1/freq1_input", "1550000000")?;
        symlink("/sys/bus/pci/drivers/amdgpu", active.join("driver"))?;
        for node in ["card0", "renderD128", "card0-HDMI-A-1"] {
            let class = root.join("class/drm").join(node);
            fs::create_dir_all(&class)?;
            symlink(&active, class.join("device"))?;
        }
        let report = read_at(root, 0, false)?;
        assert_eq!(report.total, 2);
        let first = &report.adapters[0];
        assert_eq!(first.nodes, ["/dev/dri/card0", "/dev/dri/renderD128"]);
        assert_eq!(first.driver.as_deref(), Some("amdgpu"));
        assert_eq!(first.metrics.clock_hz, Some(1_550_000_000));
        assert_eq!(first.metrics.temperature_millicelsius, Some(42_000));
        assert_eq!(first.metrics.utilization_percent, Some(0.0));
        assert_eq!(first.metrics.vram_used_bytes, Some(0));
        assert_eq!(first.metrics.vram_total_bytes, Some(8_589_934_592));
        assert_eq!(first.metrics.vram_free_bytes, Some(8_589_934_592));
        assert_eq!(first.metrics.vram_free_source, Some("estimated"));
        write(&active, "mem_info_vram_used", "8589934593")?;
        let inconsistent = read_at(root, 0, false)?;
        assert_eq!(inconsistent.adapters[0].metrics.vram_free_bytes, None);
        assert_eq!(inconsistent.adapters[0].metrics.vram_free_source, None);
        assert_eq!(first.metrics.gtt_total_bytes, Some(2048));
        assert_eq!(first.metrics.memory_busy_percent, None);
        let second = &report.adapters[1];
        assert!(second.nodes.is_empty() && second.driver.is_none());
        assert_eq!(second.runtime_status.as_deref(), Some("suspended"));
        assert_eq!(second.metrics.vram_total_bytes, None);
        assert_eq!(second.metrics.vram_free_bytes, None);
        assert_eq!(second.metrics.utilization_percent, None);
        assert!(read_at(root, 3, false).is_err());
        Ok(())
    }

    #[test]
    fn adapter_selection_is_independent_of_page_and_order() -> Result<()> {
        let root = tempfile::tempdir()?;
        let pci = root.path().join("bus/pci/devices");
        let target = pci.join("0000:aa:00.0");
        write(&target, "class", "0x030000")?;
        write(&target, "mem_info_vram_total", "8192")?;
        write(&target, "mem_info_vram_used", "1024")?;
        let read = |id| adapter_at(root.path(), id, false);
        assert_eq!(
            read("00000000:AA:00.0")?.metrics.vram_free_bytes,
            Some(7168)
        );
        for i in 0..PAGE_SIZE {
            write(&pci.join(format!("0000:{i:02x}:00.0")), "class", "0x030000")?;
        }
        let card = read("0000:aa:00.0")?;
        assert_eq!(card.id, "0000:aa:00.0");
        assert_eq!(card.metrics.vram_free_bytes, Some(7168));
        write(&target, "power/runtime_status", "suspended")?;
        assert_eq!(read("0000:aa:00.0")?.metrics.vram_free_bytes, None);
        fs::remove_file(target.join("class"))?;
        for invalid in ["0000:aa:00.0", "", "0", "../devices", "card0"] {
            assert!(read(invalid).is_err());
        }
        Ok(())
    }

    #[test]
    fn reads_paginated_kgsl_devices_and_nvidia_csv() -> Result<()> {
        let root = tempfile::tempdir()?;
        let kgsl = root.path().join("class/kgsl");
        for index in 0..=PAGE_SIZE {
            let device = kgsl.join(format!("kgsl-3d{index}"));
            write(&device, "gpu_model", "Adreno 506")?;
            write(&device, "gpuclk", "600000000")?;
            write(&device, "gpubusy", "25 100")?;
        }
        let first = read_at(root.path(), 0, false)?;
        assert_eq!(first.next_cursor, Some(PAGE_SIZE));
        let last = read_at(root.path(), PAGE_SIZE, false)?;
        assert_eq!(last.adapters.len(), 1);
        assert_eq!(last.next_cursor, None);
        assert_eq!(last.adapters[0].source, "kgsl");
        let single = adapter_at(root.path(), &last.adapters[0].id, false)?;
        assert_eq!(single.id, last.adapters[0].id);
        assert_eq!(last.adapters[0].name, "Adreno 506");
        assert_eq!(last.adapters[0].metrics.utilization_percent, Some(25.0));
        assert_eq!(
            last.adapters[0].metrics.requested_clock_hz,
            Some(600_000_000)
        );
        assert_eq!(last.adapters[0].metrics.clock_hz, None);
        let readings =
            nvidia_csv("00000000:AA:00.0, 84, [N/A], 8192, 0, 7900, 42, GPU, revision A\ninvalid");
        let (name, reading) = &readings["0000:aa:00.0"];
        assert_eq!(name, "GPU, revision A");
        assert_eq!(reading.vram_total_bytes, Some(8 * 1024 * 1024 * 1024));
        assert_eq!(reading.vram_used_bytes, Some(0));
        assert_eq!(reading.vram_free_bytes, Some(7900 * 1024 * 1024));
        assert_eq!(reading.vram_free_source, Some("nvidia-smi"));
        for (free, expected) in [("0", Some(0)), ("[N/A]", None), ("8193", None)] {
            let data = nvidia_csv(&format!("0000:aa:00.0, 3, 4, 8192, 8, {free}, 40, NVIDIA"));
            let metrics = &data["0000:aa:00.0"].1;
            assert_eq!(metrics.vram_free_bytes, expected);
            assert_eq!(metrics.vram_free_source.is_some(), expected.is_some());
        }
        assert_eq!(reading.temperature_millicelsius, Some(42000));
        assert_eq!(reading.memory_busy_percent, None);
        Ok(())
    }
}
