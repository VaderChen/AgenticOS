//! 離線網段計算。位址數使用十進位字串，避免 JSON 用戶端損失精度。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};

pub(crate) const ID: &str = "utilities.subnet";

fn number(ip: IpAddr) -> u128 {
    match ip {
        IpAddr::V4(v) => u32::from(v) as u128,
        IpAddr::V6(v) => u128::from(v),
    }
}

fn network(input: &str) -> Result<(bool, u32, u128, u128)> {
    let Some((address, prefix)) = input.split_once('/') else {
        bail!("請輸入 IP 與前綴長度，例如 192.168.1.2/24")
    };
    let ip: IpAddr = address
        .parse()
        .map_err(|_| anyhow::anyhow!("IP 格式錯誤"))?;
    let v4 = ip.is_ipv4();
    let bits = if v4 { 32 } else { 128 };
    let p = prefix
        .parse::<u32>()
        .ok()
        .filter(|&p| p <= bits && prefix.len() <= 3 && prefix.bytes().all(|b| b.is_ascii_digit()))
        .ok_or_else(|| anyhow::anyhow!("前綴長度應為 0 至 {bits}"))?;
    let host = bits - p;
    let wildcard = if host == 128 {
        u128::MAX
    } else {
        (1u128 << host) - 1
    };
    let base = number(ip) & !wildcard;
    let end = base | wildcard;
    Ok((v4, p, base, end))
}

