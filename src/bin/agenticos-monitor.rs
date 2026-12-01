use agenticos::monitor::{self, Metric, Protocol, Target, local::Sampler};
use anyhow::{Context, Result, bail, ensure};
use std::{
    env, fs,
    io::{self, BufRead, IsTerminal, Write},
    os::fd::AsRawFd,
    path::Path,
    time::Duration,
};
fn clean(s: &str) -> String {
    s.chars()
        .map(|c| if c.is_control() { ' ' } else { c })
        .take(500)
        .collect()
}
fn prompt(label: &str, secret: bool) -> Result<String> {
    let stdin = io::stdin();
    let tty = stdin.is_terminal();
    let fd = stdin.as_raw_fd();
    let mut old = std::mem::MaybeUninit::<libc::termios>::uninit();
    let saved = if tty && secret {
        ensure!(
            unsafe { libc::tcgetattr(fd, old.as_mut_ptr()) } == 0,
            "無法關閉密碼回顯"
        );
        let old = unsafe { old.assume_init() };
        let mut hidden = old;
        hidden.c_lflag &= !libc::ECHO;
        ensure!(
            unsafe { libc::tcsetattr(fd, libc::TCSANOW, &hidden) } == 0,
            "無法關閉密碼回顯"
        );
        Some(old)
    } else {
        None
    };
    if tty {
        eprint!("{label} ");
        let _ = io::stderr().flush();
    }
    let mut input = String::new();
    let res = stdin.lock().read_line(&mut input);
    if let Some(old) = saved {
        unsafe { libc::tcsetattr(fd, libc::TCSANOW, &old) };
        eprintln!();
    }
    ensure!(res? > 0 && input.len() <= 8192, "輸入中斷或過長");
    Ok(input.trim_end_matches(['\r', '\n']).into())
}
fn add(args: &[String], dir: &Path) -> Result<()> {
    let form = args.first().is_some_and(|s| s == "--form") || args.is_empty();
    let mut vals = if form {
        vec![
            prompt("Protocol (redfish/ipmi)", false)?,
            prompt("Name", false)?,
            prompt("Endpoint", false)?,
            prompt("User", false)?,
        ]
    } else {
        args.to_vec()
    };
    if form && args.len() > 1 {
        vals.extend_from_slice(&args[1..]);
    }
    ensure!(
        vals.len() == 4 || vals.len() == 6,
        "add redfish|ipmi NAME ENDPOINT USER [--ca PEM | --cipher 17|3]"
    );
    let proto = match vals[0].as_str() {
        "redfish" => Protocol::Redfish,
        "ipmi" => Protocol::Ipmi,
        _ => bail!("協議僅支援 redfish 或 ipmi"),
    };
    let mut cipher = monitor::default_cipher();
    let ca = match &vals[4..] {
        [] => None,
        [flag, file] if flag == "--ca" && proto == Protocol::Redfish => {
            ensure!(fs::metadata(file)?.len() <= 65536, "CA 檔案過大");
            Some(fs::read_to_string(file)?)
        }
        [flag, suite] if flag == "--cipher" && proto == Protocol::Ipmi => {
            cipher = suite.parse()?;
            None
        }
        _ => bail!("Redfish 可指定 --ca，IPMI 可指定 --cipher"),
    };
    let t = Target {
        protocol: proto,
        endpoint: vals[2].clone(),
        username: vals[3].clone(),
        password: prompt("Password", true)?,
        ca_pem: ca,
        cipher,
    };
    monitor::save(dir, &vals[1], &t)?;
    println!("OK");
    Ok(())
}
fn display(rows: &[Metric], format: &str) -> Result<()> {
    match format {
        "--json" => println!("{}", serde_json::to_string(rows)?),
        "--ui" | "--ui-v2" => {
            println!("BEGIN");
            for m in rows {
                print!(
                    "M\t{}\t{}\t{}\t{}",
                    clean(&m.key),
                    clean(&m.label),
                    clean(&m.value),
                    clean(&m.unit)
                );
                if format == "--ui-v2" {
                    let state = if m.available == Some(false)
                        && m.health != Some("critical")
                        && m.health != Some("warning")
                    {
                        "unavailable"
                    } else {
                        m.health.unwrap_or("")
                    };
                    print!("\t{state}");
                    for key in monitor::LIMITS {
                        print!("\t");
                        if let Some(value) = m.thresholds.get(key) {
                            print!("{value}");
                        }
                    }
                }
                println!();
            }
            println!("END");
        }
        _ => {
            for m in rows {
                println!("{:<28} {} {}", m.label, m.value, m.unit);
            }
        }
    }
    io::stdout().flush()?;
    Ok(())
}
fn main_result() -> Result<()> {
    let args: Vec<_> = env::args().skip(1).collect();
    let op = args.first().map(String::as_str).unwrap_or("read");
    let dir = monitor::directory()?;
    match op {
        "add" => return add(&args[1..], &dir),
        "list" => {
            println!("local");
            for t in monitor::targets(&dir)? {
                println!("{t}");
            }
            return Ok(());
        }
        "remove" => {
            let id = args.get(1).context("請指定控制器名稱")?;
            ensure!(monitor::valid_name(id), "名稱無效");
            fs::remove_file(dir.join(format!("{id}.json")))?;
            return Ok(());
        }
        "read" | "watch" | "inventory" => {}
        "--help" | "-h" => {
            println!(
                "agenticos-monitor read|watch [local|NAME] [--json]\nagenticos-monitor inventory NAME [--json]\nagenticos-monitor watch NAME --inventory [--json]\nagenticos-monitor list\nagenticos-monitor add redfish NAME HTTPS_ORIGIN USER [--ca PEM]\nagenticos-monitor add ipmi NAME HOST[:PORT] USER [--cipher 17|3]\nagenticos-monitor remove NAME"
            );
            return Ok(());
        }
        _ => bail!("未知指令，請使用 --help"),
    }
    let name = args
        .iter()
        .skip(1)
        .find(|s| !s.starts_with("--"))
        .map(String::as_str)
        .unwrap_or("local");
    let format = args
        .iter()
        .find(|s| matches!(s.as_str(), "--json" | "--ui" | "--ui-v2"))
        .map(String::as_str)
        .unwrap_or("");
    let inventory = op == "inventory" || args.iter().any(|v| v == "--inventory");
    ensure!(
        !inventory || name != "local",
        "設備資訊需要已登錄的管理控制器名稱"
    );
    if matches!(format, "--ui" | "--ui-v2") {
        println!("S\tlocal");
        for n in monitor::targets(&dir)? {
            println!("S\t{n}");
        }
        io::stdout().flush()?;
    }
    let t = if name == "local" {
        None
    } else {
        Some(monitor::load(&dir, name)?)
    };
    let mut sampler = Sampler::default();
    let mut first = true;
    loop {
        let rows = if let Some(t) = &t {
            if inventory { t.inventory() } else { t.read() }
        } else if first {
            sampler.initial()
        } else {
            sampler.sample()
        };
        match rows {
            Ok(rows) => display(&rows, format)?,
            Err(e) if op == "watch" && matches!(format, "--ui" | "--ui-v2") => {
                println!("ERR\t{}", clean(&e.to_string()));
                io::stdout().flush()?
            }
            Err(e) => return Err(e),
        }
        first = false;
        if op != "watch" {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(if t.is_some() { 15 } else { 1 }));
    }
}
fn main() {
    if let Err(e) = main_result() {
        eprintln!("{e}");
        std::process::exit(1);
    }
}
