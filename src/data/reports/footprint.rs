//! 單次唯讀掃描，同時統計一般檔案的邏輯大小與磁碟配置。
//! 逐筆彙總第一層子項，只暫存排名候選和硬連結歸屬，不讀取檔案內容。
#[cfg(target_os = "macos")]
mod bulk;
#[cfg(target_os = "linux")]
mod fiemap;
mod sharing;
pub(super) use sharing::descriptor_private;
use super::{
    duplicates::Member,
    rank_order, rank_page,
    scan::{Entry, MAX_DEPTH, MAX_ENTRIES, MountScope, inspect, open_root},
};
use crate::files::file_range::{Bounds, calendar_days, size_bounds};
use anyhow::{Context, Result, bail, ensure};
use chrono::{Local, NaiveDate};
use rustix::fs::{self, Dir};
use serde::Serialize;
use serde_json::{Value, json};
use sharing::{Accounting, Sharing};
use std::{
    collections::{BTreeMap, btree_map},
    ffi::{CStr, CString, OsString},
    os::{
        fd::{AsFd, BorrowedFd},
        unix::ffi::{OsStrExt, OsStringExt},
    },
    path::{Component, Path, PathBuf},
};

#[derive(Default, Serialize)]
struct Totals<S> {
    #[serde(skip)]
    sharing: S,
    files: u64,
    logical_bytes: u64,
    allocated_bytes: u64,
}

impl<S: Accounting> Totals<S> {
    fn add(&mut self, other: &Self) -> Result<()> {
        self.logical_bytes = self
            .logical_bytes
            .checked_add(other.logical_bytes)
            .context("檔案總大小超出範圍")?;
        self.allocated_bytes = self
            .allocated_bytes
            .checked_add(other.allocated_bytes)
            .context("磁碟用量超出範圍")?;
        self.files += other.files;
        self.sharing.add(other.sharing);
        Ok(())
    }
    fn score(&self, sort: Order) -> u64 {
        match sort {
            Order::Logical => self.logical_bytes,
            Order::Private => self.sharing.details().map_or(0, |d| d.private_bytes),
            Order::Shared => self.sharing.details().map_or(0, |d| d.shared_bytes),
            Order::Difference => self.logical_bytes.abs_diff(self.allocated_bytes),
            Order::Allocated => self.allocated_bytes,
        }
    }
}

#[derive(Default)]
pub(crate) struct Filters {
    size: Option<Bounds<u64>>,
    allocated: Option<Bounds<u64>>,
    modified: Option<Bounds<NaiveDate>>,
    labels: serde_json::Map<String, Value>,
}

impl Filters {
    pub(crate) fn parse(
        size: Option<&str>,
        allocated: Option<&str>,
        modified: Option<&str>,
    ) -> Result<Self> {
        let mut labels = serde_json::Map::new();
        for (name, token) in [
            ("size", size),
            ("allocated", allocated),
            ("modified", modified),
        ] {
            if let Some(s) = token {
                let s = s.trim();
                ensure!(
                    !s.is_empty() && s.len() <= 128,
                    "請提供 1 到 128 位元組的篩選條件"
                );
                labels.insert(name.to_string(), json!(s));
            }
        }
        let size = size
            .map(|s| size_bounds(s.trim()))
            .transpose()
            .context("檔案大小條件無效，例如 >=10MiB 或 1KB..2MB")?;
        let allocated = allocated
            .map(|s| size_bounds(s.trim()))
            .transpose()
            .context("磁碟占用條件無效，例如 >=1MiB 或 0")?;
        let modified = modified
            .map(|s| calendar_days(&s.trim().to_ascii_lowercase(), Local::now().date_naive()))
            .transpose()
            .context("修改日期無效，例如 <last30d 或 2026-01-01..2026-06-30")?;
        if let Some(range) = &modified {
            labels.insert("modified_from".into(), json!(range.low));
            labels.insert("modified_through".into(), json!(range.high));
        }
        Ok(Self {
            size,
            allocated,
            modified,
            labels,
        })
    }

