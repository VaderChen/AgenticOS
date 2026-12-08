use super::bmc::{Entry, PowerAction, PowerReceipt, Query, Report};
use super::{LIMITS, Metric, MetricRows, Target};
use anyhow::{Context, Result, bail, ensure};
use std::{
    fs::File,
    io::{BufRead, BufReader, Read},
    os::fd::{AsRawFd, FromRawFd},
    path::Path,
    process::{Command, Stdio},
    sync::mpsc,
    thread,
    time::{Duration, Instant},
};

fn parse(raw: &str) -> Vec<Metric> {
    raw.lines()
        .filter_map(|line| {
            let mut fields = line.split('|').map(str::trim);
            let name = fields.next()?;
            let reading = fields.next()?;
            let unit = fields.next()?;
            let state = fields.next()?;
            if name.is_empty() {
                return None;
            }
            let mut value = reading.to_owned();
            if state != "ok" && state != "na" {
                value.push_str(" · ");
                value.push_str(state);
            }
            let mut metric =
                Metric::text("sensor", name, &value, if unit == "na" { "" } else { unit });
            metric.available = Some(!matches!(
                reading,
                "" | "na" | "ns" | "disabled" | "Not Readable"
            ));
            metric.health = match state {
                "ok" => Some("ok"),
                "nc" | "lnc" | "unc" => Some("warning"),
                "cr" | "nr" | "lcr" | "lnr" | "ucr" | "unr" => Some("critical"),
                _ => None,
            };
            for (key, item) in LIMITS.into_iter().zip(fields) {
                if let Ok(n) = item.parse::<f64>()
                    && n.is_finite()
                {
                    metric.thresholds.insert(key, n);
                }
            }
            Some(metric)
        })
        .collect()
}

fn output(reader: impl Read, limit: u64) -> std::io::Result<Vec<u8>> {
    let mut data = vec![];
    reader.take(limit + 1).read_to_end(&mut data)?;
    Ok(data)
}

// IPMItool 在終端機上逐行送出，保留獨立的 stderr 與非互動式 stdin。
fn output_terminal() -> Option<(File, File)> {
    let (mut master, mut slave) = (-1, -1);
    if unsafe {
        libc::openpty(
            &mut master,
            &mut slave,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            std::ptr::null_mut(),
        )
    } != 0
    {
        return None;
    }
    let pair = unsafe { (File::from_raw_fd(master), File::from_raw_fd(slave)) };
    for fd in [&pair.0, &pair.1] {
        if unsafe { libc::fcntl(fd.as_raw_fd(), libc::F_SETFD, libc::FD_CLOEXEC) } < 0 {
            return None;
        }
    }
    Some(pair)
}

