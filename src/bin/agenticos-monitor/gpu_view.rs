use agenticos::monitor::gpu_devices::{self, Device};
use anyhow::{Context, Result, ensure};
use std::{
    io::{self, Write},
    thread,
    time::{Duration, Instant},
};

fn percent(value: Option<f64>) -> String {
    value.map_or_else(String::new, |value| format!("{value:.0}%"))
}

fn mhz(value: Option<u64>) -> String {
    value.map_or_else(String::new, |value| {
        format!("{:.1} MHz", value as f64 / 1_000_000.0)
    })
}

fn amount(value: Option<u64>) -> String {
    value.map_or_else(
        || "—".into(),
        |value| {
            if value >= 1024 * 1024 * 1024 {
                format!("{:.2} GiB", value as f64 / 1073741824.0)
            } else {
                format!("{:.1} MiB", value as f64 / 1048576.0)
            }
        },
    )
}

fn bytes(used: Option<u64>, total: Option<u64>) -> String {
    if used.is_none() && total.is_none() {
        return String::new();
    }
    format!("{} / {}", amount(used), amount(total))
}

fn display_values(device: &Device) -> [(&'static str, String); 16] {
    let m = &device.metrics;
    [
        ("gpu_identifier", device.id.clone()),
        ("gpu_driver", device.driver.clone().unwrap_or_default()),
        ("gpu_pci", device.pci_address.clone().unwrap_or_default()),
        (
            "gpu_ids",
            device
                .vendor_id
                .as_deref()
                .zip(device.device_id.as_deref())
                .map_or_else(String::new, |(vendor, device)| format!("{vendor}:{device}")),
        ),
        ("gpu_nodes", device.nodes.join("  ")),
        ("gpu_source", device.source.to_owned()),
        (
            "gpu_runtime",
            device.runtime_status.clone().unwrap_or_default(),
        ),
        ("gpu_utilization", percent(m.utilization_percent)),
        ("gpu_memory_busy", percent(m.memory_busy_percent)),
        ("gpu_vram", bytes(m.vram_used_bytes, m.vram_total_bytes)),
        (
            "gpu_vram_free",
            m.vram_free_bytes.map_or_else(String::new, |n| {
                let prefix = if m.vram_free_source == Some("estimated") {
                    "≈ "
                } else {
                    ""
                };
                format!("{prefix}{}", amount(Some(n)))
            }),
        ),
        ("gpu_gtt", bytes(m.gtt_used_bytes, m.gtt_total_bytes)),
        ("gpu_clock", mhz(m.clock_hz)),
        ("gpu_requested_clock", mhz(m.requested_clock_hz)),
        (
            "temperature",
            m.temperature_millicelsius
                .map_or_else(String::new, |value| {
                    format!("{:.1} °C", f64::from(value) / 1000.0)
                }),
        ),
        (
            "gpu_temperature_source",
            if m.temperature_millicelsius.is_none() {
                String::new()
            } else if device.source == "nvidia-smi" {
                "nvidia-smi".to_owned()
            } else {
                "hwmon · temp1".to_owned()
            },
        ),
    ]
}

fn send_device(out: &mut impl Write, device: Device) -> io::Result<()> {
    let usage = percent(device.metrics.utilization_percent);
    let name = super::clean(&device.name);
    let state = device.runtime_status.as_deref().unwrap_or_default();
    writeln!(
        out,
        "M\titem\t{name}\t{usage}\t{}\t{}",
        device.id,
        super::clean(state)
    )?;
    for (key, value) in display_values(&device) {
        if (key == "gpu_identifier" && device.pci_address.as_deref() == Some(value.as_str()))
            || (matches!(key, "gpu_temperature_source" | "gpu_vram_free") && value.is_empty())
        {
            continue;
        }
        if key == "gpu_nodes" && device.nodes.len() > 1 {
            for node in &device.nodes {
                writeln!(out, "M\t{key}\t\t{}\t", super::clean(node))?;
            }
            continue;
        }
        let mut end = value.len().min(119);
        while !value.is_char_boundary(end) {
            end -= 1;
        }
        writeln!(out, "M\t{key}\t\t{}\t", super::clean(&value[..end]))?;
    }
    out.flush()
}

fn watch(out: &mut impl Write) -> Result<()> {
    let interval = Duration::from_secs(3);
    loop {
        let start = Instant::now();
        writeln!(out, "BEGIN")?;
        out.flush()?;
        if gpu_devices::visit(|device| send_device(out, device))? {
            writeln!(out, "LIMIT")?;
        }
        writeln!(out, "END")?;
        out.flush()?;
        thread::sleep(interval.saturating_sub(start.elapsed()));
    }
}

fn print_device(device: &Device) {
    println!("{}", device.name);
    for (field, value) in display_values(device) {
        if !value.is_empty() {
            println!("  {field:<24} {}", super::clean(&value));
        }
    }
}

pub fn print(args: &[String]) -> Result<()> {
    if args == ["--ui-events"] {
        return watch(&mut io::BufWriter::new(io::stdout().lock()));
    }
    let json = args.last().is_some_and(|arg| arg == "--json");
    let positional = &args[..args.len() - usize::from(json)];
    if let [flag, id] = positional
        && flag == "--adapter"
    {
        let device = gpu_devices::read_adapter(id)?;
        if json {
            println!("{}", serde_json::to_string(&device)?);
        } else {
            print_device(&device);
        }
        return Ok(());
    }
    ensure!(
        positional.len() <= 1,
        "用法：agenticos-monitor gpu-status [CURSOR | --adapter ID] [--json]"
    );
    let cursor = positional
        .first()
        .map_or(Ok(0), |cursor| cursor.parse::<usize>())
        .context("GPU 分頁位置無效")?;
    let report = gpu_devices::read(cursor)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        if report.adapters.is_empty() {
            println!("目前沒有可列出的 GPU 裝置。");
        }
        for device in &report.adapters {
            print_device(device);
        }
        if let Some(next) = report.next_cursor {
            println!("下一頁：agenticos-monitor gpu-status {next}");
        }
        if report.limited {
            println!("已達 GPU 裝置讀取上限。");
        }
    }
    Ok(())
}

#[test]
fn free_memory_event_distinguishes_estimates_zero_and_unknown() -> Result<()> {
    let mut device = Device {
        id: "card0".into(),
        name: "GPU".into(),
        driver: None,
        pci_address: None,
        vendor_id: None,
        device_id: None,
        nodes: vec![],
        runtime_status: None,
        source: "drm",
        metrics: Default::default(),
    };
    let shown = |d: &Device| {
        display_values(d)
            .into_iter()
            .find(|(key, _)| *key == "gpu_vram_free")
            .unwrap()
            .1
    };
    device.metrics.vram_free_bytes = Some(7 << 30);
    device.metrics.vram_free_source = Some("estimated");
    assert_eq!(shown(&device), "≈ 7.00 GiB");
    device.metrics.vram_free_bytes = Some(0);
    device.metrics.vram_free_source = Some("nvidia-smi");
    assert_eq!(shown(&device), "0.0 MiB");
    device.metrics.vram_free_bytes = None;
    let mut output = Vec::new();
    send_device(&mut output, device)?;
    assert!(!String::from_utf8(output)?.contains("gpu_vram_free"));
    Ok(())
}