    fn matches<S>(&self, file: &Totals<S>, seconds: i64) -> bool {
        self.size
            .as_ref()
            .is_none_or(|r| r.contains(file.logical_bytes))
            && self
                .allocated
                .as_ref()
                .is_none_or(|r| r.contains(file.allocated_bytes))
            && self
                .modified
                .as_ref()
                .is_none_or(|r| r.contains_local_timestamp(seconds))
    }
}

#[derive(Clone, Copy)]
enum Order {
    Logical,
    Private,
    Shared,
    Difference,
    Allocated,
}

type Row<S> = (CString, (bool, Totals<S>));

// 第一層的列數不會超過掃描上限。查詢末頁時只需保留可能落在起點之後的列，
// 統計完實際筆數再換算起點。這樣不必複製與保留前面數萬個項目的名稱。
struct Ranking<S> {
    rows: Vec<Row<S>>,
    sort: Order,
    keep: usize,
    tail: bool,
    threshold: Option<u64>,
    count: usize,
}

impl<S: Accounting> Ranking<S> {
    fn new(sort: &str, offset: usize, limit: usize, maximum: usize) -> Self {
        let head = offset.saturating_add(limit);
        let tail = maximum.saturating_sub(offset);
        Self {
            rows: Vec::new(),
            sort: match sort {
                "logical" => Order::Logical,
                "shared" => Order::Shared,
                "private" => Order::Private,
                "difference" => Order::Difference,
                _ => Order::Allocated,
            },
            keep: head.min(tail),
            tail: tail < head,
            threshold: None,
            count: 0,
        }
    }

    fn push(&mut self, name: &CStr, folder: bool, row: Totals<S>) {
        self.count += 1;
        if self.keep == 0 {
            return;
        }
        let sort = self.sort;
        if let Some(bound) = self.threshold {
            let boundary = self.rows[self.keep - 1].0.as_c_str();
            let order = bound.cmp(&row.score(sort)).then_with(|| name.cmp(boundary));
            if (self.tail && order.is_lt()) || (!self.tail && order.is_gt()) {
                return;
            }
        }
        // 在確實有大量候選時才為深頁預留空間，避免向量多次倍增時同時持有新舊兩份。
        let trim_at = self.keep + (self.keep / 4).max(128);
        if self.rows.len() == 4096 && self.keep > 8192 {
            self.rows.reserve_exact(trim_at - self.rows.len());
        }
        self.rows.push((name.to_owned(), (folder, row)));
        // 深頁每多收四分之一批便重選，讓中段頁面也不必同時保留接近整份目錄。
        // 淺頁至少累積 128 筆，避免對少數候選頻繁重排。
        if self.rows.len() == trim_at {
            let order = rank_order(|(_, row): &(bool, Totals<S>)| row.score(sort));
            let (_, (_, (_, edge)), _) = self.rows.select_nth_unstable_by(self.keep - 1, |a, b| {
                if self.tail { order(b, a) } else { order(a, b) }
            });
            // 尾端追加候選不會改動這個分界，下一次分批選取才需更新。
            self.threshold = Some(edge.score(sort));
            self.rows.truncate(self.keep);
        }
    }

    fn page(mut self, offset: usize, limit: usize) -> impl Iterator<Item = Row<S>> {
        let discarded_head = if self.tail {
            self.count - self.rows.len()
        } else {
            0
        };
        let start = offset - discarded_head;
        rank_page(&mut self.rows, start, limit, |(_, row)| {
            row.score(self.sort)
        });
        self.rows.into_iter().skip(start).take(limit)
    }
}

struct Branch<'a, S> {
    name: &'a CStr,
    totals: Totals<S>,
    pending: bool,
}

// 第一層的檔案只要留下獲得歸屬的名稱，無須為每個別名另建彙總列。
enum Owner {
    File(CString),
    Folder(usize),
}

impl<S> Branch<'_, S> {
    fn claim(&mut self, depth: usize, index: usize) -> Owner {
        self.pending = true;
        if depth == 1 {
            Owner::File(self.name.to_owned())
        } else {
            Owner::Folder(index)
        }
    }
}

struct Claim<S> {
    sharing: S,
    owner: Owner,
    logical: u64,
    allocated: u64,
}

