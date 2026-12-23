//! 本機逐行文字比對。行尾屬於內容，統一格式的差異檔不帶原始路徑。
mod apply;
pub(crate) use apply::apply;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    fmt::Write as _,
    io::{self, Read},
    path::Path,
};

const BYTES: usize = 256 * 1024;
const LINES: usize = 16384;
const MAX_EDITS: usize = 1024;
const INLINE_CHARS: usize = 4096;
// 行內與行間共用前沿。搜尋越過文字末端時，座標最多再前進編輯上限次。
const _: () = assert!(LINES + MAX_EDITS <= u16::MAX as usize && INLINE_CHARS <= LINES);
const HELP: &str = "agenticos --text-diff [--patch-path 專案相對路徑] [--context 0..20] [--hunks 1,3] [--ignore-case] [--whitespace exact|leading|trailing|edges|tabs2|tabs4|tabs8|collapse|all] [--output patch|added|removed|merged|ranges|spans|segments] [--json] 舊檔 新檔
任一側可用 - 讀取標準輸入。每側限 UTF-8、256 KiB、16384 行。
--patch-path 僅供 patch 標頭使用，預設 text，不讀寫指定路徑。
--output 預設 patch，added 只取新增行，removed 只取刪除行，merged 輸出套用所選區塊後的全文，ranges 以 JSONL 列出每段連續變更在兩份來源中的起始行與行數，不含內文。spans 以 JSONL 列出變更範圍，等行數替換逐行附 column（從 1 開始）、old_chars、new_chars（Unicode 碼點數，不含行末 LF）和 old_lf、new_lf。segments 另附各段的原文與新版欄位，coarse 表示超出細分上限。其他區段只列行號與行數。預設輸出統一格式差異，保留前後各 3 行。--hunks 指定要輸出的區塊編號，從 1 開始，可用 1-3,6 選取範圍，或用 !2-4 排除範圍。--hunks 也可用 changed:文字、added:文字、removed:文字 比對增刪行、新增行或刪除行，區分大小寫，命中時選取整個區塊，不搜尋前後文。old:2-5,8 依原文刪除行號、new:3-6 依新版新增行號選取完整區塊，從 1 起算。kind:insert、kind:delete、kind:replace 分別選取含純插入、純刪除、替換的區塊。連續變更中同時有增刪行即為替換。前置 ! 可排除命中區塊。--ignore-case 以小寫比對，輸出保留原字形。--whitespace 預設 exact。leading 只忽略行首空白。tabs2、tabs4、tabs8 只比對行首縮排的欄數，Tab 前進到下一個 2、4 或 8 欄定位點，保留行內和行尾空白。trailing 忽略行尾空白，edges 忽略行首尾空白，collapse 將連續空格和 Tab 視為一個空格並忽略行尾空白，all 忽略所有半形空格與 Tab。
忽略空白時也忽略 CRLF 與 LF 差異，保留原文的相同行。只比較，不修改檔案。";

#[derive(Clone, Copy, PartialEq, Eq)]
enum Edit {
    Keep,
    Remove,
    Add,
}

fn lines(text: &str) -> Result<Vec<&str>> {
    ensure!(
        text.len() <= BYTES && !text.contains('\0'),
        "請提供 256 KiB 以內、不含 NUL 的 UTF-8 文字"
    );
    let lines: Vec<_> = text.split_inclusive('\n').take(LINES + 1).collect();
    ensure!(lines.len() <= LINES, "每側最多 {LINES} 行");
    Ok(lines)
}

// Myers 的每一層以累積刪除數索引。只保留仍能在預算內抵達終點的對角線。
struct Frontier {
    first: usize,
    ends: Vec<u16>,
}

impl Frontier {
    // 搜尋和回溯沿用同一個平手規則，確保重複行的區塊位置不變。
    fn predecessor(&self, removed: usize) -> (usize, Edit) {
        let i = removed - self.first;
        if i == 0 || (i < self.ends.len() && self.ends[i - 1] < self.ends[i]) {
            (usize::from(self.ends[i]), Edit::Add)
        } else {
            (usize::from(self.ends[i - 1]), Edit::Remove)
        }
    }
}