fn command(
    t: &Target,
    args: &[&str],
    privilege: &str,
    deadline: Instant,
    mut on_line: impl FnMut(&str),
) -> Result<()> {
    t.protocol.check_enabled()?;
    ensure!(Instant::now() < deadline, "IPMI 作業逾時");
    let u = t.url()?;
    let host = u
        .host_str()
        .context("IPMI 缺少主機")?
        .trim_matches(['[', ']']);
    let path = if Path::new("/usr/local/libexec/agenticos-ipmi").is_file() {
        "/usr/local/libexec/agenticos-ipmi"
    } else {
        "ipmitool"
    };
    let (master, child_out) = match output_terminal() {
        Some((master, slave)) => (Some(master), Stdio::from(slave)),
        None => (None, Stdio::piped()),
    };
    let mut child = Command::new(path)
        .args([
            "-I",
            "lanplus",
            "-C",
            &t.cipher.to_string(),
            "-L",
            privilege,
            "-H",
            host,
            "-p",
            &u.port().unwrap_or(623).to_string(),
            "-U",
            &t.username,
            "-E",
            "-R",
            "1",
            "-N",
            "2",
        ])
        .args(args)
        .env("IPMI_PASSWORD", &t.password)
        .env("LC_ALL", "C")
        .stdin(Stdio::null())
        .stdout(child_out)
        .stderr(Stdio::piped())
        .spawn()
        .context("無法啟動 IPMItool")?;
    let terminal = master.is_some();
    let stdout: Box<dyn Read + Send> = match master {
        Some(master) => Box::new(master),
        None => Box::new(child.stdout.take().context("無法開啟 IPMI 輸出")?),
    };
    let stderr = child.stderr.take().context("無法開啟 IPMI 診斷")?;
    let (send, receive) = mpsc::sync_channel(32);
    let reader = thread::spawn(move || -> Result<()> {
        let mut input = BufReader::new(stdout.take(1024 * 1024 + 1));
        let mut total = 0;
        let mut bytes = Vec::new();
        loop {
            bytes.clear();
            let n = match input.read_until(b'\n', &mut bytes) {
                Err(e) if terminal && e.raw_os_error() == Some(libc::EIO) => bytes.len(),
                other => other?,
            };
            if n == 0 {
                break;
            }
            total += n;
            ensure!(total <= 1024 * 1024, "IPMI 回應超過限制");
            if send
                .send(String::from_utf8_lossy(&bytes).into_owned())
                .is_err()
            {
                break;
            }
        }
        Ok(())
    });
    let errors = thread::spawn(move || output(stderr, 32768));
    let status = loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            let _ = child.kill();
            let _ = child.wait();
            break None;
        }
        match receive.recv_timeout(remaining) {
            Ok(line) => on_line(line.trim_end_matches(['\r', '\n'])),
            Err(mpsc::RecvTimeoutError::Timeout) => continue,
            Err(mpsc::RecvTimeoutError::Disconnected) => {
                if let Some(status) = child.try_wait()? {
                    break Some(status);
                }
                thread::sleep(remaining.min(Duration::from_millis(20)));
            }
        }
    };
    drop(receive);
    reader
        .join()
        .map_err(|_| anyhow::anyhow!("IPMI 讀取中斷"))??;
    let errors = errors
        .join()
        .map_err(|_| anyhow::anyhow!("IPMI 診斷中斷"))??;
    let status = status.context("IPMI 作業逾時")?;
    if !status.success() {
        let message = String::from_utf8_lossy(&errors).to_ascii_lowercase();
        if message.contains("insufficient privilege") {
            bail!("IPMI 控制器拒絕此指令的權限");
        }
        if message.contains("unauthorized name") || message.contains("hmac is invalid") {
            bail!("IPMI 控制器未接受登入憑證");
        }
        bail!("IPMI RMCP+ 指令失敗，請核對控制器及加密套件 {}", t.cipher);
    }
    Ok(())
}

pub(super) fn read(t: &Target, on_row: &mut dyn FnMut(usize, &Metric)) -> Result<Vec<Metric>> {
    let mut rows = MetricRows::new(on_row);
    command(
        t,
        &["sensor", "list"],
        "USER",
        Instant::now() + Duration::from_secs(35),
        |line| {
            for row in parse(line) {
                rows.push(row);
            }
        },
    )?;
    ensure!(!rows.values.is_empty(), "控制器沒有回傳感測器");
    Ok(rows.values)
}

pub(super) fn inventory(t: &Target, on_row: &mut dyn FnMut(usize, &Metric)) -> Result<Vec<Metric>> {
    let deadline = Instant::now() + Duration::from_secs(35);
    let mut rows = MetricRows::new(on_row);
    let mut notices = vec![];
    for (name, args, fields) in [
        (
            "BMC",
            ["mc", "info"],
            &[
                "Device ID",
                "Device Revision",
                "Firmware Revision",
                "IPMI Version",
                "Manufacturer ID",
                "Manufacturer Name",
                "Product ID",
                "Product Name",
            ][..],
        ),
        (
            "Chassis",
            ["chassis", "status"],
            &[
                "System Power",
                "Power Overload",
                "Power Interlock",
                "Main Power Fault",
                "Power Control Fault",
                "Chassis Intrusion",
                "Cooling/Fan Fault",
                "Drive Fault",
                "Last Power Event",
            ][..],
        ),
    ] {
        let result = command(t, &args, "USER", deadline, |line| {
            if let Some((key, value)) = line.split_once(':') {
                let (key, value) = (key.trim(), value.trim());
                if fields.contains(&key) && !value.is_empty() {
                    rows.push(Metric::text("inventory", key, value, ""));
                }
            }
        });
        if let Err(e) = result {
            notices.push(Metric::text("notice", name, &e.to_string(), ""));
        }
    }
    ensure!(
        !rows.values.is_empty(),
        "{}",
        notices
            .first()
            .map_or("控制器沒有回傳設備資訊", |r| &r.value)
    );
    for notice in notices {
        rows.push(notice);
    }
    Ok(rows.values)
}

