use agenticos::monitor::neighbors::{self, Family};
use anyhow::{Result, bail};
use std::io::{self, Write};

pub(super) const USAGE: &str = "用法  agenticos-monitor neighbors [all|ipv4|ipv6] [--json]";

pub(super) fn print(args: &[String]) -> Result<()> {
    let mode = args.last().map(String::as_str);
    let json = mode == Some("--json");
    let ui = mode == Some("--ui-events");
    let family = match &args[..args.len() - usize::from(json || ui)] {
        [] => Family::All,
        [family] if family == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [family] => Family::parse(family)?,
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    if ui {
        writeln!(out, "BEGIN\tneighbors")?;
    } else if !json {
        writeln!(out, "IP\tINTERFACE\tLINK_ADDRESS\tSTATE")?;
    }
    let mut entries = Vec::new();
    let mut displayed = 0;
    let mut limited = false;
    neighbors::read(family, |entry| {
        let link = entry.link_address.as_deref().unwrap_or("—");
        let state = entry.state.unwrap_or("—");
        if ui {
            if displayed < 256 {
                let family = if entry.address.is_ipv4() {
                    "IPv4"
                } else {
                    "IPv6"
                };
                writeln!(
                    out,
                    "M\tneighbor\t{}\t{link}\t{family}\t{state}\t{}",
                    entry.address, entry.interface,
                )?;
                displayed += 1;
            } else {
                limited = true;
            }
        } else if json {
            entries.push(entry);
        } else {
            writeln!(
                out,
                "{}\t{}\t{link}\t{state}",
                entry.address, entry.interface
            )?;
        }
        Ok(())
    })?;
    if ui {
        if limited {
            writeln!(out, "LIMIT")?;
        }
        writeln!(out, "END")?;
    } else if json {
        serde_json::to_writer(&mut out, &entries)?;
        writeln!(out)?;
    }
    out.flush()?;
    Ok(())
}
