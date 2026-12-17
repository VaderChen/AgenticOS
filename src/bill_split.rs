//! 多人代墊與加權分帳。所有金額以最小單位的整數處理。
use anyhow::{Context, Result, ensure};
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
    coordinator: Option<String>,
    statement_for: Option<String>,
    #[serde(default)]
    include_tsv: bool,
    #[serde(default)]
    groups: Vec<Group>,
    #[serde(default)]
    payments: Vec<Payment>,
    #[serde(default)]
    expenses: Vec<Expense>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Expense {
    refund: Option<String>,
    name: String,
    payer: String,
    beneficiary: Option<String>,
    amount: String,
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
    payer: Option<String>,
    shares: Option<Vec<u8>>,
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

// 金額與份數均已驗證。穩定排序讓餘數相同者依原名單順序取得零頭。
fn allocate(cost: i64, weights: &[i64]) -> Vec<i64> {
    let divisor = weights.iter().sum::<i64>().max(1);
    let mut parts: Vec<_> = weights.iter().map(|w| cost * w / divisor).collect();
    let mut order: Vec<_> = (0..weights.len()).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(cost * weights[i] % divisor));
    let extra = cost - parts.iter().sum::<i64>();
    for &i in order.iter().take(extra as usize) {
        parts[i] += 1;
    }
    parts
}

