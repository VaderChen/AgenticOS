//! 桌面、CLI 與 MCP 共用分組報表。只有明確指定目錄或檔案的終端機命令會讀取檔案系統。
mod budget;
pub(crate) use budget::{BUDGET, BUDGET_HELP, budget};
mod aging;
mod profile;
mod reconcile;
mod storage_change;
pub(crate) mod env_compare;
mod trace_cli;
pub(crate) mod coverage;
pub(crate) mod stack;
pub(crate) mod har;
pub(crate) mod trace;
pub(crate) mod junit;
pub(crate) mod claim;
pub(crate) mod quote;
pub(crate) mod shifts;
pub(crate) mod teams;
pub(crate) mod purchase;
pub(crate) mod subscriptions;
pub mod duplicates;
pub(crate) use aging::{AGING, AGING_HELP, aging};
pub(crate) use reconcile::{RECONCILE, RECONCILE_HELP, reconcile};
use crate::agent::local_tools::eval;
use crate::file_category::Category;
use crate::file_range::{Bounds, size_bounds};
use crate::json_tools::schema;
pub(crate) use profile::{PROFILE, PROFILE_HELP, table_profile};
use anyhow::{Context, Result, bail, ensure};
use chrono::NaiveDate;
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    borrow::Cow,
    collections::BTreeMap,
    io::{self, Read},
    path::Path,
};

pub(crate) const CASH: &str = "office.cashflow";
pub(crate) const STORAGE: &str = "utilities.storage-report";
pub(crate) const STUDIO: &str = "development.flow-studio";
pub(crate) const CHECK: &str = "development.tool-check";
pub(crate) const CASH_HELP: &str = r#"彙總單一幣別收支，request 為 JSON 字串，例如 {"data":"2026-12-01,文具,-25.50\n2026-12-02,銷售,90","group":"category"}。無標題列，日期、分類、金額（收入為正，支出為負，最多九位整數、兩位小數），可選第 4 欄備註。group 可用 category 或 month，選填 from、to 日期含當天。format 預設 csv，另支援 tsv。最多 4096 筆。金額欄位以十進位字串表示，income 收入、expense 支出絕對值、net 淨額。用 next_offset 作 offset 續查，limit 1 到 50。"#;
pub(crate) const STORAGE_HELP: &str = r#"統計檔案清單的邏輯大小，不讀取路徑。request 為 JSON 字串，例如 {"data":"120,src/main.rs\n80,src/lib.rs","group":"extension"}。無標題列，位元組、路徑。可選 size 字串如 ">=10MiB"、"1.5KB..2MiB"、"0"，依單檔大小先篩選，範圍含兩端，excluded 為同範圍內未符合的檔案統計。group 可用 category（檔案類別）、extension（副檔名小寫）、folder（直屬父目錄）、file（完整路徑排行）或 tree（本層檔案及含子目錄容量的資料夾）。可選 category 依檔名篩選 images、audio、video、documents、archives、packages、disk-images、models、code 或 other，與 size 取交集。例如 group 為 file 且 category 為 models 可列出模型檔案排行。tree 可指定 scope 如 "src" 查看該目錄的下一層，kind 為 folder 或 file。預設從清單根層開始，絕對路徑先歸入 /。format 預設 csv，另支援 tsv。最多 4096 筆，每列獨立計算，含重複路徑。bytes 與 largest_bytes 為十進位字串，依 bytes 由大到小。可選 baseline 為比較前的同類清單字串，baseline_format 預設同 format。比較時依各組容量增減絕對值排序，summary 及每組另有 baseline_bytes、baseline_count、delta_bytes（目前減基準的十進位字串），兩側各自依 size 篩選。用 next_offset 作 offset 續查，limit 1 到 50。"#;
const MAX_INPUT: usize = 65536;