fn backtrack(trace: &[Frontier], mut removed: usize, mut x: usize, edits: &mut Vec<Edit>) {
    let prefix = edits.len();
    for row in trace.iter().rev() {
        let (start, op) = row.predecessor(removed);
        let deleted = usize::from(op == Edit::Remove);
        edits.extend(std::iter::repeat_n(Edit::Keep, x - start - deleted));
        edits.push(op);
        removed -= deleted;
        x = start;
    }
    edits[prefix..].reverse();
}

fn changes<T: PartialEq>(a: &[T], b: &[T]) -> (Vec<Edit>, bool) {
    bounded_changes(a, b, MAX_EDITS)
}

fn bounded_changes<T: PartialEq>(a: &[T], b: &[T], limit: usize) -> (Vec<Edit>, bool) {
    use Edit::*;
    let mut edits = Vec::with_capacity(a.len() + b.len());
    let prefix = a.iter().zip(b).take_while(|(l, r)| l == r).count();
    edits.resize(prefix, Keep);
    let (a, b) = (&a[prefix..], &b[prefix..]);
    let suffix = a
        .iter()
        .rev()
        .zip(b.iter().rev())
        .take_while(|(l, r)| l == r)
        .count();
    let (a, b) = (&a[..a.len() - suffix], &b[..b.len() - suffix]);
    let mut coarse = false;
    if !a.is_empty() && !b.is_empty() && a.len().abs_diff(b.len()) <= limit {
        // 最終刪除數減新增數必為兩側長度差，兩者合計不超過 limit。
        // 這兩個計數只會增加，裁去的路徑不可能再進入有效區間。
        let limit = limit.min(a.len() + b.len());
        let max_remove = (limit + a.len() - b.len()) / 2;
        let max_add = (limit + b.len() - a.len()) / 2;
        let mut trace = vec![Frontier { first: 0, ends: vec![0] }];
        'search: for d in 1..=max_remove + max_add {
            let previous = &trace[d - 1];
            let first = d.saturating_sub(max_add);
            let last = d.min(max_remove);
            let mut ends = Vec::with_capacity(last + 1 - first);
            for i in first..=last {
                let (start, op) = previous.predecessor(i);
                let mut x = start + usize::from(op == Remove);
                let mut y = x + d - 2 * i;
                while x < a.len() && y < b.len() && a[x] == b[y] {
                    x += 1;
                    y += 1;
                }
                if x == a.len() && y == b.len() {
                    backtrack(&trace, i, x, &mut edits);
                    break 'search;
                }
                ends.push(x as u16);
            }
            trace.push(Frontier { first, ends });
        }
    }
    // 大幅改寫仍可產生完整可套用的差異，避免建立無上限的追蹤矩陣。
    if edits.len() == prefix {
        coarse = !a.is_empty() && !b.is_empty();
        edits.extend(std::iter::repeat_n(Remove, a.len()));
        edits.extend(std::iter::repeat_n(Add, b.len()));
    }
    edits.extend(std::iter::repeat_n(Keep, suffix));
    (edits, coarse)
}

fn range(start: usize, size: usize) -> String {
    match size {
        0 => format!("{start},0"),
        1 => (start + 1).to_string(),
        _ => format!("{},{size}", start + 1),
    }
}
pub(crate) const WHITESPACE: [&str; 9] = ["exact", "leading", "trailing", "edges", "tabs2", "tabs4", "tabs8", "collapse", "all"];

