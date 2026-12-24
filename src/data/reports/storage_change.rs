//! 以分組鍵合併兩份容量清單。比較時不開啟清單裡的檔案，也不推測搬移或更名。
use super::{Inventory, MAX_INPUT, Size, StorageFilters, delimited_rows, page, visit_files};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};
use std::path::Path;

impl Inventory {
    pub(super) fn from_list(
        data: &str,
        format: Option<&str>,
        group: &str,
        scope: &Path,
        filters: StorageFilters<'_>,
    ) -> Result<Self> {
        let mut files = Self::new(filters)?;
        for (i, row) in delimited_rows(data, format)?.iter().enumerate() {
            let n = i + 1;
            ensure!(row.len() == 2, "第 {n} 列需要位元組和路徑");
            let bytes = row[0]
                .trim()
                .parse::<u64>()
                .with_context(|| format!("第 {n} 列大小無效"))?;
            // 清單接受 Windows 分隔符，直接掃描則依作業系統解讀檔名。
            let path = row[1].replace('\\', "/");
            files
                .add(group, scope, Path::new(&path), bytes)
                .with_context(|| format!("第 {n} 列路徑或分組無效"))?;
        }
        Ok(files)
    }

    pub(super) fn changes(
        &self,
        before: &Self,
        group: &str,
        offset: usize,
        limit: usize,
    ) -> Result<Value> {
        // 容量最多 100000 個 u64，差值可精確放入 i128。僅借用現有名稱，分頁後再產生 JSON。
        let mut items = Vec::with_capacity(self.groups.len().max(before.groups.len()));
        let mut summary = self.total.summary();
        let mut added = 0;
        let mut removed = 0;
        let mut changed = 0;
        let mut peak = 0;
        let empty = Size::default();
        // BTreeMap 已依名稱和類型排序。雙指標合併只走一次，排序暫存不複製名稱和統計量。
        let mut left = before.groups.iter().peekable();
        let mut right = self.groups.iter().peekable();
        while left.peek().is_some() || right.peek().is_some() {
            let order = match (left.peek(), right.peek()) {
                (Some((a, _)), Some((b, _))) => a.cmp(b),
                (Some(_), None) => std::cmp::Ordering::Less,
                _ => std::cmp::Ordering::Greater,
            };
            let (key, prior, current) = match order {
                std::cmp::Ordering::Less => {
                    let (key, value) = left.next().unwrap();
                    (key, value, &empty)
                }
                std::cmp::Ordering::Greater => {
                    let (key, value) = right.next().unwrap();
                    (key, &empty, value)
                }
                std::cmp::Ordering::Equal => {
                    let (key, old) = left.next().unwrap();
                    (key, old, right.next().unwrap().1)
                }
            };
            let delta = current.bytes as i128 - prior.bytes as i128;
            peak = peak.max(delta.unsigned_abs());
            if prior.count == 0 {
                added += 1;
            } else if current.count == 0 {
                removed += 1;
            } else if delta != 0 || prior.count != current.count {
                changed += 1;
            }
            items.push((key, (prior, current)));
        }
        super::rank_page(&mut items, offset, limit, |(old, now)| {
            (now.bytes.abs_diff(old.bytes), now.count.abs_diff(old.count))
        });
        let mut out = page(items, offset, limit, |(name, folder), (old, now)| {
            let delta = now.bytes as i128 - old.bytes as i128;
            let mut item = now.summary();
            item["name"] = json!(name);
            if group == "tree" {
                item["kind"] = json!(if *folder { "folder" } else { "file" });
            }
            item["baseline_bytes"] = json!(old.bytes.to_string());
            item["baseline_count"] = json!(old.count);
            item["delta_bytes"] = json!(delta.to_string());
            item
        })?;
        let delta = self.total.bytes as i128 - before.total.bytes as i128;
        summary["baseline_bytes"] = json!(before.total.bytes.to_string());
        summary["baseline_count"] = json!(before.total.count);
        summary["delta_bytes"] = json!(delta.to_string());
        summary["max_abs_delta_bytes"] = json!(peak.to_string());
        summary["added_groups"] = json!(added);
        summary["removed_groups"] = json!(removed);
        summary["changed_groups"] = json!(changed);
        out["summary"] = summary;
        out["group"] = json!(group);
        self.describe_filter(&mut out);
        if self.range.is_some() || self.category.is_some() {
            out["baseline_excluded"] = before.excluded.summary();
        }
        Ok(out)
    }
}