// 共用分析介面的套件以同一份清單取得視窗角色與內建套件。
pub(crate) fn analysis_view(id: &str) -> bool {
    matches!(id, RECONCILE | BUDGET | AGING | PROFILE | CASH | STORAGE | env_compare::ID | junit::ID | junit::stability::ID | stack::ID | trace::ID | har::ID | coverage::ID | claim::ID | quote::ID | shifts::ID | teams::ID | purchase::ID | subscriptions::ID | CHECK | STUDIO | crate::table_mask::ID | crate::world_time::windows::ID | schema::ID | schema::migration::ID | eval::ID)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    data: String,
    baseline: Option<String>,
    baseline_format: Option<String>,
    format: Option<String>,
    group: Option<String>,
    scope: Option<String>,
    category: Option<String>,
    size: Option<String>,
    from: Option<String>,
    to: Option<String>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

fn page<K, T>(
    groups: Vec<(K, T)>,
    offset: usize,
    limit: usize,
    row: impl Fn(K, T) -> Value,
) -> Result<Value> {
    let total = groups.len();
    ensure!(
        offset <= total && (1..=50).contains(&limit),
        "請核對 offset 和 limit"
    );
    let end = (offset + limit).min(total);
    let items: Vec<_> = groups
        .into_iter()
        .skip(offset)
        .take(limit)
        .map(|(name, t)| row(name, t))
        .collect();
    Ok(
        json!({"groups":total,"offset":offset,"next_offset":(end<total).then_some(end),"items":items}),
    )
}

fn date(s: &str) -> Result<NaiveDate> {
    let d = s.parse::<NaiveDate>().context("日期無效")?;
    ensure!(
        s.len() == 10 && d.to_string() == s && !s.starts_with("0000"),
        "日期格式須為 YYYY-MM-DD"
    );
    Ok(d)
}

fn label(text: &str) -> Result<&str> {
    let text = text.trim();
    ensure!(
        text.chars().count() <= 64
            && !text
                .chars()
                .any(|c| c.is_control() || matches!(c, '\u{2028}' | '\u{2029}')),
        "文字限單行 64 字"
    );
    Ok(text)
}

fn currency(text: &str) -> Result<String> {
    let currency = text.trim().to_ascii_uppercase();
    ensure!(
        currency.is_empty()
            || currency.len() == 3 && currency.bytes().all(|b| b.is_ascii_uppercase()),
        "幣別請填三個英文字母"
    );
    Ok(currency)
}

fn signed_cents(amount: &str) -> Result<i64> {
    let amount = amount.trim();
    let unsigned = amount.strip_prefix(['-', '+']).unwrap_or(amount);
    ensure!(unsigned.trim() == unsigned, "金額符號後請勿空白");
    let value = i64::try_from(crate::fixed_decimal::decimal(unsigned, 2)?)?;
    Ok(if amount.starts_with('-') { -value } else { value })
}

fn money(n: i64) -> String {
    format!(
        "{}{}",
        if n < 0 { "-" } else { "" },
        crate::fixed_decimal::fixed(n.unsigned_abs().into(), 2)
    )
}

#[derive(Default, Copy, Clone)]
struct Cash {
    count: usize,
    income: i64,
    expense: i64,
}
impl Cash {
    fn record(&mut self, amount: i64) {
        self.count += 1;
        if amount < 0 {
            self.expense -= amount;
        } else {
            self.income += amount;
        }
    }
    fn summary(self) -> Value {
        json!({"count":self.count,"income":money(self.income),"expense":money(self.expense),"net":money(self.income-self.expense)})
    }
}

fn cash(req: &Request, rows: &[Vec<String>]) -> Result<Value> {
    let group = req.group.as_deref().unwrap_or("category");
    ensure!(
        matches!(group, "month" | "category"),
        "請選 category 或 month"
    );
    let from = req
        .from
        .as_deref()
        .map(date)
        .transpose()?
        .unwrap_or(NaiveDate::MIN);
    let to = req
        .to
        .as_deref()
        .map(date)
        .transpose()?
        .unwrap_or(NaiveDate::MAX);
    ensure!(from <= to, "結束日不可早於起始日");
    let mut groups = BTreeMap::<&str, Cash>::new();
    let mut total = Cash::default();
    for (i, row) in rows.iter().enumerate() {
        let n = i + 1;
        ensure!(
            (3..=4).contains(&row.len()),
            "第 {n} 列需要日期、分類、金額，可附備註"
        );
        let raw = row[0].trim();
        let day = date(raw).with_context(|| format!("第 {n} 列日期無效，請輸入 YYYY-MM-DD"))?;
        let category = row[1].trim();
        ensure!(
            !category.is_empty()
                && category.len() <= 128
                && !category.chars().any(char::is_control),
            "第 {n} 列分類無效"
        );
        let value = signed_cents(&row[2])
            .with_context(|| format!("第 {n} 列金額無效，限九位整數、兩位小數"))?;
        if !(from..=to).contains(&day) {
            continue;
        }
        total.record(value);
        groups
            .entry(if group == "month" {
                &raw[..7]
            } else {
                category
            })
            .or_default()
            .record(value);
    }
    let mut groups: Vec<_> = groups.into_iter().collect();
    if group == "category" {
        groups.sort_by_key(|(_, g)| std::cmp::Reverse(g.expense));
    }
    let mut out = page(groups, req.offset, req.limit.unwrap_or(20), |name, g| {
        let mut item = g.summary();
        item["name"] = json!(name);
        item
    })?;
    out["summary"] = total.summary();
    out["group"] = json!(group);
    out["rows"] = json!(rows.len());
    Ok(out)
}

#[derive(Default, Clone, Copy)]
struct Size {
    count: usize,
    bytes: u128,
    largest: u64,
}
impl Size {
    fn add(&mut self, n: u64) {
        self.count += 1;
        self.bytes += u128::from(n);
        self.largest = self.largest.max(n);
    }
    fn summary(self) -> Value {
        json!({"count":self.count,"bytes":self.bytes.to_string(),"largest_bytes":self.largest.to_string()})
    }
}

// 在全體中選出所需區間，只排序本頁。並列時依名稱和類型決定順序。
fn rank_page<K: Ord, T, R: Ord>(
    items: &mut [(K, T)], offset: usize, limit: usize, score: impl Fn(&T) -> R,
) {
    let end = offset.saturating_add(limit).min(items.len());
    if offset >= end { return; }
    let order = |a: &(K, T), b: &(K, T)| score(&b.1).cmp(&score(&a.1)).then_with(|| a.0.cmp(&b.0));
    if end < items.len() { items.select_nth_unstable_by(end, order); }
    if offset != 0 { items[..end].select_nth_unstable_by(offset, order); }
    items[offset..end].sort_unstable_by(order);
}

#[derive(Clone, Copy, Default)]
struct StorageFilters<'a> {
    size: Option<&'a str>,
    category: Option<&'a str>,
}