// 比對鍵和輸出行分開。保留末尾有無換行的差別，避免接續新增行時黏到前一行。
fn keys<'a>(lines: &[&'a str], mode: &str, ignore_case: bool) -> Vec<(bool, usize, std::borrow::Cow<'a, str>)> {
    use std::borrow::Cow;
    lines.iter().map(|&line| {
        let body = line.strip_suffix("\r\n").or_else(|| line.strip_suffix('\n')).unwrap_or(line);
        let mut indent = 0;
        let mut text = match mode {
            "leading" => Cow::Borrowed(body.trim_start_matches([' ', '\t'])),
            "tabs2" | "tabs4" | "tabs8" => {
                // 只計算縮排佔用的欄位，避免將整段 Tab 展開成多份空白字串。
                let width = usize::from(mode.as_bytes()[4] - b'0');
                let content = body.trim_start_matches([' ', '\t']);
                for byte in body.as_bytes()[..body.len() - content.len()].iter().copied() {
                    indent += if byte == b'\t' { width - indent % width } else { 1 };
                }
                Cow::Borrowed(content)
            }
            "exact" => Cow::Borrowed(line),
            "trailing" => Cow::Borrowed(body.trim_end_matches([' ', '\t'])),
            "edges" => Cow::Borrowed(body.trim_matches([' ', '\t'])),
            "collapse" => {
                let trimmed = body.trim_end_matches([' ', '\t']);
                if trimmed.contains('\t') || trimmed.contains("  ") {
                    let mut normalized = String::with_capacity(trimmed.len());
                    for ch in trimmed.chars() {
                        if !matches!(ch, ' ' | '\t') {
                            normalized.push(ch);
                        } else if !normalized.ends_with(' ') {
                            normalized.push(' ');
                        }
                    }
                    Cow::Owned(normalized)
                } else {
                    Cow::Borrowed(trimmed)
                }
            }
            _ if body.contains([' ', '\t']) => Cow::Owned(body.replace([' ', '\t'], "")),
            _ => Cow::Borrowed(body),
        };
        if ignore_case {
            if text.is_ascii() {
                if text.bytes().any(|b| b.is_ascii_uppercase()) {
                    text.to_mut().make_ascii_lowercase();
                }
            } else {
                text = Cow::Owned(text.to_lowercase());
            }
        }
        (line.ends_with('\n'), indent, text)
    }).collect()
}

#[cfg(test)]
pub(crate) fn compare(left: &str, right: &str, context: usize) -> Result<Value> {
    compare_selected(left, right, context, None, "exact", "patch", false, None)
}

// 先檢查範圍，再走訪已配置的區塊。排除模式也不能重複指定同一編號。
fn numbered_ranges(count: usize, fields: &str, exclude: bool, kind: &str) -> Result<Vec<bool>> {
    let mut selected = vec![exclude; count];
    let number = |text: &str| -> Result<usize> {
        let n = text.trim().parse::<usize>().with_context(|| format!("{kind}須為正整數或連續範圍，例如 1-3,6"))?;
        ensure!((1..=count).contains(&n), "{kind} {n} 不存在，上限為 {count}");
        Ok(n)
    };
    for field in fields.split(',') {
        let (first, last) = match field.split_once('-') {
            Some((a, b)) => (number(a)?, number(b)?),
            None => {
                let n = number(field)?;
                (n, n)
            }
        };
        ensure!(first <= last, "{kind}範圍起點不可大於終點");
        for n in first..=last {
            ensure!(selected[n - 1] == exclude, "{kind} {n} 重複");
            selected[n - 1] = !exclude;
        }
    }
    Ok(selected)
}

// 只在原始增刪行上搜尋。編輯序列內的保留行仍會推進兩側游標。
fn matching_hunks(
    hunks: &[std::ops::Range<usize>], edits: &[Edit], left: &[&str], right: &[&str],
    selection: Option<&str>,
) -> Result<Vec<bool>> {
    let Some((scope, needle)) = selection.and_then(|value| value.split_once(':')) else {
        let Some(list) = selection.map(str::trim) else { return Ok(vec![true; hunks.len()]) };
        let (exclude, fields) = list.strip_prefix('!').map_or((false, list), |rest| (true, rest));
        return numbered_ranges(hunks.len(), fields, exclude, "區塊");
    };
    let exclude = scope.starts_with('!');
    let scope = scope.strip_prefix('!').unwrap_or(scope);
    if scope == "kind" {
        let expected = match needle {
            "insert" => (true, false),
            "delete" => (false, true),
            "replace" => (true, true),
            _ => anyhow::bail!("kind 請指定 insert、delete 或 replace"),
        };
        // 以未變更的行切開各段，避免前後文把不同位置的插入與刪除誤判為替換。
        return Ok(hunks.iter().map(|h| {
            let found = edits[h.clone()].split(|op| *op == Edit::Keep).any(|run| {
                (run.contains(&Edit::Add), run.contains(&Edit::Remove)) == expected
            });
            found != exclude
        }).collect());
    }
    // 排除作用在整個區塊，不能先反轉行號，否則多行變更可能再次命中。
    let numbers = match scope {
        "old" => Some(numbered_ranges(left.len(), needle, false, "原文行號")?),
        "new" => Some(numbered_ranges(right.len(), needle, false, "新版行號")?),
        "changed" | "added" | "removed" => None,
        _ => anyhow::bail!("請使用 changed、added、removed、old、new 或 kind 搜尋變更"),
    };
    ensure!(!needle.is_empty() && !needle.contains(['\r', '\n', '\0']), "請提供非空的單行搜尋文字");
    let mut flags = Vec::with_capacity(hunks.len());
    let (mut old, mut new, mut pos) = (0, 0, 0);
    for h in hunks {
        old += h.start - pos;
        new += h.start - pos;
        let mut found = false;
        for edit in &edits[h.clone()] {
            if !found {
                found = match (edit, &numbers) {
                    (Edit::Add, Some(lines)) if scope == "new" => lines[new],
                    (Edit::Remove, Some(lines)) if scope == "old" => lines[old],
                    (Edit::Add, None) if scope != "removed" => right[new].contains(needle),
                    (Edit::Remove, None) if scope != "added" => left[old].contains(needle),
                    _ => false,
                };
            }
            old += usize::from(*edit != Edit::Add);
            new += usize::from(*edit != Edit::Remove);
        }
        flags.push(found != exclude);
        pos = h.end;
    }
    Ok(flags)
}

