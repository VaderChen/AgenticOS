use super::{LIMITS, Metric, Target};
use anyhow::{Context, Result, bail, ensure};
use std::{
    io::Read,
    path::Path,
    process::{Command, Stdio},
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

fn command(t: &Target, args: &[&str], deadline: Instant) -> Result<String> {
    ensure!(Instant::now() < deadline, "IPMI 讀取逾時");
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
    let mut child = Command::new(path)
        .args([
            "-I",
            "lanplus",
            "-C",
            &t.cipher.to_string(),
            "-L",
            "USER",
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
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .context("無法啟動 IPMItool")?;
    let stdout = child.stdout.take().context("無法開啟 IPMI 輸出")?;
    let stderr = child.stderr.take().context("無法開啟 IPMI 診斷")?;
    let reader = thread::spawn(move || output(stdout, 1024 * 1024));
    let errors = thread::spawn(move || output(stderr, 32768));
    let status = loop {
        if let Some(status) = child.try_wait()? {
            break Some(status);
        }
        if Instant::now() >= deadline {
            let _ = child.kill();
            let _ = child.wait();
            break None;
        }
        thread::sleep(Duration::from_millis(40));
    };
    let raw = reader
        .join()
        .map_err(|_| anyhow::anyhow!("IPMI 讀取中斷"))??;
    let errors = errors
        .join()
        .map_err(|_| anyhow::anyhow!("IPMI 診斷中斷"))??;
    let status = status.context("IPMI 讀取逾時")?;
    if !status.success() {
        let message = String::from_utf8_lossy(&errors).to_ascii_lowercase();
        if message.contains("insufficient privilege") {
            bail!("IPMI 控制器拒絕此讀取指令的權限");
        }
        if message.contains("unauthorized name") || message.contains("hmac is invalid") {
            bail!("IPMI 控制器未接受登入憑證");
        }
        bail!("IPMI RMCP+ 讀取失敗，請核對控制器及加密套件 {}", t.cipher);
    }
    ensure!(raw.len() <= 1024 * 1024, "IPMI 回應超過限制");
    Ok(String::from_utf8_lossy(&raw).into_owned())
}

pub(super) fn read(t: &Target) -> Result<Vec<Metric>> {
    let result = parse(&command(
        t,
        &["sensor", "list"],
        Instant::now() + Duration::from_secs(35),
    )?);
    ensure!(!result.is_empty(), "控制器沒有回傳感測器");
    Ok(result)
}

pub(super) fn inventory(t: &Target) -> Result<Vec<Metric>> {
    let deadline = Instant::now() + Duration::from_secs(35);
    let mut rows = vec![];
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
        match command(t, &args, deadline) {
            Ok(raw) => {
                for (key, value) in raw.lines().filter_map(|line| line.split_once(':')) {
                    let (key, value) = (key.trim(), value.trim());
                    if fields.contains(&key) && !value.is_empty() {
                        rows.push(Metric::text("inventory", key, value, ""));
                    }
                }
            }
            Err(e) => notices.push(Metric::text("notice", name, &e.to_string(), "")),
        }
    }
    ensure!(
        !rows.is_empty(),
        "{}",
        notices
            .first()
            .map_or("控制器沒有回傳設備資訊", |r| &r.value)
    );
    rows.extend(notices);
    Ok(rows)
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
