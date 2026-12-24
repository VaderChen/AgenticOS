// 只在啟動階段讀取，避免主迴圈重複開啟時區檔案。
use agenticos::calc::world_time::zone_rule;
use anyhow::{Result, ensure};
use std::{env, fs, io::Read, os::unix::fs::OpenOptionsExt, path::Path};

const DEFAULT: &str = "Asia/Taipei";
struct Zone {
    id: Option<&'static str>,
    rule: Option<String>,
    source: &'static str,
}

fn named(value: &str, source: &'static str) -> Option<Zone> {
    let name = value.trim().trim_start_matches(':');
    let (_, name) = name.rsplit_once("/zoneinfo/").unwrap_or(("", name));
    let (id, rule) = zone_rule(name)?;
    Some(Zone {
        id: Some(id),
        rule: Some(rule.into()),
        source,
    })
}

fn read_setting(path: &Path) -> Option<String> {
    let mut bytes = String::new();
    let file = fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
        .ok()?;
    if !file.metadata().ok()?.is_file() {
        return None;
    }
    file.take(129).read_to_string(&mut bytes).ok()?;
    (bytes.len() <= 128).then_some(bytes)
}

fn manual(etc: &Path) -> Option<Zone> {
    let setting = read_setting(&etc.join("agenticos/clock-zone"))?;
    match setting.split_whitespace().collect::<Vec<_>>().as_slice() {
        ["v1", "0", id] => named(id, "manual"),
        _ => None,
    }
}

fn automatic(etc: &Path, device: Option<&str>, tz: Option<&str>) -> Zone {
    if let Some(z) = device.and_then(|s| named(s, "device")) {
        return z;
    }
    if let Some(tz) = tz {
        if let Some(z) = named(tz, "TZ") {
            return z;
        }
        // 保留空字串（UTC）、POSIX 規則及指定的檔案路徑。
        if !tz.contains('/') || tz.contains(',') || tz.trim_start_matches(':').starts_with('/') {
            return Zone {
                id: None,
                rule: Some(tz.to_owned()),
                source: "TZ",
            };
        }
    }
    let local = etc.join("localtime");
    if let Some(zone) = fs::read_link(&local)
        .ok()
        .and_then(|p| named(p.to_str()?, "localtime"))
    {
        return zone;
    }
    if let Some(zone) = read_setting(&etc.join("timezone")).and_then(|s| named(&s, "timezone")) {
        return zone;
    }
    if local.is_file()
        && fs::File::open(&local).is_ok_and(|mut f| {
            let mut magic = [0; 4];
            f.read_exact(&mut magic).is_ok() && &magic == b"TZif"
        })
    {
        return Zone {
            id: None,
            rule: None,
            source: "localtime",
        };
    }
    named(DEFAULT, "default").expect("映像的預設時區必須收錄在 IANA 資料庫")
}

const HINT: &str = "/run/agenticos-network-zone";
const DISABLED: &str = "/etc/agenticos/no-network-zone";

fn validate_hint(value: &serde_json::Value, now: jiff::Timestamp) -> Result<Zone> {
    use anyhow::Context;
    ensure!(value["success"] == true, "未取得網路時區");
    let country = value["country_code"].as_str().context("缺少地區代號")?;
    let name = value["timezone"]["id"].as_str().context("缺少時區")?;
    let offset = value["timezone"]["offset"].as_i64().context("缺少時差")?;
    let valid = include_str!("../../../assets/zone-country.tsv")
        .lines()
        .any(|line| line.split_once('\t') == Some((country, name)));
    ensure!(valid, "網路地區與時區不符");
    let zone = agenticos::calc::world_time::resolve(name)?;
    ensure!(
        i64::from(zone.to_offset(now).seconds()) == offset,
        "網路時差與時區規則不符"
    );
    named(name, "network").context("不支援此時區")
}

fn network_zone() -> Result<Zone> {
    use std::time::Duration;
    let client = reqwest::blocking::Client::builder()
        .timeout(Duration::from_secs(5))
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .build()?;
    let mut response = client
        .get("https://ipwho.is/?fields=success,country_code,timezone.id,timezone.offset")
        .send()?
        .error_for_status()?;
    let mut data = Vec::new();
    response.by_ref().take(4097).read_to_end(&mut data)?;
    ensure!(data.len() <= 4096, "網路時區回應過大");
    validate_hint(&serde_json::from_slice(&data)?, jiff::Timestamp::now())
}

fn tunnel_active(interfaces: &Path) -> bool {
    fs::read_dir(interfaces)
        .into_iter()
        .flatten()
        .flatten()
        .any(|entry| {
            let name = entry.file_name();
            // TUN/TAP 可以任意命名，仍有核心提供的 tun_flags。
            let tunnel = ["tun", "tap", "wg", "tailscale", "ppp", "utun", "vpn", "zt"]
                .iter()
                .any(|prefix| name.as_encoded_bytes().starts_with(prefix.as_bytes()))
                || entry.path().join("tun_flags").exists();
            tunnel
                && !fs::read_to_string(entry.path().join("operstate"))
                    .is_ok_and(|state| state.trim() == "down")
        })
}