#[derive(serde::Serialize)]
struct ChangeRange {
    hunk: usize,
    old_start: usize,
    old_count: usize,
    new_start: usize,
    new_count: usize,
}

// 在原文上尋找不重疊的共同前後綴，不建立字元陣列，保持線性時間。
#[derive(serde::Serialize)]
struct InlineChange {
    hunk: usize,
    old_start: usize,
    old_count: usize,
    new_start: usize,
    new_count: usize,
    column: usize,
    old_chars: usize,
    new_chars: usize,
    old_lf: bool,
    new_lf: bool,
}

#[derive(serde::Serialize)]
struct Segment {
    old_column: usize,
    new_column: usize,
    old_chars: usize,
    new_chars: usize,
}

#[derive(serde::Serialize)]
struct SegmentLine {
    #[serde(flatten)]
    span: InlineChange,
    segments: Vec<Segment>,
    coarse: bool,
}

fn segment_line(span: InlineChange, a: &str, b: &str) -> SegmentLine {
    use Edit::*;
    let single = |coarse| {
        let segment = Segment {
            old_column: span.column,
            new_column: span.column,
            old_chars: span.old_chars,
            new_chars: span.new_chars,
        };
        (vec![segment], coarse)
    };
    // 純增刪和行尾換行差異也保留一個定位點。
    let (segments, coarse) = if span.old_chars == 0 || span.new_chars == 0 {
        single(false)
    } else if span.old_chars + span.new_chars > INLINE_CHARS {
        single(true)
    } else {
        let window = |s: &str, n| s.chars().skip(span.column - 1).take(n).collect::<Vec<_>>();
        let (ops, coarse) = bounded_changes(&window(a, span.old_chars), &window(b, span.new_chars), 64);
        if coarse {
            single(true)
        } else {
            let (mut old_column, mut new_column) = (span.column, span.column);
            let mut segments = Vec::new();
            for run in ops.chunk_by(|x, y| (*x == Keep) == (*y == Keep)) {
                if run[0] == Keep {
                    old_column += run.len();
                    new_column += run.len();
                } else {
                    let old_chars = run.iter().filter(|&&op| op == Remove).count();
                    let new_chars = run.len() - old_chars;
                    segments.push(Segment { old_column, new_column, old_chars, new_chars });
                    old_column += old_chars;
                    new_column += new_chars;
                }
            }
            (segments, false)
        }
    };
    SegmentLine { span, segments, coarse }
}

fn inline_change(hunk: usize, old: usize, new: usize, a: &str, b: &str) -> InlineChange {
    let left = a.strip_suffix('\n').unwrap_or(a);
    let right = b.strip_suffix('\n').unwrap_or(b);
    let mut prefix = 0;
    let mut bytes = 0;
    for (x, y) in left.chars().zip(right.chars()) {
        if x != y { break; }
        prefix += 1;
        bytes += x.len_utf8();
    }
    let (left, right) = (&left[bytes..], &right[bytes..]);
    let suffix = left.chars().rev().zip(right.chars().rev()).take_while(|(x, y)| x == y).count();
    InlineChange {
        hunk, old_start: old + 1, old_count: 1, new_start: new + 1, new_count: 1,
        column: prefix + 1, old_chars: left.chars().count() - suffix,
        new_chars: right.chars().count() - suffix, old_lf: a.ends_with('\n'), new_lf: b.ends_with('\n'),
    }
}