// 使用已依對帳單範圍篩選的結果，避免匯出其他成員的交易。
fn attach_tables(result: &mut Value, table: Option<String>, zero: &str) -> Result<()> {
    let Some(table) = table else { return Ok(()) };
    use std::fmt::Write;
    let mut ledger = String::from("from\tto\tpaid\tpending");
    for key in ["payments", "transfers"] {
        if let Some(entries) = result[key].as_array() {
            for entry in entries {
                let amount = entry["amount"].as_str().context("轉帳金額格式錯誤")?;
                let (paid, pending) = if key == "payments" { (amount, zero) } else { (zero, amount) };
                write!(ledger, "\n'{}\t'{}\t{}\t{}",
                    entry["from"].as_str().context("缺少付款人")?,
                    entry["to"].as_str().context("缺少收款人")?, paid, pending)?;
            }
        }
    }
    result["tsv"] = Value::String(table);
    result["ledger_tsv"] = Value::String(ledger);
    Ok(())
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= 16384, "分帳資料過長");
    let Bill {
        decimals,
        mut people,
        expenses,
        groups,
        payments,
        reduce_transfers,
        coordinator,
        statement_for,
        include_tsv,
    } = serde_json::from_str(input)?;
    ensure!(
        matches!(decimals, 0 | 2) && (2..=32).contains(&people.len()),
        "請選擇 0 或 2 位小數，並輸入 2 至 32 人"
    );
    let mut names = std::collections::BTreeMap::new();
    let mut amounts = Vec::new();
    let mut personal = Vec::new();
    let mut weights = Vec::new();
    for person in &mut people {
        person.name = person.name.trim().to_owned();
        ensure!(
            (1..=32).contains(&person.name.chars().count())
                && !person.name.chars().any(char::is_control)
                && names.insert(person.name.clone(), amounts.len()).is_none(),
            "姓名不可空白、重複或超過 32 字"
        );
        amounts.push(amount(&person.paid, decimals)?);
        personal.push(amount(person.personal.as_deref().unwrap_or("0"), decimals)?);
        let weight = person.shares.unwrap_or(1);
        ensure!(weight <= 99, "每人份數為 0 至 99");
        weights.push(i64::from(weight));
    }
    ensure!(expenses.len() <= 32, "逐筆代墊最多 32 筆");
    let mut receipts = Vec::with_capacity(expenses.len());
    for expense in expenses {
        let name = expense.name.trim();
        ensure!(
            (1..=32).contains(&name.chars().count()) && !name.chars().any(char::is_control),
            "代墊項目名稱須為 1 至 32 字"
        );
        let &payer = names.get(expense.payer.trim())
            .ok_or_else(|| anyhow::anyhow!("代墊人須在名單內"))?;
        let value = amount(&expense.amount, decimals)?;
        ensure!(value > 0, "代墊金額須為正數");
        let refund = amount(expense.refund.as_deref().unwrap_or("0"), decimals)?;
        ensure!(refund <= value, "退款不能超過該筆代墊金額");
        let value = value - refund;
        amounts[payer] += value;
        let beneficiary = expense.beneficiary.as_deref().map(|person| {
            names.get(person.trim()).copied()
                .ok_or_else(|| anyhow::anyhow!("負擔人須在名單內"))
        }).transpose()?;
        if let Some(i) = beneficiary {
            personal[i] += value;
        }
        receipts.push((name.to_owned(), payer, value, beneficiary, refund));
    }
    let sum: i64 = weights.iter().sum();
    ensure!(groups.len() <= 32, "分組費用最多 32 筆");
    let mut grouped = vec![0i64; people.len()];
    let details = groups.iter().any(|g| g.shares.is_some() || g.payer.is_some());
    let mut breakdown = Vec::new();
    for group in &groups {
        let name = group.name.trim();
        ensure!(
            (1..=32).contains(&name.chars().count()) && !name.chars().any(char::is_control),
            "分組項目名稱須為 1 至 32 字"
        );
        let cost = amount(&group.amount, decimals)?;
        ensure!(
            cost > 0 && (2..=people.len()).contains(&group.members.len()),
            "分組費用須為正數，且至少選兩位不同的名單成員"
        );
        if let Some(shares) = &group.shares {
            ensure!(
                shares.len() == group.members.len() && shares.iter().all(|v| (1..=99).contains(v)),
                "分組份數須與成員一一對應，每人 1 至 99 份"
            );
        }
        let mut units = vec![0i64; people.len()];
        for (j, member) in group.members.iter().enumerate() {
            let &i = names.get(member.trim())
                .ok_or_else(|| anyhow::anyhow!("分組成員須在名單內"))?;
            ensure!(units[i] == 0, "同組成員不可重複");
            units[i] = group.shares.as_ref().map_or(1, |v| i64::from(v[j]));
        }
        let payer = if let Some(raw) = &group.payer {
            let &index = names.get(raw.trim()).ok_or_else(|| anyhow::anyhow!("分組代墊人須在名單內"))?;
            amounts[index] += cost;
            Some(index)
        } else {
            None
        };
        let parts = allocate(cost, &units);
        for (subtotal, part) in grouped.iter_mut().zip(&parts) {
            *subtotal += part;
        }
        if details {
            breakdown.push((name, cost, units, parts, payer));
        }
    }
    let total: i64 = amounts.iter().sum();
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
    let mut owed = allocate(shared, &weights);
    ensure!(payments.len() <= 32, "已轉帳紀錄最多 32 筆");
    let index = |name: &str| {
        names.get(name.trim()).copied()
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
    let has_personal = people.iter().any(|person| person.personal.is_some())
        || receipts.iter().any(|entry| entry.3.is_some());
    let mut rows = Vec::new();
    let mut table = include_tsv.then(|| {
        String::from("name\tshares\tpaid\tpersonal\tgrouped\tshared\towed\tnet_sent\tbalance")
    });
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
        if let Some(tsv) = &mut table {
            if statement_for.as_ref().is_none_or(|name| name.trim() == p.name) {
                // 姓名一律以文字輸入，避免試算表執行公式或省略前導零。
                use std::fmt::Write;
                write!(
                    tsv, "\n'{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                    p.name, weights[i], money(amounts[i]), money(personal[i]), money(grouped[i]),
                    money(portion), money(owed[i]), money(sent[i]), money(net)
                )?;
            }
        }
        rows.push(row);
    }
    let coordinator = if let Some(name) = coordinator {
        ensure!(!reduce_transfers, "指定收付人與減少轉帳不能同時使用");
        Some(*names.get(name.trim()).ok_or_else(|| anyhow::anyhow!("收付人須為名單成員"))?)
    } else {
        None
    };
    // 先收後付。收付人本身的餘額由收付差額結清。
    let mut plan = if let Some(hub) = coordinator {
        let mut via = Vec::with_capacity(people.len() - 1);
        for &(i, value) in &debt {
            if i != hub {
                via.push((i, hub, value));
            }
        }
        for &(i, value) in &credit {
            if i != hub {
                via.push((hub, i, value));
            }
        }
        via
    } else {
        settle(&debt, credit.clone())
    };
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
    // 先完成全員結算，再擷取個人明細。收付人即使餘額為零也可能仍有兩筆待辦。
    if let Some(name) = statement_for {
        let name = name.trim();
        let &index = names.get(name).ok_or_else(|| anyhow::anyhow!("對帳單須指定名單中的成員"))?;
        let related = |entry: &Value| entry["from"] == name || entry["to"] == name;
        let mut result = json!({
            "person": rows[index],
            "payments": history.iter().filter(|entry| related(entry)).collect::<Vec<_>>(),
            "transfers": transfers.iter().filter(|entry| related(entry)).collect::<Vec<_>>()
        });
        attach_tables(&mut result, table, if decimals == 0 { "0" } else { "0.00" })?;
        return Ok(result);
    }
    let mut result = json!({"total":money(total),"people":rows,"transfers":transfers});
    if let Some(hub) = coordinator {
        result["coordinator"] = json!(people[hub].name);
    }
    if !receipts.is_empty() {
        result["expenses"] = Value::Array(receipts.into_iter().map(|(name, payer, value, beneficiary, refund)| {
            let mut row = json!({"name":name,"payer":people[payer].name,"amount":money(value)});
            if refund > 0 {
                row["gross"] = json!(money(value + refund));
                row["refund"] = json!(money(refund));
            }
            if let Some(i) = beneficiary {
                row["beneficiary"] = json!(people[i].name);
            }
            row
        }).collect());
    }
    if !history.is_empty() {
        result["payments"] = Value::Array(history);
    }
    attach_tables(&mut result, table, if decimals == 0 { "0" } else { "0.00" })?;
    if reduce_transfers {
        result["settlement"] = json!({"original":original,"count":plan.len(),
            "optimal":exact || plan.len()==lower_bound});
    }
    if details {
        result["groups"] = Value::Array(breakdown.into_iter().map(|(name, cost, units, parts, payer)| {
            let members: Vec<_> = people.iter().enumerate().filter(|(i, _)| units[*i] > 0)
                .map(|(i,p)| json!({"name":p.name,"shares":units[i],"owed":money(parts[i])})).collect();
            let mut row = json!({"name":name,"amount":money(cost),"members":members});
            if let Some(i) = payer {
                row["payer"] = json!(people[i].name);
            }
            row
        }).collect());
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
include_tsv 為 true 時另附 tsv 分攤表與 ledger_tsv 逐筆轉帳表（from、to、paid、pending），姓名以單引號標記純文字。
statement_for 指定成員姓名，只回傳個人明細 person、已轉帳 payments 和待收付 transfers。
expenses 可逐筆加入最多 32 筆代墊，例如 [{{"name":"車資","payer":"甲","amount":"80"}}]，另加到 paid，請勿重複輸入。
personal 為個人消費金額字串。groups 選填最多 32 筆，例如 [{{"name":"飲料","amount":"30","members":["甲","乙"]}}]。
各組至少兩人，預設均分。填 payer 會另加到該人的已付金額，省略表示已計入。可在各組填 shares 陣列，例如 [2,1]，依 members 順序各填 1 至 99 份。扣除個人與分組消費後再按 shares 分攤共同費用。
payments 可記錄最多 32 筆已轉帳，例如 [{{"from":"乙","to":"甲","amount":"20"}}]，只調整餘額。
coordinator 可指定名單內一人統收統付，先收款再付款，不能與 reduce_transfers:true 並用。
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