fn allow_refresh() -> bool {
    env::var("AGENTICOS_ZONE_SOURCE").as_deref() == Ok("default")
        && manual(Path::new("/etc")).is_none()
        && !Path::new(DISABLED).exists()
        && !tunnel_active(Path::new("/sys/class/net"))
}

fn refresh() -> Result<()> {
    use std::io::Write;
    use std::os::unix::fs::PermissionsExt;
    if !allow_refresh() {
        return Ok(());
    }
    let hint = network_zone()?;
    // 查詢期間使用者可能已改用手動時區、停用定位或接上 VPN。
    if !allow_refresh() {
        return Ok(());
    }
    let mut file = tempfile::NamedTempFile::new_in("/run")?;
    writeln!(file, "{} {}", hint.id.unwrap(), hint.rule.unwrap())?;
    file.as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    file.persist(HINT)?;
    Ok(())
}

pub(super) fn initialize() {
    let arg = env::args_os().nth(1);
    let desktop = arg.as_deref() == Some("--linux-desktop".as_ref());
    let query = arg.as_deref() == Some("--time-zone".as_ref());
    let etc = Path::new("/etc");
    let tz = env::var("TZ").ok();
    let tool = !desktop && !query;
    if tool {
        // 一般工具沿用桌面傳來的即時設定，不重設使用者在終端機指定的 TZ。
        if !cfg!(target_os = "linux")
            || tz
                .as_deref()
                .is_some_and(|s| !s.contains('/') || s.contains(','))
            || !etc.join("agenticos/version").is_file()
        {
            return;
        }
    }
    let device = env::var("AGENTICOS_DEVICE_ZONE").ok();
    let mut auto = automatic(etc, device.as_deref(), tz.as_deref());
    // 桌面傳入 POSIX 規則時才補回城市。使用者明確指定的 IANA 名稱
    // 優先，即使另一城市也使用相同規則（例如台北與上海）。
    if query
        && auto.source == "TZ"
        && let Ok(id) = env::var("AGENTICOS_CLOCK_ZONE")
        && let Some(mut current) = named(&id, "device")
        && current.rule == tz
    {
        current.source = match env::var("AGENTICOS_CLOCK_SOURCE").as_deref() {
            Ok("network") => "network",
            Ok("default") => "default",
            Ok("manual") => "manual",
            _ => "device",
        };
        auto = current;
    }
    if auto.source == "default"
        && !Path::new(DISABLED).exists()
        && let Some(value) = read_setting(Path::new(HINT))
        && let Some(hint) = value
            .split_whitespace()
            .next()
            .and_then(|id| named(id, "network"))
    {
        auto = hint;
    }
    let selected = if tool && tz.is_some() {
        None
    } else {
        manual(etc)
    };
    let active = selected.as_ref().unwrap_or(&auto);
    // SAFETY: 僅由 main 開頭呼叫，尚無其他執行緒或環境變數借用。
    unsafe {
        if let Some(rule) = &active.rule {
            env::set_var("TZ", rule);
        } else {
            env::remove_var("TZ");
        }
        if let Some(id) = auto.id {
            env::set_var("AGENTICOS_DEVICE_ZONE", id);
        } else {
            env::remove_var("AGENTICOS_DEVICE_ZONE");
        }
        if desktop {
            // 手動設定生效時，仍保留原本的裝置規則供切回自動時使用。
            env::set_var(
                "AGENTICOS_DEVICE_RULE",
                auto.rule.as_deref().unwrap_or(":/etc/localtime"),
            );
        }
        env::set_var("AGENTICOS_ZONE_SOURCE", auto.source);
    }
}

// 只比對資料來源。相同時差不能推斷城市，預設值也不能佐證網路定位。
fn compare(
    local: Option<&str>,
    source: &str,
    offset: i32,
    network: &str,
    network_offset: i32,
) -> &'static str {
    if matches!(source, "default" | "network") {
        "no_independent_source"
    } else if offset != network_offset {
        "different_offset"
    } else if local == Some(network) {
        "match"
    } else if local.is_some() {
        "different_zone"
    } else {
        "offset_only"
    }
}

