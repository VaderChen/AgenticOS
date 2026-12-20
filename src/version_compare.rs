//! 本機 SemVer 比較，優先順序相同時保留輸入順序。
use anyhow::{Result, ensure};
use semver::{Version, VersionReq};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "development.version-compare";
pub(crate) const HELP: &str = r#"依 SemVer 2.0 比較版本，僅處理輸入資料。request 是 JSON 字串，例如 {"versions":["v1.9.0","1.10.0","2.0.0-rc.1"],"current":"1.9.0","stable_only":true}。提供 1 至 48 個版本，各最多 128 字元。選填 requirement 為 Cargo 風格版本範圍，最多 256 字元，例如 ^1.2、~0.4.2、1.* 或 >=1.2, <2。指定範圍後，先行版必須有相同主次修訂號的先行版條件才可能入選。current_matches 表示目前版本是否符合範圍。stable_only 排除所有先行版，newer_only 僅保留比 current 新的版本，啟用時須提供 current。依優先順序由高至低排列，忽略建置資訊，保留同順位輸入順序。latest 為篩選後最高版本，與目前版本比較時 relation 為 newer、equal 或 older，未提供目前版本時為 null。"#;
const LIMIT: usize = 8192;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    versions: Vec<String>,
    current: Option<String>,
    #[serde(default)]
    stable_only: bool,
    requirement: Option<String>,
    #[serde(default)]
    newer_only: bool,
}

fn parse(raw: &str) -> Result<Version> {
    let text = raw.trim();
    ensure!(text.len() <= 128, "版本過長");
    Ok(Version::parse(text.strip_prefix('v').unwrap_or(text))?)
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 8 KiB");
    let q: Request = serde_json::from_str(input)?;
    ensure!(
        (1..=48).contains(&q.versions.len()),
        "請提供 1 至 48 個版本"
    );
    let current = q
        .current
        .as_deref()
        .map(parse)
        .transpose()
        .map_err(|_| anyhow::anyhow!("目前版本格式錯誤"))?;
    ensure!(
        !q.newer_only || current.is_some(),
        "只顯示較新版時須指定目前版本"
    );
    let range = q
        .requirement
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty());
    let requirement = range
        .map(|s| {
            ensure!(s.len() <= 256, "版本範圍過長");
            VersionReq::parse(s).map_err(|_| anyhow::anyhow!("版本範圍格式錯誤，請以逗號分隔條件"))
        })
        .transpose()?;
    let mut ordered = Vec::new();
    for (i, value) in q.versions.iter().enumerate() {
        let v = parse(value).map_err(|_| anyhow::anyhow!("第 {} 個版本格式錯誤", i + 1))?;
        if (!q.stable_only || v.pre.is_empty())
            && requirement.as_ref().is_none_or(|r| r.matches(&v))
            && (!q.newer_only
                || current
                    .as_ref()
                    .is_some_and(|base| v.cmp_precedence(base).is_gt()))
        {
            ordered.push((i, v));
        }
    }
    ordered.sort_by(|a, b| b.1.cmp_precedence(&a.1));
    let items: Vec<_> = ordered.iter().map(|(i,v)| {
        let relation = current.as_ref().map(|base| match v.cmp_precedence(base) {
            std::cmp::Ordering::Less => "older",
            std::cmp::Ordering::Equal => "equal",
            std::cmp::Ordering::Greater => "newer",
        });
        json!({"index":i,"version":v.to_string(),"prerelease":!v.pre.is_empty(),"relation":relation})
    }).collect();
    let mut result = json!({"latest":items.first().map(|x| &x["version"]),"excluded":q.versions.len()-items.len(),"items":items});
    if let Some(req) = requirement {
        result["requirement"] = json!(range);
        result["current_matches"] = json!(current.as_ref().map(|v| req.matches(v)));
    }
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --compare-versions [JSON|-]\n{HELP}");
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn range_and_upgrade_are_independent() -> Result<()> {
        let mut input = json!({
            "versions":["0.4.9","v0.5.0-rc.2","0.5.0-rc.10","0.5.0","0.5.1","0.6.0"],
            "requirement":"^0.5.0-rc.2","current":"0.4.9","newer_only":true
        });
        let report = calculate(&input.to_string())?;
        assert_eq!(report["current_matches"], false);
        assert_eq!(report["latest"], "0.5.1");
        assert_eq!(report["excluded"], 2);
        input["current"] = json!("0.5.0-rc.2+mac");
        let report = calculate(&input.to_string())?;
        assert_eq!(report["current_matches"], true);
        assert_eq!(report["items"][2]["version"], "0.5.0-rc.10");
        assert_eq!(report["excluded"], 3);
        input["stable_only"] = json!(true);
        let report = calculate(&input.to_string())?;
        assert_eq!(report["current_matches"], true);
        assert_eq!(report["excluded"], 4);
        Ok(())
    }

    #[test]
    fn empty_range_and_wildcard_differ_for_prereleases() -> Result<()> {
        let mut input = json!({"versions":["1.0.0-alpha"],"requirement":" "});
        let report = calculate(&input.to_string())?;
        assert_eq!(report["latest"], "1.0.0-alpha");
        assert!(report.get("current_matches").is_none());
        input["requirement"] = json!("*");
        let report = calculate(&input.to_string())?;
        assert!(report["latest"].is_null());
        assert_eq!(report["excluded"], 1);
        Ok(())
    }
}
