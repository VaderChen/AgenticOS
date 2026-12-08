//! 目前檔案系統所見的 DNS 解析器設定。解析過程不送出查詢。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fs::File,
    io::{ErrorKind, Read, Write},
    net::IpAddr,
    path::Path,
};

const PATH: &str = "/etc/resolv.conf";
const LIMIT: u64 = 16 * 1024;

#[derive(Debug, PartialEq, Eq, Serialize)]
pub struct Nameserver {
    pub address: String,
    pub loopback: bool,
}

impl Nameserver {
    fn parse(value: &str) -> Option<Self> {
        let (address, zone) = value
            .split_once('%')
            .map_or((value, None), |(address, zone)| (address, Some(zone)));
        let ip = address.parse::<IpAddr>().ok()?;
        let address = match zone {
            None => ip.to_string(),
            Some(zone)
                if ip.is_ipv6()
                    && !zone.is_empty()
                    && zone.len() < libc::IF_NAMESIZE
                    && zone.bytes().all(|ch| {
                        ch.is_ascii_alphanumeric() || matches!(ch, b'_' | b'-' | b'.')
                    }) =>
            {
                format!("{ip}%{zone}")
            }
            Some(_) => return None,
        };
        Some(Self {
            address,
            loopback: ip.is_loopback(),
        })
    }
}

#[derive(Default, Serialize)]
pub struct Configuration {
    pub file_present: bool,
    pub nameservers: Vec<Nameserver>,
    pub search_domains: Vec<String>,
    pub options: Vec<String>,
    pub invalid_nameserver_lines: usize,
}

impl Configuration {
    pub fn write_ui_events(&self, output: &mut impl Write) -> std::io::Result<()> {
        if !self.file_present {
            return writeln!(output, "ERR\tmissing");
        }
        let invalid = self.invalid_nameserver_lines.to_string();
        let servers = self.nameservers.iter().map(|server| {
            let kind = if server.loopback { "local" } else { "server" };
            (kind, server.address.as_str())
        });
        let domains = self
            .search_domains
            .iter()
            .map(|domain| ("search", domain.as_str()));
        let options = self
            .options
            .iter()
            .map(|option| ("option", option.as_str()));
        let warnings =
            (self.invalid_nameserver_lines != 0).then_some(("invalid", invalid.as_str()));
        let mut count = 0;
        let mut limited = false;
        for (kind, value) in warnings
            .into_iter()
            .chain(servers)
            .chain(domains)
            .chain(options)
        {
            if count == 64 {
                limited = true;
                break;
            }
            if value.len() > 255 {
                limited = true;
                continue;
            }
            writeln!(output, "CONFIG\t{kind}\t{value}")?;
            count += 1;
        }
        writeln!(output, "END\t{}", u8::from(limited))
    }

    pub(crate) fn server(&self, requested: &str) -> Result<&str> {
        let entry = if requested.is_empty() {
            self.nameservers.first()
        } else {
            let requested = Nameserver::parse(requested).context("請指定 IPv4 或 IPv6 DNS 位址")?;
            self.nameservers.iter().find(|server| **server == requested)
        };
        entry
            .map(|server| server.address.as_str())
            .context("找不到已配置的 DNS 伺服器，可先查 dns_config")
    }
}

fn read_at(path: &Path) -> Result<Configuration> {
    let file = match File::open(path) {
        Ok(file) => file,
        Err(error) if error.kind() == ErrorKind::NotFound => return Ok(Configuration::default()),
        Err(error) => return Err(error).with_context(|| format!("無法讀取 {}", path.display())),
    };
    let mut text = String::new();
    file.take(LIMIT + 1).read_to_string(&mut text)?;
    ensure!(text.len() as u64 <= LIMIT, "DNS 設定檔過大");
    let mut config = Configuration {
        file_present: true,
        ..Configuration::default()
    };
    for line in text.lines() {
        let line = line.split(['#', ';']).next().unwrap_or_default();
        let mut fields = line.split_ascii_whitespace();
        match fields.next() {
            Some("nameserver") => {
                if let Some(server) = fields.next().and_then(Nameserver::parse) {
                    config.nameservers.push(server);
                } else {
                    config.invalid_nameserver_lines += 1;
                }
            }
            // domain 與 search 共同設定搜尋列表，記錄檔案中最後一項。
            Some(keyword @ ("search" | "domain")) => {
                let limit = if keyword == "domain" { 1 } else { usize::MAX };
                config.search_domains = fields
                    .take(limit)
                    .filter(|field| !field.chars().any(char::is_control))
                    .map(str::to_owned)
                    .collect();
            }
            Some("options") => config.options.extend(
                fields
                    .filter(|field| !field.chars().any(char::is_control))
                    .map(str::to_owned),
            ),
            _ => {}
        }
    }
    Ok(config)
}

pub fn read() -> Result<Configuration> {
    read_at(Path::new(PATH))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn reads_ordered_resolvers_scoped_addresses_and_file_options() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("resolv.conf");
        assert!(!read_at(&path)?.file_present);
        fs::write(
            &path,
            "# test\n domain earlier.test\n search office.test lab.test # comment\n \
             nameserver 127.0.0.53\n nameserver fe80:0000::5%eth0\n nameserver 192.0.2.53 ; comment\n \
             nameserver 192.0.2.53%eth0\n nameserver\n nameserver -junk\n \
             options timeout:2 rotate\n options ndots:3\n",
        )?;
        let config = read_at(&path)?;
        assert!(config.file_present);
        assert_eq!(config.search_domains, ["office.test", "lab.test"]);
        assert_eq!(config.options, ["timeout:2", "rotate", "ndots:3"]);
        assert_eq!(config.invalid_nameserver_lines, 3);
        assert_eq!(config.nameservers.len(), 3);
        assert!(config.nameservers[0].loopback);
        assert!(!config.nameservers[1].loopback && !config.nameservers[2].loopback);
        assert_eq!(config.server("")?, "127.0.0.53");
        assert_eq!(config.server("fe80:0000::5%eth0")?, "fe80::5%eth0");
        assert!(config.server("192.0.2.54").is_err());
        let mut events = Vec::new();
        config.write_ui_events(&mut events)?;
        assert_eq!(
            String::from_utf8(events)?,
            "CONFIG\tinvalid\t3\nCONFIG\tlocal\t127.0.0.53\nCONFIG\tserver\tfe80::5%eth0\n\
             CONFIG\tserver\t192.0.2.53\nCONFIG\tsearch\toffice.test\nCONFIG\tsearch\tlab.test\n\
             CONFIG\toption\ttimeout:2\nCONFIG\toption\trotate\nCONFIG\toption\tndots:3\nEND\t0\n"
        );
        fs::write(&path, " ".repeat(LIMIT as usize + 1))?;
        assert!(read_at(&path).is_err());
        Ok(())
    }

    #[test]
    fn dns_configuration_events_report_display_limits() -> Result<()> {
        let mut events = Vec::new();
        Configuration::default().write_ui_events(&mut events)?;
        assert_eq!(events, b"ERR\tmissing\n");

        let config = Configuration {
            file_present: true,
            options: vec!["a".repeat(255); 65],
            ..Configuration::default()
        };
        events.clear();
        config.write_ui_events(&mut events)?;
        let events = String::from_utf8(events)?;
        assert_eq!(events.lines().count(), 65);
        assert_eq!(events.lines().last(), Some("END\t1"));
        Ok(())
    }
}