pub(super) fn query(t: &Target, query: Query, mut visit: impl FnMut(&Entry)) -> Result<Report> {
    let commands: &[(&str, &[&str])] = match query {
        Query::Power => &[("power", &["chassis", "power", "status"])],
        Query::Boot => &[("boot", &["chassis", "bootparam", "get", "5"])],
        Query::Events => &[
            ("log-service", &["sel", "info"]),
            ("events", &["sel", "elist"]),
        ],
        Query::Hardware => &[("fru", &["fru", "print"]), ("sdr", &["sdr", "info"])],
        Query::Firmware => &[("firmware", &["mc", "info"])],
        Query::Network => &[("network", &["lan", "print"])],
    };
    let deadline = Instant::now() + Duration::from_secs(35);
    let mut report = Report::default();
    for &(kind, args) in commands {
        let mut lines = Vec::new();
        match command(t, args, "USER", deadline, |line| {
            if !matches!(query, Query::Network)
                || !line
                    .split_once(':')
                    .is_some_and(|(key, _)| key.trim() == "SNMP Community String")
            {
                lines.push(line.to_owned());
            }
        }) {
            Ok(()) => {
                let mut data = serde_json::json!({ "lines": lines });
                if matches!(query, Query::Power)
                    && let Some(state @ ("on" | "off")) = lines
                        .first()
                        .and_then(|s| s.strip_prefix("Chassis Power is "))
                {
                    data["state"] = state.into();
                }
                let entry = Entry {
                    kind,
                    uri: None,
                    data,
                };
                visit(&entry);
                report.entries.push(entry);
            }
            Err(error) => report.notices.push(format!("{kind} · {error}")),
        }
    }
    ensure!(!report.entries.is_empty(), "{}", report.notices.join(" · "));
    Ok(report)
}

pub(super) fn power(t: &Target, action: PowerAction) -> Result<PowerReceipt> {
    let operation = match action {
        PowerAction::On => "on",
        PowerAction::GracefulShutdown => "soft",
        PowerAction::ForceOff => "off",
        PowerAction::ForceRestart => "reset",
        PowerAction::PowerCycle => "cycle",
        PowerAction::GracefulRestart => bail!("IPMI 無標準的正常重新啟動指令"),
    };
    command(
        t,
        &["chassis", "power", operation],
        "OPERATOR",
        Instant::now() + Duration::from_secs(15),
        |_| {},
    )?;
    Ok(PowerReceipt {
        receipt: "submitted",
        task_uri: None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sensor_units_and_health() {
        let rows = parse(
            "Inlet | 24.000 | degrees C | ok | na\nFan | na | RPM | ns | na\nTemp | 90.000 | degrees C | ucr | -15 | -5 | 0 | 70 | 85 | 95\nSwitch | 0x1 | discrete | 0x0080 | na",
        );
        assert_eq!(rows[0].unit, "degrees C");
        assert_eq!(rows[0].health, Some("ok"));
        assert!(rows[1].value.contains("ns"));
        assert_eq!(rows[1].available, Some(false));
        assert_eq!(rows[2].thresholds["lower_warning"], 0.0);
        assert_eq!(rows[2].thresholds["upper_critical"], 85.0);
        assert_eq!(rows[2].health, Some("critical"));
        assert_eq!(rows[3].health, None);
    }
}