impl<S> Claim<S> {
    // 同一子樹中的別名共用歸屬。走訪尚未結束時，該子樹的索引等於 pending.len()。
    // 若第一層的檔名被取代，仍須在未篩選的清單中顯示為已計入別處。
    fn prefer(
        &mut self,
        branch: &mut Branch<'_, S>,
        depth: usize,
        pending: &[(CString, Totals<S>)],
    ) -> Option<CString> {
        let previous = match &self.owner {
            Owner::File(name) => name.as_c_str(),
            Owner::Folder(index) => pending.get(*index)?.0.as_c_str(),
        };
        if branch.name >= previous {
            return None;
        }
        match std::mem::replace(&mut self.owner, branch.claim(depth, pending.len())) {
            Owner::File(name) => Some(name),
            Owner::Folder(_) => None,
        }
    }
}

#[derive(Default, Serialize)]
struct Scan<S> {
    entries_scanned: u64,
    skipped_links_or_special: u64,
    skipped_mounts: u64,
    skipped_hard_links: u64,
    skipped_offline: u64,
    read_errors: u64,
    #[serde(skip)]
    filters: Filters,
    #[serde(skip)]
    excluded: Totals<S>,
    #[serde(skip)]
    // 逐節點配置，避免大量硬連結使雜湊表擴充時同時保留新舊兩份。
    linked: BTreeMap<(fs::Dev, u64), Option<Claim<S>>>,
    #[serde(skip)]
    pending: Vec<(CString, Totals<S>)>,
    #[serde(skip)]
    displaced: Vec<CString>,
}

impl<S: Accounting> Scan<S> {
    fn item(
        &mut self,
        mount: MountScope,
        parent: BorrowedFd<'_>,
        name: &CStr,
        known: Option<Entry>,
    ) -> Result<Option<Entry>> {
        self.entries_scanned += 1;
        ensure!(
            self.entries_scanned <= MAX_ENTRIES,
            "項目超過 100000 筆，請改選子目錄"
        );
        match known.map_or_else(|| inspect(mount, parent, name), Ok) {
            Ok(Entry::Other) => self.skipped_links_or_special += 1,
            Ok(Entry::Mount) => self.skipped_mounts += 1,
            #[cfg(target_vendor = "apple")]
            Ok(Entry::Offline) => self.skipped_offline += 1,
            Ok(entry) => return Ok(Some(entry)),
            Err(_) => self.read_errors += 1,
        }
        Ok(None)
    }

    fn walk(
        &mut self,
        mount: MountScope,
        parent: BorrowedFd<'_>,
        name: &CStr,
        entry: Entry,
        branch: &mut Branch<'_, S>,
        depth: usize,
    ) -> Result<()> {
        match entry {
            Entry::Directory(fd) => {
                ensure!(depth <= MAX_DEPTH, "目錄超過 64 層");
                let Ok(mut dir) = Dir::new(fd) else {
                    self.read_errors += 1;
                    return Ok(());
                };
                while let Some(raw) = dir.next() {
                    let Ok(raw) = raw else {
                        self.read_errors += 1;
                        break;
                    };
                    let name = raw.file_name();
                    if matches!(name.to_bytes(), b"." | b"..") {
                        continue;
                    }
                    let parent = dir.fd()?;
                    if let Some(child) = self.item(mount, parent, name, None)? {
                        self.walk(mount, parent, name, child, branch, depth + 1)?;
                    }
                }
            }
            Entry::File(stat) => {
                // 未排序的目錄也要將同一 inode 歸給名稱位元組最小的第一層子項。
                // 先登記硬連結的歸屬，最後才計入該列。排除的硬連結也只計一次。
                let vacant = if stat.st_nlink > 1 {
                    match self.linked.entry((stat.st_dev, stat.st_ino)) {
                        btree_map::Entry::Occupied(mut entry) => {
                            self.skipped_hard_links += 1;
                            if let Some(claim) = entry.get_mut() {
                                if let Some(alias) = claim.prefer(branch, depth, &self.pending) {
                                    if self.filters.labels.is_empty() {
                                        self.displaced.push(alias);
                                    }
                                }
                            }
                            return Ok(());
                        }
                        btree_map::Entry::Vacant(entry) => Some(entry),
                    }
                } else {
                    None
                };
                let mut file = Totals {
                    sharing: S::default(),
                    files: 1,
                    logical_bytes: u64::try_from(stat.st_size)?,
                    allocated_bytes: u64::try_from(stat.st_blocks)?
                        .checked_mul(512)
                        .context("磁碟配置大小超出範圍")?,
                };
                if !self.filters.matches(&file, stat.st_mtime as i64) {
                    if let Some(entry) = vacant {
                        entry.insert(None);
                    }
                    self.excluded.add(&file)?;
                    return Ok(());
                }
                // 排除的檔案及重複的硬連結不必查詢區塊，改變歸屬時保留第一次量測。
                file.sharing = S::measure(mount, parent, name, &stat, file.allocated_bytes);
                if let Some(entry) = vacant {
                    entry.insert(Some(Claim {
                        sharing: file.sharing,
                        owner: branch.claim(depth, self.pending.len()),
                        logical: file.logical_bytes,
                        allocated: file.allocated_bytes,
                    }));
                } else {
                    branch.totals.add(&file)?;
                }
            }
            _ => unreachable!("略過項目不應進入統計"),
        }
        Ok(())
    }
}

