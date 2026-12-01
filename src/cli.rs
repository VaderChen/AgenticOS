use super::Tool;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    net::{IpAddr, ToSocketAddrs},
    os::unix::fs::PermissionsExt,
    path::PathBuf,
    process::Command,
    time::{Duration, Instant},
};

const COMMANDS: &[(&str, &str, &[&str])] = &[
    (
        "curl",
        "Fetch a public HTTPS URL with GET. Return the HTTP status and up to 32 KiB of text. Use this to read a public API or page.",
        &["url"],
    ),
    (
        "head",
        "Return the first 1 to 200 lines of input text.",
        &["text", "lines"],
    ),
    (
        "tail",
        "Return the last 1 to 200 lines of input text.",
        &["text", "lines"],
    ),
    (
        "grep",
        "Return input lines containing a literal pattern.",
        &["text", "pattern"],
    ),
    (
        "wc",
        "Count lines, words and bytes in input text, in that order.",
        &["text"],
    ),
    ("sort", "Sort input lines using the C locale.", &["text"]),
    (
        "uniq",
        "Remove adjacent duplicate lines in input text.",
        &["text"],
    ),
    (
        "sha256sum",
        "Calculate the SHA-256 checksum of the exact UTF-8 input.",
        &["text"],
    ),
    (
        "ip",
        "Show this Linux host's local network interface addresses (ip -brief address).",
        &[],
    ),
    (
        "ss",
        "Show this Linux host's socket statistics (ss -s).",
        &[],
    ),
];
fn executable(name: &str) -> Option<PathBuf> {
    ["/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin"]
        .iter()
        .map(|dir| PathBuf::from(dir).join(name))
        .find(|p| {
            p.metadata()
                .is_ok_and(|m| m.is_file() && m.permissions().mode() & 0o111 != 0)
        })
}
pub(super) fn tools() -> Vec<Tool> {
    COMMANDS
        .iter()
        .filter(|(n, _, _)| executable(n).is_some())
        .map(|(n, d, p)| Tool::new("cli", n, d, p))
        .collect()
}
fn public(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v) => {
            let [a, b, c, _] = v.octets();
            !matches!(a, 0 | 10 | 127 | 224..=255)
                && !matches!(
                    (a, b),
                    (100, 64..=127) | (169, 254) | (172, 16..=31) | (192, 168) | (198, 18..=19)
                )
                && !matches!(
                    (a, b, c),
                    (192, 0, 0 | 2) | (192, 88, 99) | (198, 51, 100) | (203, 0, 113)
                )
        }
        IpAddr::V6(v) => {
            let s = v.segments();
            (s[0] & 0xe000) == 0x2000
                && s[0] != 0x2002
                && !(s[0] == 0x2001 && (s[1] < 0x200 || s[1] == 0xdb8))
                && s[0] != 0x3fff
        }
    }
}
fn configure_curl(cmd: &mut Command, raw: &str) -> Result<()> {
    ensure!(raw.len() <= 4096, "網址過長");
    let url = url::Url::parse(raw)?;
    ensure!(
        url.scheme() == "https"
            && url.port_or_known_default() == Some(443)
            && url.username().is_empty()
            && url.password().is_none(),
        "請提供公開 HTTPS 網址"
    );
    cmd.args([
        "--disable",
        "--globoff",
        "--silent",
        "--noproxy",
        "*",
        "--proto",
        "=https",
        "--connect-timeout",
        "4",
        "--max-time",
        "10",
        "--max-filesize",
        "32768",
    ]);
    match url.host().context("網址缺少主機")? {
        url::Host::Domain(name) => {
            let addresses: Vec<_> = (name, 443).to_socket_addrs()?.map(|a| a.ip()).collect();
            ensure!(
                !addresses.is_empty() && addresses.iter().copied().all(public),
                "網址未解析為公開位址"
            );
            let ip = addresses
                .iter()
                .find(|a| a.is_ipv4())
                .unwrap_or(&addresses[0]);
            let address = if ip.is_ipv6() {
                format!("[{ip}]")
            } else {
                ip.to_string()
            };
            cmd.args(["--resolve", &format!("{name}:443:{address}")]);
        }
        url::Host::Ipv4(ip) => ensure!(public(ip.into()), "請提供公開網路位址"),
        url::Host::Ipv6(ip) => ensure!(public(ip.into()), "請提供公開網路位址"),
    }
    cmd.args(["--write-out", "\n%{http_code}", "--url", url.as_str()]);
    Ok(())
}
pub(super) fn run(
    name: &str,
    args: &BTreeMap<String, String>,
    until: Option<Instant>,
) -> Result<Value> {
    let input = args.get("text").map_or("", String::as_str);
    ensure!(input.len() <= 32768, "輸入文字超過 32 KiB");
    let mut cmd = Command::new(executable(name).context("裝置上找不到指令")?);
    cmd.env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C");
    match name {
        "curl" => configure_curl(&mut cmd, &args["url"])?,
        "head" | "tail" => {
            let count = args["lines"].parse::<u16>()?;
            ensure!((1..=200).contains(&count), "行數須介於 1 到 200");
            cmd.args(["-n", &count.to_string()]);
        }
        "grep" => {
            cmd.args(["-F", "-e", &args["pattern"]]);
        }
        "ip" => {
            cmd.args(["-brief", "address"]);
        }
        "ss" => {
            cmd.arg("-s");
        }
        "wc" | "sort" | "uniq" | "sha256sum" => {}
        _ => anyhow::bail!("未知的 CLI 工具"),
    }
    let deadline = Instant::now() + Duration::from_secs(12);
    let (status, out) = crate::process::bounded_output(
        &mut cmd,
        input.as_bytes(),
        &Default::default(),
        32780,
        Some(until.map_or(deadline, |t| t.min(deadline))),
    )?;
    ensure!(
        status.success() || (name == "grep" && status.code() == Some(1)),
        "{name} 執行失敗（結束碼 {:?}）",
        status.code()
    );
    let text = String::from_utf8(out).context("指令回傳非 UTF-8 資料")?;
    if name == "curl" {
        let (body, code) = text.rsplit_once('\n').context("缺少 HTTP 狀態碼")?;
        return Ok(json!({"http_status":code.parse::<u16>()?,"body":body}));
    }
    Ok(json!({"stdout":text,"exit_code":status.code()}))
}