pub fn calculate(query: &str) -> Result<Value> {
    let mut parts = query.split_ascii_whitespace();
    let (v4, p, base, end) = network(parts.next().unwrap_or_default())?;
    let bits = if v4 { 32 } else { 128 };
    let host = bits - p;
    let wildcard = end - base;
    let format_ip = |v: u128| {
        if v4 {
            Ipv4Addr::from(v as u32).to_string()
        } else {
            Ipv6Addr::from(v).to_string()
        }
    };
    let count = wildcard
        .checked_add(1)
        .map(|v| v.to_string())
        .unwrap_or_else(|| "340282366920938463463374607431768211456".into());
    let mut result = json!({"family":if v4 {4}else{6},"cidr":format!("{}/{p}",format_ip(base)),
        "first":format_ip(base),"last":format_ip(end),"addresses":count,"children":[]});
    if v4 {
        result["mask"] = json!(format_ip(!wildcard));
        let reserved = u128::from(p < 31);
        result["host_first"] = json!(format_ip(base + reserved));
        result["host_last"] = json!(format_ip(end - reserved));
        result["hosts"] = json!((wildcard + 1 - 2 * reserved).to_string());
        if p < 31 {
            result["broadcast"] = json!(format_ip(end));
        }
    }
    if host > 0 {
        let child = |v| format!("{}/{}", format_ip(v), p + 1);
        result["children"] = json!([child(base), child(base + (1u128 << (host - 1)))]);
    }
    if let Some(check) = parts.next() {
        if check.contains('/') {
            let (family, q, start, stop) = network(check)?;
            ensure!(family == v4, "兩個網段需使用相同 IP 版本");
            let contains = base <= start && stop <= end;
            let inside = start <= base && end <= stop;
            let relation = match (contains, inside) {
                (true, true) => "equal",
                (true, false) => "contains",
                (false, true) => "within",
                _ => "disjoint",
            };
            let first = base.min(start);
            let last = end.max(stop);
            let suffix = u128::BITS - (first ^ last).leading_zeros();
            let cover = bits - suffix;
            // 沿路只切分含排除目標的那一半，保留每一層的兄弟網段。
            let mut remaining = Vec::new();
            if contains {
                for depth in p + 1..=q {
                    let bit = 1u128 << (bits - depth);
                    remaining.push(((start & !(bit - 1)) ^ bit, depth));
                }
                remaining.sort_unstable();
            } else if !inside {
                remaining.push((base, p));
            }
            let remaining: Vec<_> = remaining
                .into_iter()
                .map(|(ip, depth)| format!("{}/{depth}", format_ip(ip)))
                .collect();
            // 已對齊的 CIDR 若互不包含，只有同層的兩個兄弟網段能無損合併。
            result["contains"] = json!(contains);
            result["comparison"] = json!({
                "cidr":format!("{}/{q}",format_ip(start)),
                "relation":relation,
                "remaining":remaining,
                "overlap":if contains { Some(format!("{}/{q}",format_ip(start))) }
                    else if inside { Some(format!("{}/{p}",format_ip(base))) } else { None },
                "cover":format!("{}/{cover}",format_ip(first & u128::MAX.checked_shl(suffix).unwrap_or(0))),
                "exact":contains || inside || (p == q && p == cover+1)
            });
        } else {
            let other: IpAddr = check
                .parse()
                .map_err(|_| anyhow::anyhow!("待檢查位址格式錯誤"))?;
            ensure!(other.is_ipv4() == v4, "兩個位址需使用相同 IP 版本");
            result["contains"] = json!((base..=end).contains(&number(other)));
        }
    }
    ensure!(parts.next().is_none(), "最多檢查一個位址");
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [s] if s == "-h" || s == "--help" => println!(
            "agenticos --subnet IP/前綴長度 [待檢查位址或網段]\n比較網段時 comparison.remaining 列出第一個網段扣除第二個後的 CIDR。\n例如 agenticos --subnet 2001:db8::1/64 2001:db8::2"
        ),
        [_] | [_, _] => println!("{}", calculate(&args.join(" "))?),
        _ => bail!("請提供網段，可另加一個待檢查位址或網段"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn compare_networks() -> Result<()> {
        for (query, relation, cover, exact) in [
            ("10.1.2.3/24 10.1.3.9/24", "disjoint", "10.1.2.0/23", true),
            ("10.1.1.0/24 10.1.2.0/24", "disjoint", "10.1.0.0/22", false),
            ("::/128 ffff::/16", "disjoint", "::/0", false),
            ("::/1 8000::/1", "disjoint", "::/0", true),
            ("::/0 ::1/128", "contains", "::/0", true),
            ("::1/128 ::/0", "within", "::/0", true),
            ("::1/128 ::1/128", "equal", "::1/128", true),
        ] {
            let result = calculate(query)?;
            let cmp = &result["comparison"];
            assert_eq!(cmp["relation"], relation);
            assert_eq!(cmp["cover"], cover);
            assert_eq!(cmp["exact"], exact);
            assert_eq!(cmp["overlap"].is_null(), relation == "disjoint");
        }
        for query in ["::/0 1.1.1.1/32", "::/0 ::/129", "::/0 ::/1/2"] {
            assert!(calculate(query).is_err());
        }
        Ok(())
    }

    #[test]
    fn boundaries() -> Result<()> {
        let net = calculate("10.2.3.254/23 10.2.4.0")?;
        assert_eq!(net["hosts"], "510");
        assert_eq!(net["mask"], "255.255.254.0");
        assert_eq!(net["contains"], false);
        assert_eq!(net["children"], json!(["10.2.2.0/24", "10.2.3.0/24"]));
        assert_eq!(calculate("0.0.0.0/0")?["addresses"], "4294967296");
        assert_eq!(calculate("255.255.255.255/31")?["hosts"], "2");
        assert_eq!(calculate("127.0.0.1/32")?["hosts"], "1");
        assert_eq!(calculate("::/0")?["children"][1], "8000::/1");
        assert_eq!(calculate("::1/128 ::1")?["contains"], true);
        for s in [
            "",
            "::/129",
            "1.2.3.4/33",
            "::/1 0.0.0.0",
            "::/0 :: ::",
            "::/+1",
        ] {
            assert!(calculate(s).is_err());
        }
        Ok(())
    }
}