pub(super) fn scan(root: &Path, group: &str, filters: StorageFilters<'_>) -> Result<(Inventory, usize)> {
    let mut files = Inventory::new(filters)?;
    let skipped = visit_files(root, |path, bytes| {
        files.add(group, Path::new(""), path, bytes)
    })?;
    Ok((files, skipped))
}

pub(super) fn compare(
    previous: &str,
    current: &str,
    group: &str,
    offset: usize,
    filters: StorageFilters<'_>,
) -> Result<Value> {
    // 只有明確的 CLI 參數可以指定實體目錄。標準輸入只接受 --inventory 的資料欄位。
    let (before, skipped_before) = if previous == "-" {
        #[derive(Deserialize)]
        #[serde(deny_unknown_fields)]
        struct Snapshot {
            data: String,
            format: String,
            group: String,
        }
        let mut input = String::new();
        io::stdin()
            .take((MAX_INPUT + 1) as u64)
            .read_to_string(&mut input)?;
        ensure!(input.len() <= MAX_INPUT, "基準清單超過 64 KiB");
        let raw: Snapshot = serde_json::from_str(&input)?;
        ensure!(
            raw.format == "tsv" && raw.group == "tree",
            "請使用 --inventory 輸出的清單"
        );
        let list = Inventory::from_list(&raw.data, Some("tsv"), group, Path::new(""), filters)?;
        (list, None)
    } else {
        let (list, skipped) = scan(Path::new(previous), group, filters).context("基準目錄掃描失敗")?;
        (list, Some(skipped))
    };
    let (now, skipped) = scan(Path::new(current), group, filters).context("目前目錄掃描失敗")?;
    let mut result = now.changes(&before, group, offset, 50)?;
    result["skipped"] = json!(skipped);
    result["baseline_skipped"] = json!(skipped_before);
    Ok(result)
}

#[cfg(test)]
mod category_tests {
    use crate::files::file_category::Category;
    use crate::data::reports::{cashflow, storage};
    use serde_json::json;

    #[test]
    fn file_names_and_groups_match_search() {
        for (kind, key) in Category::ALL {
            assert_eq!(kind.key(), key);
        }
        let report = storage(&json!({
            "data": "1,folder.jpg/README\n2,.png\n3,a.TXT\n4,Windows\\src\\b.Rs\n5,影片.a.MOV\n6,wall.png\n7,照片.HEIC\n8,AI.GGUF\n9,voice.wav\n10,setup.pkg\n11,backup.tar.gz\n12,system.dmg",
            "group": "category"
        }).to_string()).unwrap();
        assert_eq!(report["groups"], 10);
        assert_eq!(report["summary"]["bytes"], "78");
        let rows = report["items"].as_array().unwrap();
        assert_eq!(rows[0]["name"], "images");
        assert_eq!(rows[0]["count"], 2);
        for row in rows {
            let key = row["name"].as_str().unwrap();
            assert!(Category::from_filter(key).is_some());
            if key == "other" { assert_eq!(row["bytes"], "3"); }
        }
        assert!(cashflow(r#"{"category":"images","data":"2026-01-01,午餐,-80"}"#).is_err());
        for key in ["", "hard-links", "metadata", "unknown"] {
            assert!(storage(&json!({"data":"1,a","category":key}).to_string()).is_err());
        }
    }

    #[test]
    fn category_scope_size_changes_and_paging() {
        let mut query = json!({
            "data":"10,a/o.rs\n40,a/lib/n.ts\n60,a/img.png\n1,a/lib/s.rs\n100,b/l.rs",
            "baseline":"80,a/removed.cs\n20,a/o.rs\n5,a/img.png\n2,b/p.rs",
            "group":"tree", "category":"code", "scope":"a", "size":">=10B", "limit":1
        });
        let result = storage(&query.to_string()).unwrap();
        assert_eq!(result["category"], "code");
        assert_eq!(result["summary"]["delta_bytes"], "-50");
        assert_eq!(result["items"][0]["name"], "removed.cs");
        assert_eq!(result["excluded"]["count"], 2);
        assert_eq!(result["baseline_excluded"]["count"], 1);
        query["offset"] = result["next_offset"].clone();
        let next = storage(&query.to_string()).unwrap();
        assert_eq!(next["items"][0]["kind"], "folder");
        assert_eq!(next["items"][0]["delta_bytes"], "40");
        query["category"] = json!("images");
        query["offset"] = json!(0);
        query["scope"] = json!("a/lib");
        let empty = storage(&query.to_string()).unwrap();
        assert_eq!(empty["groups"], 0);
        assert_eq!(empty["excluded"]["bytes"], "41");
    }
}
