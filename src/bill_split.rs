//! 多人代墊與加權分帳。所有金額以最小單位的整數處理。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.bill-split";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Bill {
    decimals: u8,
    people: Vec<Person>,
    #[serde(default)]
    reduce_transfers: bool,
    #[serde(default)]
    groups: Vec<Group>,
    #[serde(default)]
    payments: Vec<Payment>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Payment {
    from: String,
    to: String,
    amount: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Group {
    name: String,
    amount: String,
    members: Vec<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Person {
    name: String,
    paid: String,
    shares: Option<u8>,
    personal: Option<String>,
}

fn amount(text: &str, decimals: u8) -> Result<i64> {
    let (whole, part) = text.split_once('.').unwrap_or((text, ""));
    ensure!(
        (1..=9).contains(&whole.len())
            && part.len() <= decimals as usize
            && !text.ends_with('.')
            && whole
                .bytes()
                .chain(part.bytes())
                .all(|c| c.is_ascii_digit()),
        "請輸入非負金額並核對小數位數"
    );
    let factor = 10i64.pow(decimals.into());
    Ok(whole.parse::<i64>()? * factor
        + match part.len() {
            0 => 0,
            1 => part.parse::<i64>()? * 10,
            _ => part.parse()?,
        })
}

type Entry = (usize, i64);

// 最少轉帳數等於非零人數減去最多可獨立結清的群組數。
// 每加入一人，若累計餘額回到零便完成一組。回溯後兩側按同一組序配對。
fn reorder(debt: &mut [Entry], credit: &mut [Entry]) {
    let n = debt.len() + credit.len();
    if n > 16 {
        // 限制子集合表的大小。大名單先比對大額，呼叫端會保留較短的方案。
        for side in [debt, credit] {
            side.sort_by_key(|&(_, amount)| std::cmp::Reverse(amount));
        }
        return;
    }
    let all: Vec<_> = debt.iter().chain(credit.iter()).copied().collect();
    let mut sums = vec![0i64; 1 << n];
    let mut groups = vec![0u8; 1 << n];
    let mut last = vec![0u8; 1 << n];
    for mask in 1usize..1 << n {
        let first = mask.trailing_zeros() as usize;
        let amount = all[first].1;
        sums[mask] = sums[mask & (mask - 1)] + if first < debt.len() { -amount } else { amount };
        let mut bits = mask;
        while bits != 0 {
            let i = bits.trailing_zeros();
            let score = groups[mask ^ (1 << i)] + u8::from(sums[mask] == 0);
            if score > groups[mask] || bits == mask {
                groups[mask] = score;
                last[mask] = i as u8;
            }
            bits &= bits - 1;
        }
    }
    let mut mask = (1usize << n) - 1;
    let (mut d, mut c) = (0, 0);
    while mask != 0 {
        let i = last[mask] as usize;
        if i < debt.len() {
            debt[d] = all[i];
            d += 1;
        } else {
            credit[c] = all[i];
            c += 1;
        }
        mask ^= 1 << i;
    }
}

fn settle(debt: &[Entry], mut credit: Vec<Entry>) -> Vec<(usize, usize, i64)> {
    let mut transfers = Vec::new();
    let mut next = 0;
    for &(i, mut due) in debt {
        while due > 0 {
            let (j, left) = &mut credit[next];
            let payment = due.min(*left);
            transfers.push((i, *j, payment));
            due -= payment;
            *left -= payment;
            if *left == 0 {
                next += 1;
            }
        }
    }
    transfers
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= 16384, "分帳資料過長");
    let Bill {
        decimals,
        mut people,
        groups,
        payments,
        reduce_transfers,
    } = serde_json::from_str(input)?;
    ensure!(
        matches!(decimals, 0 | 2) && (2..=32).contains(&people.len()),
        "請選擇 0 或 2 位小數，並輸入 2 至 32 人"
    );
    let mut names = std::collections::BTreeSet::new();
    let mut amounts = Vec::new();
    let mut personal = Vec::new();
    let mut weights = Vec::new();
    for person in &mut people {
        person.name = person.name.trim().to_owned();
        ensure!(
            (1..=32).contains(&person.name.chars().count())
                && !person.name.chars().any(char::is_control)
                && names.insert(person.name.clone()),
            "姓名不可空白、重複或超過 32 字"
        );
        amounts.push(amount(&person.paid, decimals)?);
        personal.push(amount(person.personal.as_deref().unwrap_or("0"), decimals)?);
        let weight = person.shares.unwrap_or(1);
        ensure!(weight <= 99, "每人份數為 0 至 99");
        weights.push(i64::from(weight));
    }
    let total: i64 = amounts.iter().sum();
    let sum: i64 = weights.iter().sum();
    ensure!(groups.len() <= 32, "分組費用最多 32 筆");
    let mut grouped = vec![0i64; people.len()];
    for group in &groups {
        let name = group.name.trim();
        ensure!(
            (1..=32).contains(&name.chars().count()) && !name.chars().any(char::is_control),
            "分組項目名稱須為 1 至 32 字"
        );
        let cost = amount(&group.amount, decimals)?;
        let members: std::collections::BTreeSet<_> =
            group.members.iter().map(|s| s.trim()).collect();
        ensure!(
            cost > 0
                && members.len() >= 2
                && members.len() == group.members.len()
                && members.iter().all(|&m| names.contains(m)),
            "分組費用須為正數，且至少選兩位不同的名單成員"
        );
        // 零頭依原始名單順序分配，不受勾選順序影響。
        let count = members.len() as i64;
        for (rank, (i, _)) in people
            .iter()
            .enumerate()
            .filter(|(_, p)| members.contains(p.name.as_str()))
            .enumerate()
        {
            grouped[i] += cost / count + i64::from((rank as i64) < cost % count);
        }
    }
    let group_total: i64 = grouped.iter().sum();
    let shared = total - personal.iter().sum::<i64>() - group_total;
    ensure!(shared >= 0, "個人與分組消費合計不可超過已付總額");
    ensure!(
        sum > 0 || (shared == 0 && total > 0),
        "有共同費用時至少一人須有份數"
    );
    let money = |n: i64| {
        if decimals == 0 {
            n.to_string()
        } else {
            format!(
                "{}{}.{:02}",
                if n < 0 { "-" } else { "" },
                n.abs() / 100,
                n.abs() % 100
            )
        }
    };
    // 全額指定給個人或分組時，即使沒有共同份數也能結算。
    let divisor = sum.max(1);
    let mut owed: Vec<_> = weights.iter().map(|w| shared * w / divisor).collect();
    let mut order: Vec<_> = (0..people.len()).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(shared * weights[i] % divisor));
    let extra = shared - owed.iter().sum::<i64>();
    for &i in order.iter().take(extra as usize) {
        owed[i] += 1;
    }
    ensure!(payments.len() <= 32, "已轉帳紀錄最多 32 筆");
    let index = |name: &str| {
        people.iter().position(|p| p.name == name.trim())
            .ok_or_else(|| anyhow::anyhow!("轉帳雙方須在名單內"))
    };
    let mut sent = vec![0i64; people.len()];
    let mut history = Vec::new();
    for payment in payments {
        let from = index(&payment.from)?;
        let to = index(&payment.to)?;
        let value = amount(&payment.amount, decimals)?;
        ensure!(from != to && value > 0, "轉帳雙方須不同且金額須為正數");
        sent[from] += value;
        sent[to] -= value;
        history.push(json!({"from":people[from].name,"to":people[to].name,"amount":money(value)}));
    }
    let mut debt = Vec::new();
    let mut credit = Vec::new();
    let has_personal = people.iter().any(|person| person.personal.is_some());
    let mut rows = Vec::new();
    for (i, p) in people.iter().enumerate() {
        let portion = owed[i];
        owed[i] += personal[i] + grouped[i];
        let net = amounts[i] - owed[i] + sent[i];
        if net < 0 {
            debt.push((i, -net));
        }
        if net > 0 {
            credit.push((i, net));
        }
        let mut row = json!({"name":p.name,"paid":money(amounts[i]),"shares":weights[i],"owed":money(owed[i]),"balance":money(net)});
        if !history.is_empty() {
            row["net_sent"] = json!(money(sent[i]));
        }
        if has_personal {
            row["personal"] = json!(money(personal[i]));
        }
        if group_total > 0 {
            row["grouped"] = json!(money(grouped[i]));
        }
        if has_personal || group_total > 0 {
            row["shared"] = json!(money(portion));
        }
        rows.push(row);
    }
    let mut plan = settle(&debt, credit.clone());
    let original = plan.len();
    let lower_bound = debt.len().max(credit.len());
    let exact = debt.len() + credit.len() <= 16;
    if reduce_transfers && original > lower_bound {
        reorder(&mut debt, &mut credit);
        let alternative = settle(&debt, credit);
        if alternative.len() < original {
            plan = alternative;
        }
    }
    let transfers: Vec<_> = plan.iter().map(|&(i, j, payment)| {
        json!({"from":people[i].name,"to":people[j].name,"amount":money(payment)})
    }).collect();
    let mut result = json!({"total":money(total),"people":rows,"transfers":transfers});
    if !history.is_empty() {
        result["payments"] = Value::Array(history);
    }
    if reduce_transfers {
        result["settlement"] = json!({"original":original,"count":plan.len(),
            "optimal":exact || plan.len()==lower_bound});
    }
    if group_total > 0 {
        result["grouped"] = json!(money(group_total));
    }
    if has_personal || group_total > 0 {
        result["shared"] = json!(money(shared));
    }
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args, [flag] if flag=="--help" || flag=="-h") {
        println!(
            r#"agenticos --split-bill [JSON|-]  省略時讀取標準輸入
personal 為個人消費金額字串。groups 選填最多 32 筆，例如 [{{"name":"飲料","amount":"30","members":["甲","乙"]}}]。
各組至少兩人均分，零頭依名單順序分配。扣除個人與分組消費後再按 shares 分攤共同費用。
payments 可記錄最多 32 筆已轉帳，例如 [{{"from":"乙","to":"甲","amount":"20"}}]，只調整餘額。
reduce_transfers 設為 true 可減少轉帳，非零餘額不超過 16 人時保證最少筆數。
範例  {{"decimals":0,"people":[{{"name":"甲","paid":"100","personal":"25"}},{{"name":"乙","paid":"0","shares":2}}]}}"#
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        None | Some("-") => {
            io::stdin().take(16385).read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