pub(crate) fn compare_selected(
    left: &str, right: &str, context: usize, selection: Option<&str>, whitespace: &str, output: &str, ignore_case: bool, patch_path: Option<&str>,
) -> Result<Value> {
    use Edit::*;
    ensure!(context <= 20, "前後行數須介於 0 到 20");
    ensure!(patch_path.is_none() || output == "patch", "只有 patch 格式可指定路徑");
    let path = patch_path.unwrap_or("text");
    ensure!(
        path.len() <= 1024
            && !path.chars().any(|c| c.is_control() || matches!(c, '\\' | '"' | ':' | '\u{2028}' | '\u{2029}'))
            && path.split('/').all(|part| !part.is_empty() && part.trim() == part
                && !part.ends_with('.') && !part.eq_ignore_ascii_case(".git")),
        "請使用有效的 Git 專案相對路徑"
    );
    let merged = output == "merged";
    let side = match output {
        "patch" | "merged" | "ranges" | "spans" | "segments" => None,
        "added" => Some(Add),
        "removed" => Some(Remove),
        _ => anyhow::bail!("輸出格式須為 patch、added、removed、merged、ranges、spans 或 segments"),
    };
    let (a, b) = (lines(left)?, lines(right)?);
    ensure!(WHITESPACE.contains(&whitespace), "空白模式須為 exact、leading、trailing、edges、tabs2、tabs4、tabs8、collapse 或 all");
    let (edits, coarse) = if whitespace == "exact" && !ignore_case {
        changes(&a, &b)
    } else {
        changes(&keys(&a, whitespace, ignore_case), &keys(&b, whitespace, ignore_case))
    };
    let mut hunks: Vec<std::ops::Range<usize>> = Vec::new();
    for (i, edit) in edits.iter().enumerate() {
        if *edit == Keep { continue; }
        let start = i.saturating_sub(context);
        let end = (i + context + 1).min(edits.len());
        if let Some(last) = hunks.last_mut()
            && start <= last.end
        {
            last.end = end;
        } else {
            hunks.push(start..end);
        }
    }
    let selected = matching_hunks(&hunks, &edits, &a, &b, selection)?;
    let (mut removed, mut added, mut count) = (0, 0, 0);
    let mut patch = String::new();
    if output == "patch" && selected.iter().any(|&include| include) {
        writeln!(patch, "--- a/{path}\n+++ b/{path}")?;
    }
    let mut copied = 0;
    let (mut old, mut new, mut pos) = (0, 0, 0);
    for (index, (h, include)) in hunks.iter().zip(selected).enumerate() {
        old += h.start - pos;
        new += h.start - pos;
        let chunk = &edits[h.clone()];
        let before = chunk.iter().filter(|&&e| e != Add).count();
        let after = chunk.iter().filter(|&&e| e != Remove).count();
        // 略過的區塊只推進兩份來源的游標。輸出位置只計入已選的增刪行。
        if !include {
            old += before;
            new += after;
            pos = h.end;
            continue;
        }
        let output_start = old - removed + added;
        count += 1;
        added += chunk.len() - before;
        removed += chunk.len() - after;
        if matches!(output, "ranges" | "spans" | "segments") {
            // 直接使用兩份來源的游標，略過區塊不改變後續行號。
            let mut i = 0;
            while i < chunk.len() {
                if chunk[i] == Keep {
                    old += 1;
                    new += 1;
                    i += 1;
                    continue;
                }
                let (x, y) = (old, new);
                while i < chunk.len() && chunk[i] != Keep {
                    old += usize::from(chunk[i] == Remove);
                    new += usize::from(chunk[i] == Add);
                    i += 1;
                }
                if output != "ranges" && !coarse && old - x == new - y {
                    for n in 0..old - x {
                        let span = inline_change(index + 1, x + n, y + n, a[x + n], b[y + n]);
                        let record = if output == "segments" {
                            serde_json::to_string(&segment_line(span, a[x + n], b[y + n]))?
                        } else {
                            serde_json::to_string(&span)?
                        };
                        writeln!(patch, "{record}")?;
                    }
                    continue;
                }
                let range = ChangeRange {
                    hunk: index + 1,
                    old_start: x + 1,
                    old_count: old - x,
                    new_start: y + 1,
                    new_count: new - y,
                };
                writeln!(patch, "{}", serde_json::to_string(&range)?)?;
            }
            pos = h.end;
            continue;
        }
        if merged {
            // 未選取的變更及區塊間的原文都從左側取回，不套用空白正規化。
            patch.extend(a[copied..old].iter().copied());
            copied = old + before;
        } else if output == "patch" {
            writeln!(patch, "@@ -{} +{} @@", range(old, before), range(output_start, after))?;
        }
        for &edit in chunk {
            let (prefix, text) = match edit {
                Keep => (' ', a[old]),
                Remove => ('-', a[old]),
                Add => ('+', b[new]),
            };
            if merged {
                if edit != Remove { patch.push_str(text); }
            } else if let Some(wanted) = side {
                if edit == wanted {
                    patch.push_str(text);
                }
            } else {
                patch.push(prefix);
                patch.push_str(text);
                if !text.ends_with('\n') {
                    patch.push_str("\n\\ No newline at end of file\n");
                }
            }
            old += usize::from(edit != Add);
            new += usize::from(edit != Remove);
        }
        pos = h.end;
    }
    if merged {
        patch.extend(a[copied..].iter().copied());
    }
    let mut result = json!({"equal":hunks.is_empty(),"added":added,"removed":removed,
        "hunks":count,"coarse":coarse});
    result["text"] = Value::String(patch);
    Ok(result)
}

