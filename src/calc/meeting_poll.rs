//! 依各候選時段的回覆排名。只計算，不送出邀請或修改行事曆。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashSet,
    io::{self, Read},
};

pub(crate) const ID: &str = "office.meeting-poll";
pub(crate) const HELP: &str = r#"時段投票。request 為 JSON 字串，例如 {"slots":["週一","週三"],"people":[{"name":"甲","votes":"Y?","required":true},{"name":"乙","votes":"YN"}],"minimum":2}。依時段順序填 Y 可、? 待定、N 不可、- 未回覆。1 至 12 個時段、1 至 64 人。minimum 預設 1。必到者均可且達最低人數才列入推薦，並列全數保留。只統計，不發送邀請。"#;
const LIMIT: usize = 65536;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Poll {
    slots: Vec<String>,
    people: Vec<Person>,
    minimum: Option<usize>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Person {
    name: String,
    votes: String,
    #[serde(default)]
    required: bool,
}
#[derive(Default)]
struct Count {
    yes: usize,
    maybe: usize,
    pending: usize,
    no: usize,
    blocked: bool,
    waiting: bool,
}
impl Count {
    fn rank(&self, minimum: usize) -> (u8, usize, usize, usize) {
        let level = if self.blocked || self.yes + self.maybe + self.pending < minimum {
            0
        } else if self.waiting || self.yes < minimum {
            1
        } else {
            2
        };
        (level, self.yes, self.maybe, self.pending)
    }
}
fn labels<'a>(values: impl Iterator<Item = &'a str>, field: &str) -> Result<()> {
    let mut seen = HashSet::new();
    for (i, s) in values.enumerate() {
        ensure!(
            !s.trim().is_empty()
                && s.len() <= 80
                && !s.contains(char::is_control)
                && seen.insert(s.trim()),
            "第 {} 個{field}空白、重複、含控制字元或超過 80 位元組",
            i + 1
        );
    }
    Ok(())
}
pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "請求超過 64 KiB");
    let poll: Poll = serde_json::from_str(input)?;
    let minimum = poll.minimum.unwrap_or(1);
    ensure!(
        (1..=12).contains(&poll.slots.len()) && (1..=64).contains(&poll.people.len()),
        "請提供 1 至 12 個時段與 1 至 64 位成員"
    );
    ensure!(
        (1..=poll.people.len()).contains(&minimum),
        "最低人數須介於 1 與總人數之間"
    );
    labels(poll.slots.iter().map(String::as_str), "時段")?;
    labels(poll.people.iter().map(|p| p.name.as_str()), "成員名稱")?;
    let mut counts: Vec<_> = poll.slots.iter().map(|_| Count::default()).collect();
    for (i, p) in poll.people.iter().enumerate() {
        ensure!(
            p.votes.len() == counts.len(),
            "第 {} 人須為每個時段各填一個回覆",
            i + 1
        );
        for (c, vote) in counts.iter_mut().zip(p.votes.bytes()) {
            match vote.to_ascii_uppercase() {
                b'Y' => c.yes += 1,
                b'N' => {
                    c.no += 1;
                    c.blocked |= p.required;
                }
                b'?' => {
                    c.maybe += 1;
                    c.waiting |= p.required;
                }
                b'-' => {
                    c.pending += 1;
                    c.waiting |= p.required;
                }
                _ => anyhow::bail!("第 {} 人含未知回覆，請使用 Y、?、N 或 -", i + 1),
            }
        }
    }
    let mut order: Vec<_> = (0..counts.len()).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(counts[i].rank(minimum)));
    let best = counts[order[0]].rank(minimum);
    let mut recommended = Vec::new();
    let mut ready = 0;
    let mut items = Vec::with_capacity(order.len());
    for i in order {
        let c = &counts[i];
        let rank = c.rank(minimum);
        if rank.0 == 2 {
            ready += 1;
            if rank == best {
                recommended.push(i);
            }
        }
        let status = ["unavailable", "waiting", "ready"][rank.0 as usize];
        items.push(json!({
            "index": i, "slot": poll.slots[i].trim(), "status": status,
            "yes": c.yes, "maybe": c.maybe, "no": c.no, "pending": c.pending,
            "required_blocked": c.blocked, "required_waiting": c.waiting
        }));
    }
    Ok(
        json!({"participants":poll.people.len(),"minimum":minimum,"ready":ready,"recommended":recommended,"items":items}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("--help" | "-h") => return Ok(println!("agenticos --meeting-poll [JSON|-]\n{HELP}")),
        None | Some("-") => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn required_quorum_and_ties() -> Result<()> {
        let mut q = json!({"minimum":2,"slots":["a","b","c","d","e"],"people":[
            {"name":"甲","votes":"N?YyY","required":true},{"name":"乙","votes":"YYYYN"},{"name":"丙","votes":"YY--N"}]});
        let r = calculate(&q.to_string())?;
        assert_eq!(r["recommended"], json!([2, 3]));
        assert_eq!(r["items"][2]["status"], "waiting");
        assert_eq!(r["items"][3]["required_blocked"], true);
        assert_eq!(r["items"][4]["status"], "unavailable");
        q["minimum"] = json!(3);
        assert_eq!(calculate(&q.to_string())?["recommended"], json!([]));
        for votes in ["", "YYYY", "XYN--", "Y?N--Y"] {
            q["people"][0]["votes"] = json!(votes);
            assert!(calculate(&q.to_string()).is_err());
        }
        Ok(())
    }
}