fn entries(
    parent: BorrowedFd<'_>,
    mut visit: impl FnMut(&CStr, Option<Entry>) -> Result<()>,
) -> Result<()> {
    #[cfg(target_os = "macos")]
    if bulk::scan(parent, &mut visit)? {
        return Ok(());
    }
    for raw in Dir::read_from(parent)? {
        visit(raw?.file_name(), None)?;
    }
    Ok(())
}

fn report<S: Accounting>(
    path: &Path,
    scope: &str,
    sort: &str,
    offset: usize,
    limit: usize,
    filters: Filters,
) -> Result<Value> {
    ensure!((1..=100).contains(&limit), "每頁筆數須在 1 到 100 之間");
    let (mut root, mount, identity) = open_root(path, None).context("請選取可讀取的一般資料夾")?;
    for (depth, component) in Path::new(scope).components().enumerate() {
        let Component::Normal(name) = component else {
            bail!("請提供不含 .. 的相對子目錄")
        };
        ensure!(depth < MAX_DEPTH, "目錄超過 64 層");
        let name = CString::new(name.as_bytes())?;
        let Entry::Directory(next) = inspect(mount, root.as_fd(), &name)? else {
            bail!("無法開啟該子目錄")
        };
        root = next;
    }
    let filtered = !filters.labels.is_empty();
    let mut scan = Scan::<S> {
        filters,
        ..Scan::default()
    };
    let mut summary = Totals::<S>::default();
    let mut ranking = Ranking::new(sort, offset, limit, MAX_ENTRIES as usize);
    let mut collect = |name: &CStr, folder: bool, row: Totals<S>| -> Result<()> {
        if filtered && row.files == 0 {
            return Ok(());
        }
        summary.add(&row)?;
        ranking.push(name, folder, row);
        Ok(())
    };
    entries(root.as_fd(), |name, known| {
        if matches!(name.to_bytes(), b"." | b"..") {
            return Ok(());
        }
        if let Some(entry) = scan.item(mount, root.as_fd(), name, known)? {
            let folder = matches!(entry, Entry::Directory(_));
            let mut branch = Branch {
                name,
                totals: Totals::default(),
                pending: false,
            };
            scan.walk(mount, root.as_fd(), name, entry, &mut branch, 1)?;
            if !branch.pending {
                collect(name, folder, branch.totals)?;
            } else if folder {
                scan.pending.push((name.to_owned(), branch.totals));
            }
            for alias in scan.displaced.drain(..) {
                collect(&alias, false, Totals::default())?;
            }
        }
        Ok(())
    })?;
    for claim in std::mem::take(&mut scan.linked).into_values().flatten() {
        let file = Totals {
            files: 1,
            sharing: claim.sharing,
            logical_bytes: claim.logical,
            allocated_bytes: claim.allocated,
        };
        match claim.owner {
            Owner::File(name) => collect(&name, false, file)?,
            Owner::Folder(index) => scan.pending[index].1.add(&file)?,
        }
    }
    for (name, row) in std::mem::take(&mut scan.pending) {
        collect(&name, true, row)?;
    }
    let count = ranking.count;
    let items: Vec<_> = ranking
        .page(offset, limit)
        .map(|(name, (folder, row))| {
            let member = Member::from(PathBuf::from(OsString::from_vec(name.into_bytes())));
            let mut item = json!({"name":member.path,"folder":folder,"files":row.files,
            "logical_bytes":row.logical_bytes,"allocated_bytes":row.allocated_bytes});
            row.sharing.attach(&mut item);
            if let Some(hex) = member.path_hex {
                item["name_hex"] = json!(hex);
            }
            item
        })
        .collect();
    identity.verify()?;
    let mut out = serde_json::to_value(&scan)?;
    if filtered {
        out["filters"] = Value::Object(scan.filters.labels);
        out["excluded"] = json!(scan.excluded);
    }
    out["summary"] = json!(summary);
    summary.sharing.attach(&mut out["summary"]);
    out["sort"] = json!(sort);
    out["scope"] = json!(scope);
    out["offset"] = json!(offset);
    out["count"] = json!(count);
    out["next_offset"] = json!((offset.saturating_add(limit) < count).then(|| offset + limit));
    out["items"] = Value::Array(items);
    Ok(out)
}