fn read(path: &str, limit: usize) -> Result<String> {
    let mut data = String::new();
    let input: Box<dyn Read> = if path == "-" {
        Box::new(io::stdin().lock())
    } else {
        ensure!(Path::new(path).is_file(), "請指定一般檔案");
        Box::new(std::fs::File::open(path)?)
    };
    input
        .take(limit as u64 + 1)
        .read_to_string(&mut data)
        .context("無法讀取 UTF-8 文字")?;
    Ok(data)
}
pub fn patch_cli(args: &[String]) -> Result<()> {
    const USAGE: &str = "agenticos --text-patch [--reverse] 輸入檔 差異檔
預設由原文產生新版。--reverse 由新版還原原文。任一側可用 - 讀取標準輸入。輸出 UTF-8 文字，不寫入檔案。";
    if args == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let (source, patch, reverse) = match args {
        [flag, source, patch] if flag == "--reverse" => (source, patch, true),
        [source, patch] => (source, patch, false),
        _ => anyhow::bail!("{USAGE}"),
    };
    ensure!(source != "-" || patch != "-", "標準輸入只能使用一次");
    let result = apply(&read(source, BYTES)?, &read(patch, apply::LIMIT)?, reverse)?;
    print!("{}", result["text"].as_str().unwrap());
    Ok(())
}