struct Inventory {
    category: Option<Category>,
    range: Option<Bounds<u64>>,
    excluded: Size,
    groups: BTreeMap<(Cow<'static, str>, bool), Size>,
    total: Size,
}
impl Inventory {
    fn new(filters: StorageFilters<'_>) -> Result<Self> {
        let category = filters.category.map(|key| Category::from_filter(key)
            .context("檔案類別無效，請使用 images、audio、video、documents、archives、packages、disk-images、models、code 或 other"))
            .transpose()?;
        let range = filters.size.map(|s| size_bounds(s.trim())).transpose()
            .context("請輸入檔案大小或範圍，例如 >=10MiB、1KB..2MB 或 0，須能換算為整數位元組")?;
        Ok(Self {
            range,
            category,
            excluded: Size::default(),
            groups: BTreeMap::new(),
            total: Size::default(),
        })
    }

    fn add(&mut self, group: &str, scope: &Path, p: &Path, bytes: u64) -> Result<()> {
        let path = p.to_str().context("檔名不是 UTF-8")?;
        ensure!(
            !path.trim().is_empty()
                && !path.ends_with('/')
                && !path.ends_with("/.")
                && !path.chars().any(char::is_control),
            "檔名無效"
        );
        let name = p.file_name().context("缺少檔名")?;
        let classify = || Category::for_name(name.as_encoded_bytes());
        let category = (group == "category").then(classify);
        let mut folder = false;
        let label = match (category, group) {
            (Some(kind), _) => kind.key(),
            (None, "tree") => {
                // 只按完整路徑元件比對。根層的 / 與相對路徑分開，不查詢檔案系統。
                use std::path::Component;
                ensure!(!p.components().any(|c| c == Component::ParentDir), "樹狀分組不接受 ..");
                let mut parts = p.components().filter(|c| *c != Component::CurDir);
                for parent in scope.components().filter(|c| *c != Component::CurDir) {
                    if parts.next() != Some(parent) {
                        return Ok(());
                    }
                }
                let Some(name) = parts.next() else {
                    return Ok(());
                };
                folder = parts.next().is_some();
                name.as_os_str().to_str().context("檔名不是 UTF-8")?
            }
            (None, "file") => path,
            (None, "extension") => p
                .extension()
                .and_then(|s| s.to_str())
                .unwrap_or(""),
            (None, "folder") => p
                .parent()
                .and_then(|s| s.to_str())
                .filter(|s| !s.is_empty())
                .unwrap_or("."),
            _ => bail!("請選 category、extension、folder、tree 或 file"),
        };
        ensure!(label.len() <= 384, "群組名稱超過 384 位元組");
        // 比對範圍及驗證路徑後才篩選，略過的檔案不建立群組字串。
        if self.category.is_some_and(|filter| category.unwrap_or_else(classify) != filter)
            || self.range.as_ref().is_some_and(|range| !range.contains(bytes))
        {
            self.excluded.add(bytes);
            return Ok(());
        }
        // 同類檔案共用固定鍵，掃描大型目錄時不為每條路徑配置分類名稱。
        let label = match category {
            Some(kind) => Cow::Borrowed(kind.key()),
            None if group == "extension" => Cow::Owned(label.to_ascii_lowercase()),
            None => Cow::Owned(label.to_owned()),
        };
        self.groups.entry((label, folder)).or_default().add(bytes);
        self.total.add(bytes);
        Ok(())
    }
    fn describe_filter(&self, out: &mut Value) {
        if let Some(category) = self.category {
            out["category"] = json!(category.key());
        }
        if self.category.is_some() || self.range.is_some() {
            out["excluded"] = self.excluded.summary();
        }
    }