pub(crate) const SORTS: [&str; 5] = ["allocated", "logical", "difference", "private", "shared"];

pub(super) fn cli(args: &[String]) -> Result<()> {
    let (path, opts) = args.split_first().context("請指定要分析的資料夾")?;
    let (mut scope, mut sort, mut offset, mut limit) = (None, None, None, None);
    let (mut size, mut allocated, mut modified) = (None, None, None);
    for pair in opts.chunks(2) {
        let [key, value] = pair else {
            bail!("缺少參數值")
        };
        let slot = match key.as_str() {
            "--scope" => &mut scope,
            "--sort" => &mut sort,
            "--offset" => &mut offset,
            "--limit" => &mut limit,
            "--size" => &mut size,
            "--allocated" => &mut allocated,
            "--modified" => &mut modified,
            _ => bail!("不支援的磁碟分析參數"),
        };
        ensure!(slot.replace(value.as_str()).is_none(), "重複的磁碟分析參數");
    }
    let sort = sort.unwrap_or("allocated");
    ensure!(SORTS.contains(&sort), "請選擇排序方式 {}", SORTS.join("、"));
    let scan = if matches!(sort, "private" | "shared") {
        report::<Sharing>
    } else {
        report::<()>
    };
    let value = scan(
        Path::new(path),
        scope.unwrap_or(""),
        sort,
        offset.unwrap_or("0").parse()?,
        limit.unwrap_or("32").parse()?,
        Filters::parse(size, allocated, modified)?,
    )?;
    println!("{value}");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn both_ends_match_full_sort_with_ties_and_filtered_counts() {
        let maximum = 1261;
        let input: Vec<_> = (0..maximum)
            .map(|i| {
                (
                    CString::new(format!("file-{}", (i * 17) % maximum)).unwrap(),
                    (i % 9) as u64,
                )
            })
            .collect();
        for n in [0, 124, 703, 1217, maximum] {
            let mut sorted = input[..n].to_vec();
            sorted.sort_unstable_by(rank_order(|value| *value));
            for size in [1, 19, 100] {
                for offset in (0..=maximum)
                    .step_by(size)
                    .chain([maximum - 1, maximum, usize::MAX])
                {
                    let mut rank = Ranking::new("logical", offset, size, maximum);
                    for (name, bytes) in &input[..n] {
                        rank.push(
                            name,
                            false,
                            Totals::<()> {
                                logical_bytes: *bytes,
                                ..Totals::default()
                            },
                        );
                    }
                    assert_eq!(rank.count, n);
                    let got = rank
                        .page(offset, size)
                        .map(|(name, (_, row))| (name, row.logical_bytes));
                    assert!(
                        got.eq(sorted.iter().skip(offset).take(size).cloned()),
                        "{n} {offset} {size}"
                    );
                }
            }
        }
    }
}