pub fn cli(args: &[String]) -> Result<()> {
    let mut paths = Vec::new();
    let mut context = None;
    let mut selection = None;
    let mut whitespace = None;
    let mut ignore_case = false;
    let mut output = None;
    let mut patch_path = None;
    let mut json = false;
    let mut options = true;
    let mut it = args.iter().map(String::as_str);
    while let Some(arg) = it.next() {
        match arg {
            "--help" if options => {
                println!("{HELP}");
                return Ok(());
            }
            "--" if options => options = false,
            "--json" if options => json = true,
            "--patch-path" if options && patch_path.is_none() => patch_path = Some(it.next().context(HELP)?),
            "--output" if options && output.is_none() => output = Some(it.next().context(HELP)?),
            "--ignore-case" if options && !ignore_case => ignore_case = true,
            "--whitespace" if options && whitespace.is_none() => whitespace = Some(it.next().context(HELP)?),
            "--hunks" if options && selection.is_none() => selection = Some(it.next().context(HELP)?),
            "--context" if options && context.is_none() => {
                context = Some(it.next().context(HELP)?.parse::<usize>().context(HELP)?)
            }
            _ => {
                ensure!(!options || !arg.starts_with('-') || arg == "-", "{HELP}");
                paths.push(arg);
            }
        }
    }
    let [a, b] = paths[..] else {
        anyhow::bail!("{HELP}")
    };
    ensure!(a != "-" || b != "-", "標準輸入只能使用一次");
    let context = context.unwrap_or(3);
    ensure!(context <= 20, "前後行數須介於 0 到 20");
    let result = compare_selected(&read(a, BYTES)?, &read(b, BYTES)?, context, selection, whitespace.unwrap_or("exact"), output.unwrap_or("patch"), ignore_case, patch_path)?;
    if json {
        println!("{result}");
    } else {
        if result["coarse"] == true {
            eprintln!("變更多，已將中段整段列為替換。");
        }
        print!("{}", result["text"].as_str().unwrap());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn repeated_lines_are_minimal_and_reversible() {
        let sequences: Vec<Vec<_>> = (1..128usize)
            .map(|n| {
                (0..n.ilog2())
                    .map(|bit| {
                        if n & (1 << bit) == 0 {
                            "甲\n"
                        } else {
                            "乙\n"
                        }
                    })
                    .collect()
            })
            .collect();
        for a in &sequences {
            for b in &sequences {
                let (script, coarse) = changes(a, b);
                assert!(!coarse);
                let (mut i, mut j, mut cost) = (0, 0, 0);
                for &edit in &script {
                    match edit {
                        Edit::Keep => {
                            assert_eq!(a[i], b[j]);
                            i += 1;
                            j += 1;
                        }
                        Edit::Add => {
                            j += 1;
                            cost += 1;
                        }
                        Edit::Remove => {
                            i += 1;
                            cost += 1;
                        }
                    }
                }
                assert_eq!((i, j), (a.len(), b.len()));
                let mut lcs = [[0; 7]; 7];
                for (i, x) in a.iter().enumerate() {
                    for (j, y) in b.iter().enumerate() {
                        lcs[i + 1][j + 1] = if x == y {
                            lcs[i][j] + 1
                        } else {
                            lcs[i + 1][j].max(lcs[i][j + 1])
                        };
                    }
                }
                assert_eq!(cost, i + j - 2 * lcs[i][j]);
                // 只留下恰好足夠的預算時，連平手時選中的編輯順序也必須相同。
                for limit in [cost, cost + 1] {
                    let (bounded, coarse) = bounded_changes(a, b, limit);
                    assert!(!coarse && bounded == script, "{a:?} {b:?} {limit}");
                }
            }
        }
    }

    #[test]
    fn edit_budget_keeps_extreme_diagonals_and_full_length_coordinates() {
        let a = vec![0; LINES];
        let mut b = a.clone();
        for i in 0..MAX_EDITS / 2 {
            b[i * (LINES - 1) / (MAX_EDITS / 2 - 1)] = 1;
        }
        let (script, coarse) = changes(&a, &b);
        assert!(!coarse);
        assert_eq!(script.iter().filter(|&&e| e != Edit::Keep).count(), MAX_EDITS);
        assert!(bounded_changes(&a, &b, MAX_EDITS - 1).1);

        // 首尾不同，但中間可沿最外側的單一對角線找到相同行。
        let mut longer = vec![1; MAX_EDITS + 1];
        longer[MAX_EDITS / 2] = 0;
        for (left, right) in [(&a[..1], &longer[..]), (&longer[..], &a[..1])] {
            let (script, coarse) = changes(left, right);
            assert!(!coarse && script[MAX_EDITS / 2] == Edit::Keep);
            assert!(bounded_changes(left, right, MAX_EDITS - 1).1);
        }
    }
    #[test]
    fn line_endings_context_and_limits() -> Result<()> {
        assert_eq!(compare("", "", 3)?["text"], "");
        assert_eq!(
            compare("甲\r\n", "甲", 0)?["text"],
            "--- a/text\n+++ b/text\n@@ -1 +1 @@\n-甲\r\n+甲\n\\ No newline at end of file\n"
        );
        assert_eq!(compare("x\na\nb\ny", "z\na\nb\nw", 0)?["hunks"], 2);
        assert_eq!(compare("x\na\nb\ny", "z\na\nb\nw", 1)?["hunks"], 1);
        assert!(compare("a", "b", 21).is_err());
        assert!(compare("\0", "", 1).is_err());
        assert!(compare("", "ả".repeat(BYTES / 3 + 1).as_str(), 3).is_err());
        assert!(compare(&"\n".repeat(LINES + 1), "", 3).is_err());
        let large = compare(&"a\n".repeat(600), &"b\n".repeat(600), 3)?;
        assert_eq!(large["coarse"], true);
        assert_eq!(large["added"], 600);
        assert_eq!(large["removed"], 600);
        Ok(())
    }
}