pub(super) fn report(args: &[String]) -> Result<()> {
    if args == ["refresh"] {
        return refresh();
    }
    if args == ["locate"] {
        let z = network_zone()?;
        println!("{}", z.id.unwrap());
        return Ok(());
    }
    let check = args == ["locate", "--json"];
    ensure!(
        args.is_empty() || args == ["--json"] || check,
        "用法 agenticos --time-zone [--json | locate [--json] | refresh]"
    );
    let hint = if check { Some(network_zone()?) } else { None };
    let zone = manual(Path::new("/etc"));
    let id = zone
        .as_ref()
        .and_then(|z| z.id.map(str::to_owned))
        .or_else(|| env::var("AGENTICOS_DEVICE_ZONE").ok());
    let source = if zone.is_some() {
        "manual".to_string()
    } else {
        env::var("AGENTICOS_ZONE_SOURCE")?
    };
    let now = chrono::Local::now();
    let offset = now.offset().local_minus_utc();
    if args.is_empty() {
        println!(
            "{}  {}  ({source})",
            id.as_deref().unwrap_or("本機規則"),
            now.format("%Y-%m-%d %H:%M:%S %:z")
        );
    } else {
        let mut report = serde_json::json!({
            "zone":id,"source":source,"offset_seconds":offset,"local_time":now.to_rfc3339()
        });
        if let Some(network) = hint {
            let name = network.id.expect("網路時區已有地區名稱");
            let instant = jiff::Timestamp::from_second(now.timestamp())?;
            let seconds = agenticos::calc::world_time::resolve(name)?
                .to_offset(instant)
                .seconds();
            report["network"] = serde_json::json!({"zone":name,"offset_seconds":seconds});
            report["comparison"] = compare(id.as_deref(), &source, offset, name, seconds).into();
        }
        println!("{report}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn detects_active_tunnels_even_when_renamed() {
        let root = tempfile::tempdir().unwrap();
        let net = root.path();
        let link = net.join("office");
        fs::create_dir(&link).unwrap();
        fs::write(link.join("operstate"), "up\n").unwrap();
        assert!(!tunnel_active(net));
        fs::write(link.join("tun_flags"), "0x1001\n").unwrap();
        assert!(tunnel_active(net));
        fs::write(link.join("operstate"), "down\n").unwrap();
        assert!(!tunnel_active(net));
        fs::create_dir(net.join("wg0")).unwrap();
        assert!(tunnel_active(net));
        fs::write(net.join("wg0/operstate"), "unknown\n").unwrap();
        assert!(tunnel_active(net));
    }

    #[test]
    fn distinguish_shared_offsets_and_estimates_from_independent_confirmation() {
        let against_taipei =
            |city, source, offset| compare(city, source, offset, "Asia/Taipei", 28800);
        let taipei = Some("Asia/Taipei");
        assert_eq!(against_taipei(taipei, "device", 28800), "match");
        assert_eq!(against_taipei(None, "TZ", 28800), "offset_only");
        assert_eq!(
            against_taipei(Some("Asia/Shanghai"), "manual", 28800),
            "different_zone"
        );
        assert_eq!(
            against_taipei(Some("Asia/Tokyo"), "timezone", 32400),
            "different_offset"
        );
        for source in ["default", "network"] {
            assert_eq!(
                against_taipei(taipei, source, 28800),
                "no_independent_source"
            );
        }
    }

    #[test]
    fn verify_geography_and_current_dst_before_applying() {
        let sample = |country: &str, zone: &str, seconds: i64| {
            json!({
            "success":true, "country_code":country, "timezone":{"id":zone,"offset":seconds}})
        };
        let winter = "2026-01-01T16:01Z".parse().unwrap();
        let summer = "2026-07-01T16:01Z".parse().unwrap();
        let taipei = sample("TW", "Asia/Taipei", 28800);
        assert_eq!(
            validate_hint(&taipei, winter).unwrap().id,
            Some("Asia/Taipei")
        );
        assert!(validate_hint(&sample("TW", "Asia/Shanghai", 28800), summer).is_err());
        assert!(validate_hint(&sample("TW", "Asia/Taipei", -28800), summer).is_err());
        assert!(validate_hint(&sample("US", "America/New_York", -14400), winter).is_err());
        assert!(validate_hint(&sample("US", "America/New_York", -14400), summer).is_ok());
        assert!(validate_hint(&json!({"success":false}), winter).is_err());
    }

    #[test]
    fn honors_system_configuration_without_tzdata() {
        let tmp = tempfile::tempdir().unwrap();
        let etc = tmp.path();
        assert_eq!(automatic(etc, None, None).source, "default");
        fs::write(etc.join("timezone"), "Asia/Shanghai\n").unwrap();
        assert_eq!(automatic(etc, None, None).id, Some("Asia/Shanghai"));
        std::os::unix::fs::symlink("../usr/share/zoneinfo/Asia/Taipei", etc.join("localtime"))
            .unwrap();
        assert_eq!(automatic(etc, None, None).id, Some("Asia/Taipei"));
        assert_eq!(automatic(etc, None, Some("ROC")).id, Some("Asia/Taipei"));
        assert_eq!(
            automatic(etc, None, Some(":Asia/Tokyo")).rule.as_deref(),
            Some("JST-9")
        );
        assert_eq!(
            automatic(etc, Some("Asia/Taipei"), Some("UTC0"))
                .rule
                .as_deref(),
            Some("CST-8")
        );
        assert_eq!(
            automatic(etc, None, Some("EAST-14")).rule.as_deref(),
            Some("EAST-14")
        );
        assert_eq!(automatic(etc, None, Some("")).rule.as_deref(), Some(""));
    }
}