    fn report(&self, group: &str, offset: usize, limit: usize) -> Result<Value> {
        let mut groups: Vec<_> = self.groups.iter().collect();
        rank_page(&mut groups, offset, limit, |g| g.bytes);
        let mut out = page(groups, offset, limit, |(name, folder), g| {
            let mut item = g.summary();
            item["name"] = json!(name);
            if group == "tree" {
                item["kind"] = json!(if *folder { "folder" } else { "file" });
            }
            item
        })?;
        out["group"] = json!(group);
        out["summary"] = self.total.summary();
        self.describe_filter(&mut out);
        Ok(out)
    }
}

fn request(raw: &str) -> Result<Request> {
    ensure!(raw.len() <= MAX_INPUT, "請求上限 64 KiB");
    Ok(serde_json::from_str(raw)?)
}

fn delimited_rows(data: &str, format: Option<&str>) -> Result<Vec<Vec<String>>> {
    let separator = match format.unwrap_or("csv") {
        "csv" => ',',
        "tsv" => '\t',
        _ => bail!("請選 csv 或 tsv"),
    };
    let rows = crate::table_tools::delimited(
        data.strip_prefix('\u{feff}').unwrap_or(data),
        separator,
    )?;
    ensure!((1..=4096).contains(&rows.len()), "請提供 1 到 4096 筆資料");
    Ok(rows)
}

pub(crate) fn cashflow(raw: &str) -> Result<Value> {
    let req = request(raw)?;
    ensure!(req.baseline.is_none() && req.baseline_format.is_none(), "收支報表不接受容量基準");
    let rows = delimited_rows(&req.data, req.format.as_deref())?;
    ensure!(req.category.is_none(), "收支報表不接受檔案類別");
    ensure!(req.size.is_none(), "收支報表不接受檔案大小");
    ensure!(req.scope.is_none(), "收支報表不接受目錄範圍");
    cash(&req, &rows)
}
pub(crate) fn storage(raw: &str) -> Result<Value> {
    let req = request(raw)?;
    ensure!(req.baseline.is_some() || req.baseline_format.is_none(), "請一併提供基準清單");
    ensure!(req.from.is_none() && req.to.is_none(), "容量報表不接受日期");
    let group = req.group.as_deref().unwrap_or("extension");
    ensure!(group == "tree" || req.scope.is_none(), "只有 tree 接受 scope");
    let scope = req.scope.as_deref().unwrap_or("").replace('\\', "/");
    ensure!(
        !scope.chars().any(char::is_control)
            && !Path::new(&scope).components().any(|c| c == std::path::Component::ParentDir),
        "目錄範圍無效"
    );
    let filters = StorageFilters { size: req.size.as_deref(), category: req.category.as_deref() };
    let read = |data: &str, format| Inventory::from_list(data, format, group, Path::new(&scope), filters);
    let files = read(&req.data, req.format.as_deref())?;
    let count = files.total.count + files.excluded.count;
    let limit = req.limit.unwrap_or(20);
    let mut report = if let Some(baseline) = &req.baseline {
        let prior = read(baseline, req.baseline_format.as_deref().or(req.format.as_deref()))
            .context("請檢查基準清單")?;
        ensure!(count + prior.total.count + prior.excluded.count > 0, "指定目錄下沒有檔案");
        files.changes(&prior, group, req.offset, limit)?
    } else {
        ensure!(count > 0, "指定目錄下沒有檔案");
        files.report(group, req.offset, limit)?
    };
    if group == "tree" {
        report["scope"] = json!(scope);
    }
    Ok(report)
}

// 逐層以已開啟的目錄為基準，避免子目錄在檢查後被換成符號連結。
fn visit_files(root: &Path, mut add: impl FnMut(&Path, u64) -> Result<()>) -> Result<usize> {
    use rustix::fs::{open, openat, statat, AtFlags, Dir, FileType, Mode, OFlags};
    use std::os::unix::ffi::OsStrExt;

    let flags = OFlags::RDONLY | OFlags::DIRECTORY | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    ensure!(root.symlink_metadata()?.is_dir(), "請指定一般目錄");
    let mut stack = vec![Dir::new(open(root, flags, Mode::empty())?)?];
    let mut path = std::path::PathBuf::new();
    let (mut visited, mut skipped) = (0, 0);
    while let Some((dir, parents)) = stack.split_last_mut() {
        let Some(entry) = dir.next() else {
            stack.pop();
            path.pop();
            continue;
        };
        let entry = entry?;
        let name = entry.file_name();
        if matches!(name.to_bytes(), b"." | b"..") {
            continue;
        }
        visited += 1;
        ensure!(visited <= 100_000, "項目超過 100000 筆，請改選子目錄");
        let parent = dir.fd()?;
        let stat = statat(parent, name, AtFlags::SYMLINK_NOFOLLOW)?;
        path.push(std::ffi::OsStr::from_bytes(name.to_bytes()));
        match FileType::from_raw_mode(stat.st_mode) {
            FileType::Directory => {
                ensure!(parents.len() < 63, "目錄超過 64 層");
                let child = openat(parent, name, flags, Mode::empty())?;
                stack.push(Dir::new(child)?);
                continue;
            }
            FileType::RegularFile => add(&path, u64::try_from(stat.st_size)?)?,
            _ => skipped += 1,
        }
        path.pop();
    }
    Ok(skipped)
}

fn inventory(root: &Path) -> Result<Value> {
    use std::fmt::Write;
    let mut data = String::new();
    let mut count = 0;
    visit_files(root, |path, bytes| {
        count += 1;
        ensure!(count <= 4096, "清單超過 4096 筆，請改選子目錄");
        let name = path.to_str().context("檔名不是 UTF-8")?;
        ensure!(!name.contains('\\') && !name.chars().any(char::is_control)
            && !name.trim().is_empty() && name.len() <= 384, "清單無法表示此路徑");
        if !data.is_empty() {
            data.push('\n');
        }
        write!(data, "{bytes}\t\"{}\"", name.replace('"', "\"\""))?;
        ensure!(data.len() <= MAX_INPUT, "清單過長，請改選子目錄");
        Ok(())
    })?;
    ensure!(count > 0, "目錄下沒有一般檔案");
    let request = json!({"data":data,"format":"tsv","group":"tree"});
    ensure!(serde_json::to_vec(&request)?.len() <= MAX_INPUT - 1024, "清單過長，請改選子目錄");
    Ok(request)
}

pub fn cli(command: &str, args: &[String]) -> Result<()> {
    if command == "--reconcile-report" && args.first().is_some_and(|s| s == "--files") {
        println!("{}", reconcile::files(args)?);
        return Ok(());
    }
    if command == "--table-stack" {
        return stack::cli(args);
    }
    if command == "--trace-report" {
        return trace::cli(args);
    }
    if command == "--har-report" {
        return har::cli(args);
    }
    if command == "--coverage-report" {
        return coverage::cli(args);
    }
    if command == "--test-stability" {
        return junit::stability::cli(args);
    }
    if command == "--junit-report" {
        return junit::cli(args);
    }
    if command == "--env-compare" {
        return env_compare::cli(args);
    }
    if command == "--schema-migration" {
        return schema::migration::cli(args);
    }
    if command == "--output-eval" {
        return eval::cli(args);
    }
    let storage_mode = command == "--storage-report";
    if storage_mode && args.first().is_some_and(|a| a == "--inventory") {
        ensure!(args.len() == 2, "請指定一個目錄");
        println!("{}", inventory(Path::new(&args[1]))?);
        return Ok(());
    }
    if storage_mode && args.first().is_some_and(|a| a == "--duplicates") {
        let (root, size) = match args {
            [_, root] => (root, None),
            [_, root, flag, size] if flag == "--size" => (root, Some(size_bounds(size.trim())
                .context("請輸入單檔大小或範圍，例如 >=10MiB 或 1KB..2MB")?)),
            _ => bail!("請指定目錄及選填的 --size 條件"),
        };
        let report = duplicates::report(Path::new(root), None, size.as_ref(), 16,
            std::time::Duration::from_secs(100), &mut |_| Ok(()))?;
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    let comparing = args.first().is_some_and(|a| a == "--compare");
    if storage_mode && (comparing || args.first().is_some_and(|a| a == "--directory")) {
        let start = if comparing { 2 } else { 1 };
        ensure!(args.len() > start, "請指定目錄");
        let mut filters = StorageFilters::default();
        let mut args = args;
        while let [head @ .., flag, value] = args {
            if head.len() <= start { break; }
            let slot = match flag.as_str() {
                "--size" => &mut filters.size,
                "--category" => &mut filters.category,
                _ => break,
            };
            ensure!(slot.replace(value).is_none(), "篩選條件 {flag} 重複");
            args = head;
        }
        ensure!(args.len() <= start + 3, "請核對分組、起點、--size 及 --category 條件");
        let root = &args[start];
        let group = args.get(start + 1).map_or(if comparing { "tree" } else { "extension" }, String::as_str);
        ensure!(matches!(group, "category" | "folder" | "extension" | "tree" | "file"), "請選 category、extension、folder、tree 或 file");
        let offset = args.get(start + 2).map(|s| s.parse::<usize>()).transpose()?.unwrap_or(0);
        let report = if comparing {
            storage_change::compare(&args[1], root, group, offset, filters)?
        } else {
            let (files, skipped) = storage_change::scan(Path::new(root), group, filters)?;
            let mut report = files.report(group, offset, 50)?;
            report["skipped"] = json!(skipped);
            report
        };
        println!("{report}");
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!(
                "agenticos {command} [JSON|-]\n{}",
                match command {
                    "--expense-claim" => claim::HELP,
                    "--sales-quote" => quote::HELP,
                    "--team-plan" => teams::HELP,
                    "--shift-plan" => shifts::HELP,
                    "--purchase-plan" => purchase::HELP,
                    "--subscriptions" => subscriptions::HELP,
                    "--storage-report" => STORAGE_HELP,
                    "--reconcile-report" => RECONCILE_HELP,
                    "--budget-report" => BUDGET_HELP,
                    "--aging-report" => AGING_HELP,
                    "--output-check" => schema::HELP,
                    "--table-profile" => PROFILE_HELP,
                    _ => CASH_HELP,
                }
            );
            if storage_mode {
                println!("agenticos --storage-report --inventory 目錄");
                println!("agenticos --storage-report --duplicates 目錄 [--size 條件]，唯讀比對同大小非空檔案的內容，最多顯示 16 組，每組最多 4 個路徑");
                println!("agenticos --storage-report --compare 基準目錄或- 目前目錄 [tree|file|category|extension|folder] [offset] [--size 條件] [--category 類別]，- 從標準輸入讀取 --inventory JSON");
                println!("agenticos --storage-report --directory 目錄 [extension|category|folder|tree|file] [offset] [--size 條件] [--category 類別]");
            } else if command == "--reconcile-report" {
                println!("agenticos --reconcile-report --files 帳本 對帳單 [csv|tsv] [filter] [offset] [--reference 單號]");
            }
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take((MAX_INPUT + 1) as u64)
                .read_to_string(&mut input)?;
        }
        Some(raw) => input.push_str(raw),
    }
    println!(
        "{}",
        match command {
            "--expense-claim" => claim::calculate(&input)?,
            "--sales-quote" => quote::calculate(&input)?,
            "--team-plan" => teams::calculate(&input)?,
            "--shift-plan" => shifts::calculate(&input)?,
            "--purchase-plan" => purchase::calculate(&input)?,
            "--subscriptions" => subscriptions::calculate(&input)?,
            "--storage-report" => storage(&input)?,
            "--reconcile-report" => reconcile(&input)?,
            "--budget-report" => budget(&input)?,
            "--aging-report" => aging(&input)?,
            "--output-check" => schema::check(&input)?,
            "--table-profile" => table_profile(&input)?,
            _ => cashflow(&input)?,
        }
    );
    Ok(())
}

pub(crate) fn manifest(id: &str) -> Result<crate::apps::Manifest> {
    if id == stack::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"多表彙整","en":"Append Tables","ja":"テーブルの追加","ko":"표 이어 붙이기"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/table-stack/index.html"),
                    "script":include_str!("../apps/table-stack/app.js")}
        }).to_string());
    }
    if id == trace::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"執行時間軸","en":"Execution Timeline","ja":"実行タイムライン","ko":"실행 타임라인"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/trace-report/index.html"),
                    "script":include_str!("../apps/trace-report/app.js")}
        }).to_string());
    }
    if id == har::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"網路效能分析","en":"Network Performance","ja":"ネットワーク性能分析","ko":"네트워크 성능 분석"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/har-report/index.html"),
                    "script":include_str!("../apps/har-report/app.js")}
        }).to_string());
    }
    if id == coverage::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"測試覆蓋率","en":"Code Coverage","ja":"コードカバレッジ","ko":"코드 커버리지"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/coverage-report/index.html"),
                    "script":include_str!("../apps/coverage-report/app.js")}
        }).to_string());
    }
    if id == junit::stability::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"測試穩定度","en":"Test Stability","ja":"テストの安定性","ko":"테스트 안정성"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/test-stability/index.html"),
                    "script":include_str!("../apps/test-stability/app.js")}
        }).to_string());
    }
    if id == junit::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"測試報告","en":"JUnit Test Report","ja":"JUnit テストレポート","ko":"JUnit 테스트 보고서"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/junit-report/index.html"),
                    "script":include_str!("../apps/junit-report/app.js")}
        }).to_string());
    }
    if id == env_compare::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"環境設定比對","en":"Compare .env Files","ja":"環境設定の比較","ko":"환경 설정 비교"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/env-compare/index.html"),
                    "script":include_str!("../apps/env-compare/app.js")}
        }).to_string());
    }
    if id == schema::migration::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"development",
            "name":{"zh-TW":"規格遷移測試","en":"Schema Migration Test","ja":"スキーマ移行テスト","ko":"스키마 이전 테스트"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/schema-migration/index.html"),
                    "script":include_str!("../apps/schema-migration/app.js")}
        }).to_string());
    }
    if id == claim::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"費用報銷","en":"Expense Claim","ja":"経費精算","ko":"경비 정산"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/expense-claim/index.html"),
                    "script":include_str!("../apps/expense-claim/app.js")}
        }).to_string());
    }
    if id == quote::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"報價單","en":"Sales Quote","ja":"見積書","ko":"견적서"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/sales-quote/index.html"),
                    "script":include_str!("../apps/sales-quote/app.js")}
        }).to_string());
    }
    if id == teams::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"活動分組","en":"Team Builder","ja":"グループ分け","ko":"팀 나누기"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/team-plan/index.html"),
                    "script":include_str!("../apps/team-plan/app.js")}
        }).to_string());
    }
    if id == shifts::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"團隊排班表","en":"Shift Planner","ja":"シフト管理","ko":"근무표"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/shift-plan/index.html"),
                    "script":include_str!("../apps/shift-plan/app.js")}
        }).to_string());
    }
    if id == purchase::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"採購清單","en":"Purchase Planner","ja":"仕入計画","ko":"구매 계획"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/purchase-plan/index.html"),
                    "script":include_str!("../apps/purchase-plan/app.js")}
        }).to_string());
    }
    if id == subscriptions::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"utilities",
            "name":{"zh-TW":"訂閱行事曆","en":"Subscription Calendar","ja":"サブスクカレンダー","ko":"구독 달력"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/subscriptions/index.html"),
                    "script":include_str!("../apps/subscriptions/app.js")}
        }).to_string());
    }
    if id == crate::table_mask::ID {
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"欄位遮蔽","en":"Column Masking","ja":"列のマスキング","ko":"열 마스킹"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/table-mask/index.html"),
                    "script":include_str!("../apps/table-mask/app.js")}
        }).to_string());
    }
    if id == crate::world_time::windows::ID {
        let cities = crate::world_time::cities().map(|(zone, names)| (zone, names[1])).collect::<Vec<_>>();
        let script = include_str!("../apps/meeting-windows/app.js")
            .replace("/* 城市 */", &serde_json::to_string(&cities)?);
        return crate::apps::parse(&json!({
            "format":1, "revision":1, "id":id, "category":"productivity",
            "name":{"zh-TW":"跨時區排程","en":"Time Zone Planner","ja":"時差スケジュール","ko":"시간대별 일정"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/meeting-windows/index.html"),
                    "script":script}
        }).to_string());
    }
    if id == STUDIO {
        return crate::apps::parse(&json!({
            "format":1, "revision":3, "id":id, "category":"development",
            "name":{"zh-TW":"Agent 流程工作台","en":"Agent Flow Studio","ja":"エージェントフロー","ko":"에이전트 흐름"},
            "fields":[], "actions":[],
            "view":{"type":"web","html":include_str!("../apps/flow-studio/index.html"),
                    "script":include_str!("../apps/flow-studio/app.js")}
        }).to_string());
    }
    let (category, names, app) = match id {
        RECONCILE => (
            "productivity",
            json!({"zh-TW":"雙表對帳","en":"Statement Reconciliation","ja":"入出金照合","ko":"거래 명세 대조"}),
            include_str!("../apps/reconcile/app.js"),
        ),
        BUDGET => (
            "productivity",
            json!({"zh-TW":"預算執行分析","en":"Budget Review","ja":"予算執行分析","ko":"예산 집행 분석"}),
            include_str!("../apps/budget/app.js"),
        ),
        AGING => (
            "productivity",
            json!({"zh-TW":"帳齡分析","en":"Aging Report","ja":"債権・債務の年齢表","ko":"채권·채무 연령 분석"}),
            include_str!("../apps/aging/app.js"),
        ),
        eval::ID => (
            "development",
            json!({"zh-TW":"Agent 回歸測試","en":"Agent Regression Tests","ja":"エージェント回帰テスト","ko":"에이전트 회귀 테스트"}),
            include_str!("../apps/output-eval/app.js"),
        ),
        schema::ID => (
            "development",
            json!({"zh-TW":"結構化輸出檢查","en":"Output Validator","ja":"構造化出力の検証","ko":"구조화 출력 검사"}),
            include_str!("../apps/output-check/app.js"),
        ),
        PROFILE => (
            "productivity",
            json!({"zh-TW":"表格資料品質","en":"Table Quality","ja":"表データの品質","ko":"표 데이터 품질"}),
            include_str!("../apps/table-profile/app.js"),
        ),
        CASH => (
            "productivity",
            json!({"zh-TW":"收支報表","en":"Cash Flow","ja":"収支レポート","ko":"수지 보고서"}),
            include_str!("../apps/reports/app.js"),
        ),
        STORAGE => (
            "utilities",
            json!({"zh-TW":"檔案容量分布","en":"Storage Breakdown","ja":"ファイル容量の内訳","ko":"파일 용량 분포"}),
            include_str!("../apps/reports/app.js"),
        ),
        CHECK => (
            "development",
            json!({"zh-TW":"Agent 工具測試台","en":"Agent Tool Tests","ja":"エージェントツールテスト","ko":"에이전트 도구 테스트"}),
            include_str!("../apps/tool-check/app.js"),
        ),
        _ => bail!("未知的分析工具"),
    };
    let html = include_str!("../apps/reports/index.html")
        .replace("{{title}}", names["zh-TW"].as_str().unwrap())
        .replace("{{app}}", id);
    let script = [include_str!("../apps/reports/bridge.js"), "\n", app].concat();
    let revision = match id {
        BUDGET | AGING => 1,
        CHECK | schema::ID => 3,
        _ => 2,
    };
    crate::apps::parse(
        &json!({"format":1,"revision":revision,"id":id,"category":category,
        "name":names,"fields":[],"actions":[],"view":{"type":"web","html":html,"script":script}})
        .to_string(),
    )
}
