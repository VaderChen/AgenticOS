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
const HELP: &str = "agenticos --text-diff [--context 0..20] [--hunks 1,3] [--ignore-case] [--whitespace exact|trailing|edges|collapse|all] [--output patch|added|removed|merged] [--json] 舊檔 新檔
任一側可用 - 讀取標準輸入。每側限 UTF-8、256 KiB、16384 行。
--output 預設 patch，added 只取新增行，removed 只取刪除行，merged 輸出套用所選區塊後的全文。預設輸出統一格式差異，保留前後各 3 行。--hunks 指定要輸出的區塊編號，從 1 開始，以逗號分隔。--ignore-case 以小寫比對，輸出保留原字形。--whitespace 預設 exact。trailing 忽略行尾空白，edges 忽略行首尾空白，collapse 將連續空格和 Tab 視為一個空格並忽略行尾空白，all 忽略所有半形空格與 Tab。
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

// Myers 前沿只存可到達的對角線。相同距離優先保留刪除在前的順序。
fn insertion(previous: &[usize], i: usize) -> bool {
    i == 0 || (i < previous.len() && previous[i - 1] < previous[i])
}
fn changes<T: PartialEq>(a: &[T], b: &[T]) -> (Vec<Edit>, bool) {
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
    if !a.is_empty() && !b.is_empty() && a.len().abs_diff(b.len()) <= MAX_EDITS {
        let mut trace = vec![vec![0usize]];
        'search: for d in 1..=MAX_EDITS.min(a.len() + b.len()) {
            let previous = &trace[d - 1];
            let mut next = Vec::with_capacity(d + 1);
            for i in 0..=d {
                let mut x = if insertion(previous, i) {
                    previous[i]
                } else {
                    previous[i - 1] + 1
                };
                let mut y = x + d - 2 * i;
                while x < a.len() && y < b.len() && a[x] == b[y] {
                    x += 1;
                    y += 1;
                }
                if x == a.len() && y == b.len() {
                    let mut diagonal = i;
                    for j in (0..d).rev() {
                        let add = insertion(&trace[j], diagonal);
                        if !add {
                            diagonal -= 1;
                        }
                        let start = trace[j][diagonal];
                        edits.extend(std::iter::repeat_n(Keep, x - start - usize::from(!add)));
                        edits.push(if add { Add } else { Remove });
                        x = start;
                    }
                    edits[prefix..].reverse();
                    break 'search;
                }
                next.push(x);
            }
            trace.push(next);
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
pub(crate) const WHITESPACE: [&str; 5] = ["exact", "trailing", "edges", "collapse", "all"];

// 比對鍵和輸出行分開。保留末尾有無換行的差別，避免接續新增行時黏到前一行。
fn keys<'a>(lines: &[&'a str], mode: &str, ignore_case: bool) -> Vec<(bool, std::borrow::Cow<'a, str>)> {
    use std::borrow::Cow;
    lines.iter().map(|&line| {
        let body = line.strip_suffix("\r\n").or_else(|| line.strip_suffix('\n')).unwrap_or(line);
        let mut text = match mode {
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
        (line.ends_with('\n'), text)
    }).collect()
}

#[cfg(test)]
pub(crate) fn compare(left: &str, right: &str, context: usize) -> Result<Value> {
    compare_selected(left, right, context, None, "exact", "patch", false)
}

pub(crate) fn compare_selected(
    left: &str, right: &str, context: usize, selection: Option<&str>, whitespace: &str, output: &str, ignore_case: bool,
) -> Result<Value> {
    use Edit::*;
    ensure!(context <= 20, "前後行數須介於 0 到 20");
    let merged = output == "merged";
    let side = match output {
        "patch" | "merged" => None,
        "added" => Some(Add),
        "removed" => Some(Remove),
        _ => anyhow::bail!("輸出格式須為 patch、added、removed 或 merged"),
    };
    let (a, b) = (lines(left)?, lines(right)?);
    ensure!(WHITESPACE.contains(&whitespace), "空白模式須為 exact、trailing、edges、collapse 或 all");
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
    let mut selected = vec![selection.is_none(); hunks.len()];
    if let Some(list) = selection {
        for part in list.split(',') {
            let n = part.trim().parse::<usize>().context("區塊編號須為逗號分隔的正整數")?;
            ensure!((1..=hunks.len()).contains(&n), "區塊 {n} 不存在，共 {} 處變更", hunks.len());
            ensure!(!selected[n - 1], "區塊編號 {n} 重複");
            selected[n - 1] = true;
        }
    }
    let (mut removed, mut added, mut count) = (0, 0, 0);
    let mut patch = String::new();
    if output == "patch" && !hunks.is_empty() {
        patch.push_str("--- a/text\n+++ b/text\n");
    }
    let mut copied = 0;
    let (mut old, mut new, mut pos) = (0, 0, 0);
    for (h, include) in hunks.iter().zip(selected) {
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
    Ok(
        json!({"equal":hunks.is_empty(),"added":added,"removed":removed,"hunks":count,
        "coarse":coarse,"text":patch}),
    )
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
    let result = compare_selected(&read(a, BYTES)?, &read(b, BYTES)?, context, selection, whitespace.unwrap_or("exact"), output.unwrap_or("patch"), ignore_case)?;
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
                for edit in script {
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
            }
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
