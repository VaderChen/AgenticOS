//! 以整數單位規劃不可拆分的項目。每批保留相同的固定開銷。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const MEETING: &str = "office.agenda";
pub(crate) const BACKUP: &str = "utilities.backup-volumes";
pub(crate) const PACK: &str = "utilities.packing";
pub(crate) const CONTEXT: &str = "development.context-plan";

pub(crate) fn manifest(id: &str) -> Result<crate::apps::Manifest> {
    let (category, [zh, en, ja, ko], mode) = match id {
        MEETING => (
            "productivity",
            [
                "會議議程分場",
                "Meeting Agenda",
                "会議の議題配分",
                "회의 안건 배분",
            ],
            "meeting",
        ),
        BACKUP => (
            "utilities",
            [
                "備份分卷規劃",
                "Backup Volumes",
                "バックアップ分割計画",
                "백업 분할 계획",
            ],
            "backup",
        ),
        PACK => (
            "utilities",
            ["行李分裝", "Luggage Planner", "荷物の振り分け", "짐 분배"],
            "packing",
        ),
        CONTEXT => (
            "development",
            [
                "模型上下文分批",
                "Context Planner",
                "コンテキスト分割",
                "컨텍스트 분할",
            ],
            "context",
        ),
        _ => anyhow::bail!("未知的分批工具"),
    };
    crate::apps::parse(
        &json!({"format":1,"revision":1,"id":id,"category":category,
 "name":{"zh-TW":zh,"en":en,"ja":ja,"ko":ko},"fields":[],"actions":[],
 "view":{"type":"web","html":include_str!("../apps/batch-plan/index.html").replace("@MODE@",mode)
 .replace("@NAMES@", &serde_json::to_string(&[en,zh,ja,ko])?.replace('&',"&amp;").replace('\'',"&#39;")),
 "script":include_str!("../apps/batch-plan/app.js")}})
        .to_string(),
    )
}

pub(crate) const HELP: &str = r#"分批規劃會議議程、備份分卷、行李或模型上下文。request 是 JSON 字串，例如 {"capacity":8192,"reserve":2048,"items":[{"name":"文件","size":5000},{"name":"工具結果","size":2000}]}。capacity 是每批上限，reserve 是每批固定預留量（預設 0，須小於上限），模型請計入共用提示與輸出。統一用整數分鐘、MiB、克或 token。上限及 size 為 1 至 1000000000000，1 至 256 項。strategy 預設 ordered 依序分批，compact 由大到小優先放入剩餘空間最少且放得下的批次，不保證最少批。oversized 列出無法放入單批的項目，complete 表示全數排入，index 從 0 起算。僅試算。"#;
const LIMIT: usize = 65536;
#[derive(Default, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Strategy {
    #[default]
    Ordered,
    Compact,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    capacity: u64,
    #[serde(default)]
    reserve: u64,
    #[serde(default)]
    strategy: Strategy,
    items: Vec<Item>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    name: String,
    size: u64,
}

/// 依各項實際佔用量分組，回傳每組餘量、原始索引和超額索引。
/// 檔案服務會先把封存標頭算入佔用量。
pub fn partition(
    sizes: &[u64],
    usable: u64,
    compact: bool,
) -> (Vec<(u64, Vec<usize>)>, Vec<usize>) {
    let mut order: Vec<_> = (0..sizes.len()).collect();
    if compact {
        order.sort_by_key(|&i| std::cmp::Reverse(sizes[i]));
    }
    let mut batches: Vec<(u64, Vec<usize>)> = vec![];
    let mut oversized = vec![];
    for index in order {
        let size = &sizes[index];
        if *size > usable {
            oversized.push(index);
            continue;
        }
        let target = if compact {
            batches
                .iter()
                .enumerate()
                .filter(|(_, b)| b.0 >= *size)
                .min_by_key(|(_, b)| b.0)
                .map(|(i, _)| i)
        } else {
            batches
                .len()
                .checked_sub(1)
                .filter(|&i| batches[i].0 >= *size)
        };
        let slot = target.unwrap_or_else(|| {
            batches.push((usable, vec![]));
            batches.len() - 1
        });
        batches[slot].0 -= size;
        batches[slot].1.push(index);
    }
    (batches, oversized)
}

pub(crate) fn calculate(text: &str) -> Result<Value> {
    ensure!(text.len() <= LIMIT, "輸入超過 64 KiB");
    let Request {
        capacity,
        reserve,
        strategy,
        items,
    } = serde_json::from_str(text)?;
    let valid = 1..=1_000_000_000_000;
    ensure!(
        valid.contains(&capacity) && reserve < capacity,
        "請檢查容量與預留量"
    );
    ensure!((1..=256).contains(&items.len()), "請提供 1 至 256 個項目");
    let usable = capacity - reserve;
    let compact = matches!(strategy, Strategy::Compact);
    for index in 0..items.len() {
        let Item { name, size } = &items[index];
        let name = name.trim();
        ensure!(
            valid.contains(size)
                && !name.is_empty()
                && name.chars().count() <= 100
                && !name.contains(char::is_control),
            "第 {} 項名稱或數值無效",
            index + 1
        );
    }
    let sizes: Vec<_> = items.iter().map(|item| item.size).collect();
    let (groups, skipped) = partition(&sizes, usable, compact);
    let rows = |indices: Vec<usize>| {
        indices
            .into_iter()
            .map(|index| {
                let item = &items[index];
                json!({"index":index,"name":item.name.trim(),"size":item.size})
            })
            .collect::<Vec<_>>()
    };
    let oversized = rows(skipped);
    let batches:Vec<_>=groups.into_iter().map(|(remaining,indices)|{
        json!({"remaining":remaining,"used":usable-remaining,"items":rows(indices)})
    }).collect();
    Ok(
        json!({"capacity":capacity,"reserve":reserve,"usable":usable,"count":batches.len(),"batches":batches,"oversized":oversized,"complete":oversized.is_empty()}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --batch-plan [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
