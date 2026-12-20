//! 在本機驗證 JSON。排版僅替換字串外空白，避免數值轉型、重排或合併欄位。
mod apply;
mod columns;
mod scalar_order;
pub(crate) mod schema;
mod entries;
mod jsonc;
mod infer;
mod reports;
mod profile;
pub(crate) use apply::{apply, merge};
mod patch;
mod sort;
mod fields;
use anyhow::{Context, Result, bail, ensure};
pub(crate) use patch::patch;
use serde_json::{json, value::RawValue};
use std::io::{Read, Write};

pub(crate) const ID: &str = "development.json";
pub(crate) const MODES: &[&str] = &[
    "number-range", "percentiles", "infer-schema", "infer-schema-jsonl",
    "sort-asc", "sort-desc", "argsort-asc", "argsort-desc",
    "flat",
    "flat-deep",
    "camel-keys", "snake-keys", "camel-keys-jsonl", "snake-keys-jsonl",
    "pascal-keys", "kebab-keys", "constant-keys",
    "pascal-keys-jsonl", "kebab-keys-jsonl", "constant-keys-jsonl",
    "strip-nulls",
    "strip-nulls-jsonl",
    "validate",
    "pretty",
    "sort",
    "compact",
    "validate-jsonl",
    "from-jsonl",
    "to-jsonl",
    "duplicates",
    "flatten",
    "summary",
    "summary-jsonl",
    "duplicates-jsonl",
    "flatten-jsonl",
    "profile",
    "profile-jsonl",
    "from-jsonc",
    "entries",
    "from-entries",
    "transpose",
    "to-matrix", "from-matrix",
    "to-columns",
    "from-columns",
    "reverse",
    "reverse-jsonl",
    "unique",
    "unique-jsonl",
    "frequency",
    "frequency-jsonl",
];

pub(crate) fn validation(mode: &str) -> bool {
    matches!(mode, "validate" | "validate-jsonl")
}

const LIMIT: usize = 1024 * 1024;
const OUTPUT_LIMIT: usize = LIMIT * 4;
const HELP: &str = "agenticos --json-tools validate|camel-keys|snake-keys|pascal-keys|kebab-keys|constant-keys|strip-nulls|pretty|compact|from-jsonc|sort|entries|from-entries|transpose|flat|flat-deep|number-range|percentiles|infer-schema|sort-asc|sort-desc|argsort-asc|argsort-desc|to-matrix|from-matrix|to-columns|from-columns|reverse|unique|frequency|duplicates|flatten|summary|profile [檔案|-]
agenticos --json-tools validate-jsonl|camel-keys-jsonl|snake-keys-jsonl|pascal-keys-jsonl|kebab-keys-jsonl|constant-keys-jsonl|strip-nulls-jsonl|reverse-jsonl|unique-jsonl|frequency-jsonl|summary-jsonl|infer-schema-jsonl|profile-jsonl|duplicates-jsonl|flatten-jsonl|from-jsonl|to-jsonl [檔案|-]
agenticos --json-tools rank|rank-jsonl asc|desc|text-asc|text-desc 筆數 JSON指標 [--rows 陣列路徑] [--group 分組指標] [檔案|-]
排名保留完整紀錄，同分依輸入順序，筆數 1 至 4096，輸入與輸出各限 256 KiB。數字採十進位，不接受指數。
agenticos --json-tools page JSON指標 頁碼 [檔案|-]\nagenticos --json-tools select|keys JSON指標 [檔案|-]
agenticos --json-tools find-key 鍵名 [檔案|-]（遞迴精確比對，依來源順序列出 pointer、value）
agenticos --json-tools union|intersection|difference|symmetric-difference 第一份陣列 第二份陣列（聯集、交集、第一份獨有、僅單邊出現）
agenticos --json-tools zip 第一份陣列 第二份陣列（等長陣列逐項配對）
agenticos --json-tools concat 第一份陣列 第二份陣列（按順序串接，保留重複值）
agenticos --json-tools merge 原始檔 合併檔（物件遞迴合併，欄位 null 表示刪除，陣列整組替換）
agenticos --json-tools patch 原始檔 目標檔（其中一份可用 -，輸出 JSON Patch）
agenticos --json-tools apply 原始檔 差異檔（add、replace、remove、move、copy、test，差異檔上限 4 MiB）
camel-keys、snake-keys、pascal-keys、kebab-keys 和 constant-keys 遞迴轉換英數鍵名為 camelCase、snake_case、PascalCase、kebab-case 和 SCREAMING_SNAKE_CASE，遇同名鍵即停止。加 -jsonl 可逐行處理。
strip-nulls 和 strip-nulls-jsonl 遞迴移除物件中值為 null 的欄位，保留陣列索引。
entries 將物件依原順序轉為鍵值對陣列，from-entries 將每組 [字串鍵名, 值] 還原為物件，保留重複鍵。
to-matrix 將物件陣列轉成首列為欄名的二維陣列，from-matrix 依首列唯一字串欄名還原等寬資料列。
to-columns 依首筆欄序把同欄物件陣列轉為欄陣列物件，from-columns 還原等長非空欄。最多 4096 欄。
transpose 互換二維陣列的行與列，每列需等長且非空。
infer-schema-jsonl 逐行合併樣本，產生每筆資料共用的規格，略過空白行。
infer-schema 從 JSON 樣本推導型別與必填欄位，合併陣列元素，最多 20 層、4096 個欄位。
percentiles 回傳非空數字陣列的筆數與 p50、p90、p95、p99，升冪排序後按百分比乘筆數向上取整取樣，名次從 1 起算。
number-range 回傳非空數字陣列的筆數、最小值、最大值和各自首次出現的索引（從 0 起算）。
argsort-asc 和 argsort-desc 回傳排序後各項在原陣列的索引（從 0 起算），等值保留原順序。
sort-asc 和 sort-desc 穩定排序純量陣列，升冪依序為 null、false、true、數字和字串。
flat 展平一層子陣列，flat-deep 展平所有子陣列，皆保留物件內的陣列。
reverse 反轉陣列元素順序，reverse-jsonl 反轉逐行紀錄，保留重複值和巢狀順序。
frequency 統計陣列，frequency-jsonl 統計逐行資料，輸出 value、count 陣列。次數由高到低，同次數按首見順序。
unique 對陣列去重，unique-jsonl 對逐行資料去重。忽略物件鍵序與字串外空白，保留首筆及數字、字串的原始寫法。
from-jsonc 移除行註解、區塊註解與尾端逗號，再驗證及縮排。
profile 分析物件陣列，profile-jsonl 分析逐行物件。按首見順序統計第一層欄位的缺漏、null 和各型別筆數。最多 4096 欄，同筆不接受重複欄名。
summary 統計各型別數量、鍵數及最大容器深度，根純量深度為 0。
flatten 依來源順序列出每個值與空容器的 JSON 指標及原值，保留重複路徑。
duplicates 依來源順序列出重複鍵的 JSON 指標、首次及本次行列位置。
summary-jsonl 逐行累計型別、鍵數、最大深度和非空白記錄筆數，不加外層陣列。
duplicates-jsonl 逐筆尋找重複鍵，flatten-jsonl 逐筆展開路徑與原值。line 為原始行號，從 1 起算。
JSONL 驗證與匯入會略過空白行。from-jsonl 合併為陣列，to-jsonl 將陣列拆成每行一筆。
驗證、縮排、壓縮 UTF-8 JSON、取出指定值或列出鍵名與索引。省略路徑時從標準輸入讀取。輸入上限 1 MiB，輸出上限 4 MiB。";

pub(crate) fn manifest() -> Result<crate::apps::Manifest> {
    crate::apps::parse(
        &json!({
            "format":1,"revision":30,"id":ID,"category":"development",
            "name":{"en":"JSON Tools","zh-TW":"JSON 工具","ja":"JSON ツール","ko":"JSON 도구"},
            "fields":[],"actions":[],
            "view":{"type":"web","html":include_str!("../apps/json-tools/index.html"),
                    "script":include_str!("../apps/json-tools/tools.js")}
        })
        .to_string(),
    )
}

// 比對用排序副本，輸出保留第一次出現的鍵序與字面值。
fn group_records(text: &str, lines: bool, frequency: bool) -> Result<String> {
    let mut records = String::new();
    let input = if lines {
        text
    } else {
        append_document(text, "to-jsonl", &mut records, 0)?;
        &records
    };
    let mut seen = std::collections::HashMap::new();
    let mut counts: Vec<(String, usize)> = Vec::new();
    let mut output = String::with_capacity(text.len());
    let mut compact = String::new();
    if !lines {
        output.push('[');
    }
    for (index, line) in input.lines().enumerate() {
        let record = if lines {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                continue;
            }
            compact.clear();
            append_document(line, "compact", &mut compact, 0)
                .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", index + 1))?;
            compact.as_str()
        } else {
            line
        };
        let next = seen.len();
        let index = *seen.entry(sort::sorted(record, false)?).or_insert(next);
        if index != next {
            if frequency {
                counts[index].1 += 1;
            }
        } else if frequency {
            counts.push((record.to_owned(), 1));
        } else {
            if next > 0 {
                output.push(if lines { '\n' } else { ',' });
            }
            output.push_str(record);
        }
    }
    if frequency {
        use std::fmt::Write as _;
        counts.sort_by_key(|(_, count)| std::cmp::Reverse(*count));
        output.clear();
        output.push('[');
        for (i, (record, count)) in counts.into_iter().enumerate() {
            if i > 0 {
                output.push(',');
            }
            write!(output, r#"{{"value":{record},"count":{count}}}"#)?;
            ensure!(output.len() < OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        }
    }
    if !lines || frequency {
        output.push(']');
    }
    Ok(output)
}

// 依原始順序驗證，保留錯誤行號。壓縮後每筆恰佔一行，不需重建數值或物件。
fn reverse_records(text: &str, lines: bool) -> Result<String> {
    let mut records = String::with_capacity(text.len());
    if lines {
        for (index, line) in text.lines().enumerate() {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                continue;
            }
            append_document(line, "compact", &mut records, 0)
                .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", index + 1))?;
            records.push('\n');
        }
    } else {
        append_document(text, "to-jsonl", &mut records, 0)?;
    }
    let mut output = String::with_capacity(records.len() + 2);
    if !lines {
        output.push('[');
    }
    for (index, record) in records.lines().rev().enumerate() {
        if index > 0 {
            output.push(if lines { '\n' } else { ',' });
        }
        output.push_str(record);
    }
    if !lines {
        output.push(']');
    }
    Ok(output)
}

fn transpose(text: &str) -> Result<String> {
    // 以現有分行器切出儲存格，保留原始數值、跳脫字元和重複鍵。
    let mut records = String::new();
    append_document(text, "to-jsonl", &mut records, 0)?;
    let mut cells = String::with_capacity(records.len());
    let mut height = 0;
    let mut width = 0;
    for row in records.lines() {
        let start = cells.len();
        append_document(row, "to-jsonl", &mut cells, 0)?;
        let count = cells[start..].lines().count();
        cells.push('\n');
        if height == 0 {
            width = count;
        }
        height += 1;
        ensure!(count > 0 && count == width, "第 {height} 列須非空且與首列等長");
    }
    let values: Vec<_> = cells.lines().collect();
    let mut out = String::with_capacity(text.len());
    out.push('[');
    for col in 0..width {
        if col > 0 {
            out.push(',');
        }
        out.push('[');
        for row in 0..height {
            if row > 0 {
                out.push(',');
            }
            out.push_str(values[row * width + col]);
        }
        out.push(']');
    }
    out.push(']');
    Ok(out)
}

// 僅拆開連續的外層陣列。遇到物件或到達指定層數，就一次複製整段原始值。
fn flatten_arrays(text: &str, deep: bool) -> Result<String> {
    let mut compact = String::with_capacity(text.len());
    append_document(text, "compact", &mut compact, 0)?;
    ensure!(compact.starts_with('['), "請輸入 JSON 陣列");
    let mut rest = &compact[1..compact.len() - 1];
    let mut out = String::with_capacity(compact.len());
    out.push('[');
    let mut depth = 0usize;
    while let Some(first) = rest.as_bytes().first() {
        match *first {
            b'[' if deep || depth == 0 => depth += 1,
            b']' => depth -= 1,
            b',' => (),
            _ => {
                if out.len() > 1 {
                    out.push(',');
                }
                out.push_str(sort::token(&mut rest)?);
                continue;
            }
        }
        rest = &rest[1..];
    }
    out.push(']');
    Ok(out)
}

pub(crate) fn transform(text: &str, mode: &str) -> Result<String> {
    ensure!(MODES.contains(&mode), "{HELP}");
    ensure!(text.len() <= LIMIT, "JSON 輸入超過 1 MiB");
    let mut out = String::new();
    if matches!(mode, "infer-schema" | "infer-schema-jsonl") {
        return infer::infer(text, mode.ends_with("-jsonl"));
    }
    if mode == "percentiles" {
        return scalar_order::percentiles(text);
    }
    if mode == "number-range" {
        return scalar_order::range(text);
    }
    if matches!(mode, "sort-asc" | "sort-desc" | "argsort-asc" | "argsort-desc") {
        return scalar_order::sort(text, mode.ends_with("-desc"), mode.starts_with("argsort-"));
    }
    if matches!(mode, "flat" | "flat-deep") {
        return flatten_arrays(text, mode == "flat-deep");
    }
    if matches!(mode, "entries" | "from-entries") {
        return entries::convert(text, mode == "entries");
    }
    if matches!(mode, "to-columns" | "from-columns" | "to-matrix" | "from-matrix") {
        return columns::convert(text, mode);
    }
    if mode == "transpose" {
        return transpose(text);
    }
    if matches!(mode, "reverse" | "reverse-jsonl") {
        return reverse_records(text, mode == "reverse-jsonl");
    }
    if matches!(mode, "unique" | "unique-jsonl" | "frequency" | "frequency-jsonl") {
        return group_records(text, mode.ends_with("-jsonl"), mode.starts_with("frequency"));
    }
    if matches!(mode, "profile" | "profile-jsonl") {
        return profile::run(text, mode == "profile-jsonl");
    }
    if matches!(mode, "duplicates" | "flatten") {
        append_document(text, "validate", &mut out, 0)?;
        out.push('[');
        reports::append(text, mode == "flatten", None, &mut out)?;
        return Ok(reports::finish(out));
    }
    if let Some(op) = fields::operation(mode) {
        fields::append(text, &mut out, op)?;
    } else if mode == "from-jsonc" {
        append_document(&jsonc::strip(text)?, "pretty", &mut out, 0)?;
    } else if mode == "sort" {
        let mut compact = String::with_capacity(text.len());
        append_document(text, "compact", &mut compact, 0)?;
        append_document(&sort::sorted(&compact, false)?, "pretty", &mut out, 0)?;
    } else if mode.ends_with("-jsonl") && mode != "to-jsonl" {
        let report = matches!(mode, "duplicates-jsonl" | "flatten-jsonl");
        let mut summary = (mode == "summary-jsonl").then(|| Summary {
            records: Some(0),
            ..Summary::default()
        });
        let merge = mode == "from-jsonl";
        let fields_op = fields::operation(mode.trim_end_matches("-jsonl"));
        if merge || report {
            out.push('[');
        }
        for (i, line) in text.lines().enumerate() {
            if line.trim_matches([' ', '\t', '\r']).is_empty() {
                continue;
            }
            if let Some(op) = fields_op {
                if !out.is_empty() {
                    out.push('\n');
                }
                fields::append(line, &mut out, op)
                    .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
                continue;
            }
            if merge && out.len() > 1 {
                out.push(',');
            }
            // 合併時需為外層陣列預留一層。全部驗證完畢才交付結果。
            scan_document(
                line,
                if merge { "compact" } else { "validate" },
                &mut out,
                usize::from(merge),
                128,
                summary.as_mut(),
            )
            .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
            if report {
                reports::append(line, mode == "flatten-jsonl", Some(i + 1), &mut out)
                    .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
            }
        }
        if report {
            return Ok(reports::finish(out));
        }
        if let Some(stats) = summary {
            return Ok(serde_json::to_string(&stats)?);
        }
        if merge {
            out.push(']');
        }
    } else {
        append_document(text, mode, &mut out, 0)?;
    }
    Ok(out)
}

fn append_document(text: &str, mode: &str, out: &mut String, base: usize) -> Result<()> {
    append_with_limit(text, mode, out, base, 128)
}

#[derive(Default, serde::Serialize)]
struct Summary {
    arrays: usize,
    booleans: usize,
    keys: usize,
    max_depth: usize,
    nulls: usize,
    numbers: usize,
    objects: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    records: Option<usize>,
    strings: usize,
    values: usize,
}

impl Summary {
    // 原文已驗證。只在值的開頭計數，避免轉換數字或合併同名欄位。
    fn observe(&mut self, previous: char, c: char, depth: usize) {
        if c == ':' {
            self.keys += 1;
            self.strings -= 1;
            self.values -= 1;
        } else if matches!(previous, ' ' | '[' | '{' | ',' | ':') && !matches!(c, ']' | '}') {
            self.values += 1;
            self.max_depth = self.max_depth.max(depth);
            match c {
                '[' => self.arrays += 1,
                '{' => self.objects += 1,
                '"' => self.strings += 1,
                't' | 'f' => self.booleans += 1,
                'n' => self.nulls += 1,
                _ => self.numbers += 1,
            }
        }
    }
}

fn append_with_limit(
    text: &str,
    mode: &str,
    out: &mut String,
    base: usize,
    max_depth: usize,
) -> Result<()> {
    let mut summary = (mode == "summary").then(Summary::default);
    scan_document(text, mode, out, base, max_depth, summary.as_mut())?;
    if let Some(stats) = summary {
        out.push_str(&serde_json::to_string(&stats)?);
    }
    Ok(())
}

// JSONL 各筆共用計數器，每筆的深度和詞法狀態獨立。
fn scan_document(
    text: &str,
    mode: &str,
    out: &mut String,
    base: usize,
    max_depth: usize,
    mut summary: Option<&mut Summary>,
) -> Result<()> {
    let raw = serde_json::from_str::<&RawValue>(text)?;
    let lines = mode == "to-jsonl";
    ensure!(!lines || raw.get().starts_with('['), "請輸入 JSON 陣列");
    let pretty = mode == "pretty";
    let mut quoted = false;
    let mut escaped = false;
    let mut previous = ' ';
    let mut depth = base + usize::from(lines);
    let value = raw.get();
    let body = if lines {
        &value[1..value.len() - 1]
    } else {
        value
    };
    let emit = mode != "validate" && summary.is_none();
    for c in body.chars() {
        if quoted {
            if !escaped && c == '"' {
                quoted = false;
            }
            escaped = !escaped && c == '\\';
        } else {
            if c.is_ascii_whitespace() {
                continue;
            }
            // 只替換最外層的分隔符，字串和子陣列中的逗號保持原樣。
            if lines && depth == 1 && c == ',' {
                out.push('\n');
                continue;
            }
            let closing = matches!(c, ']' | '}');
            let opening = matches!(previous, '[' | '{');
            if closing {
                depth -= 1;
            }
            if pretty {
                if previous == ':' {
                    out.push(' ');
                } else if previous == ',' || opening != closing {
                    out.push('\n');
                    out.extend(std::iter::repeat_n(' ', depth * 2));
                }
            }
            if matches!(c, '[' | '{') {
                depth += 1;
                ensure!(depth <= max_depth, "JSON 巢狀超過 {max_depth} 層");
            }
            if let Some(stats) = &mut summary {
                stats.observe(previous, c, depth);
            }
            quoted = c == '"';
        }
        if emit {
            out.push(c);
        }
        ensure!(out.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
        previous = c;
    }
    if let Some(count) = summary.and_then(|stats| stats.records.as_mut()) {
        *count += 1;
    }
    Ok(())
}

pub(crate) fn find_key(text: &str, key: &str) -> Result<String> {
    transform(text, "validate")?;
    reports::find(text, key)
}

pub(crate) fn page(text:&str,pointer:&str,page:&str)->Result<serde_json::Value> {
    transform(text,"validate")?;
    let raw=crate::transform::select_raw(text,pointer)?;
    let value:&serde_json::value::RawValue=serde_json::from_str(raw)?;
    crate::tool_result::json_page(&value,page.parse::<usize>()?)
}

pub(crate) fn select(text: &str, pointer: &str) -> Result<String> {
    // 整份文件也必須符合工具的深度和大小限制。
    transform(text, "validate")?;
    Ok(crate::transform::select_raw(text, pointer)?.to_owned())
}

// 逐項略過值，不建立整棵 JSON 樹，也不讓映射表合併或重排鍵名。
struct Keys;

impl<'de> serde::de::Visitor<'de> for Keys {
    type Value = String;

    fn expecting(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("JSON 物件或陣列")
    }

    fn visit_map<M: serde::de::MapAccess<'de>>(self, mut map: M) -> Result<String, M::Error> {
        use serde::de::Error;
        let mut output = vec![b'['];
        while let Some(key) = map.next_key::<String>()? {
            map.next_value::<&RawValue>()?;
            if output.len() > 1 {
                output.push(b',');
            }
            serde_json::to_writer(&mut output, &key).map_err(M::Error::custom)?;
        }
        output.push(b']');
        String::from_utf8(output).map_err(M::Error::custom)
    }

    fn visit_seq<S: serde::de::SeqAccess<'de>>(self, mut seq: S) -> Result<String, S::Error> {
        use std::fmt::Write;
        let mut output = String::from("[");
        let mut index = 0usize;
        while seq.next_element::<&RawValue>()?.is_some() {
            if index > 0 {
                output.push(',');
            }
            write!(output, "{index}").unwrap();
            index += 1;
        }
        output.push(']');
        Ok(output)
    }
}

pub(crate) fn keys(text: &str, pointer: &str) -> Result<String> {
    use serde::Deserializer;
    transform(text, "validate")?;
    let value = crate::transform::select_raw(text, pointer)?;
    ensure!(value.starts_with(['{', '[']), "請指定 JSON 物件或陣列");
    let output = serde_json::Deserializer::from_str(value).deserialize_any(Keys)?;
    ensure!(output.len() <= OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
    Ok(output)
}

// 由原文移除陣列邊界和字串外的空白，保留數字、跳脫字元及重複鍵。
pub(crate) const SET_MODES: [&str; 4] = ["union", "intersection", "difference", "symmetric-difference"];

pub(crate) fn array_set(left: &str, right: &str, mode: &str) -> Result<String> {
    use std::collections::HashSet;
    ensure!(SET_MODES.contains(&mode), "不支援的陣列集合操作");
    ensure!(left.len() <= LIMIT && right.len() <= LIMIT, "每份陣列上限 1 MiB");
    let mut first = String::new();
    let mut second = String::new();
    append_document(left, "to-jsonl", &mut first, 0)?;
    append_document(right, "to-jsonl", &mut second, 0)?;

    // 使用與 unique 相同的鍵。先建立右側索引，再依左右輸入順序輸出首筆原文。
    let mut right_keys = HashSet::new();
    if mode != "union" {
        for item in second.lines() {
            right_keys.insert(sort::sorted(item, false)?);
        }
    }
    let mut seen = HashSet::new();
    let mut result = String::from("[");
    let mut emit = |item: &str| {
        if result.len() > 1 {
            result.push(',');
        }
        result.push_str(item);
    };
    for item in first.lines() {
        let key = sort::sorted(item, false)?;
        let include = match mode {
            "intersection" => right_keys.remove(&key),
            "union" => seen.insert(key),
            _ => {
                let common = right_keys.contains(&key);
                seen.insert(key) && !common
            }
        };
        if include {
            emit(item);
        }
    }
    if matches!(mode, "union" | "symmetric-difference") {
        for item in second.lines() {
            let key = sort::sorted(item, false)?;
            if seen.insert(key) {
                emit(item);
            }
        }
    }
    result.push(']');
    Ok(result)
}

pub(crate) fn zip_arrays(left: &str, right: &str) -> Result<String> {
    ensure!(left.len() <= LIMIT && right.len() <= LIMIT, "每份陣列上限 1 MiB");
    // 用原始值的精簡表示配對，避免轉為浮點數或覆寫同名鍵。
    let mut first = String::new();
    let mut second = String::new();
    append_with_limit(left, "to-jsonl", &mut first, 0, 127)?;
    append_with_limit(right, "to-jsonl", &mut second, 0, 127)?;
    let mut output = String::from("[");
    let mut values = second.lines();
    for item in first.lines() {
        let value = values.next().context("兩份陣列的項目數必須相同")?;
        if output.len() > 1 {
            output.push(',');
        }
        output.push('[');
        output.push_str(item);
        output.push(',');
        output.push_str(value);
        output.push(']');
        ensure!(output.len() < OUTPUT_LIMIT, "JSON 輸出超過 4 MiB");
    }
    ensure!(values.next().is_none(), "兩份陣列的項目數必須相同");
    output.push(']');
    Ok(output)
}

pub(crate) fn concat(left: &str, right: &str) -> Result<String> {
    let compact = |text: &str| -> Result<String> {
        ensure!(text.len() <= LIMIT, "每份陣列上限 1 MiB");
        let mut array = String::with_capacity(text.len());
        append_document(text, "compact", &mut array, 0)?;
        ensure!(array.starts_with('['), "請輸入 JSON 陣列");
        Ok(array)
    };
    let mut first = compact(left)?;
    let second = compact(right)?;
    if first == "[]" {
        return Ok(second);
    }
    if second != "[]" {
        first.pop();
        first.push(',');
        first.push_str(&second[1..]);
    }
    Ok(first)
}

pub(crate) const RANK_ORDERS: [&str; 4] = ["asc", "desc", "text-asc", "text-desc"];

pub(crate) fn rank(
    input: &str, from: &str, rows_pointer: &str, pointer: &str, order: &str, limit: &str, group_pointer: Option<&str>,
) -> Result<String> {
    ensure!(RANK_ORDERS.contains(&order), "請指定數字或文字的升降冪");
    ensure!(matches!(from, "array" | "jsonl"), "輸入格式須為 array 或 jsonl");
    let limit = limit.parse::<usize>().ok().filter(|n| (1..=4096).contains(n))
        .ok_or_else(|| anyhow::anyhow!("排名筆數須介於 1 到 4096"))?;
    let steps = json!([{"op":"rank", "from":from, "rows_pointer":rows_pointer,
        "pointer":pointer, "group_pointer":group_pointer, "limit":limit, "ascending":order.ends_with("asc"),
        "text":order.starts_with("text-")}]);
    crate::transform::Pipeline::parse(&steps.to_string())?.apply(input)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args, [flag] if flag=="--help" || flag=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    let [mode, rest @ ..] = args else {
        bail!("{HELP}")
    };
    if let [left, right] = rest
        && (matches!(mode.as_str(), "patch" | "apply" | "merge" | "concat" | "zip") || SET_MODES.contains(&mode.as_str()))
    {
        ensure!(left != "-" || right != "-", "只能有一份 JSON 來自標準輸入");
        let text = read(Some(left), LIMIT)?;
        let changes = read(Some(right), if mode == "apply" { OUTPUT_LIMIT } else { LIMIT })?;
        let output = match mode.as_str() {
            "zip" => zip_arrays(&text, &changes)?,
            "concat" => concat(&text, &changes)?,
            "merge" => merge(&text, &changes)?,
            "apply" => apply(&text, &changes)?.0,
            "patch" => patch(&text, &changes)?.0,
            op => array_set(&text, &changes, op)?,
        };
        writeln!(std::io::stdout().lock(), "{output}")?;
        return Ok(());
    }
    if mode=="page" {
        let [pointer, number, files @ ..] = rest else {bail!("{HELP}")};
        ensure!(files.len()<=1,"{HELP}");
        let input=read(files.first().map(String::as_str),LIMIT)?;
        writeln!(std::io::stdout().lock(),"{}",page(&input,pointer,number)?)?;
        return Ok(());
    }
    if matches!(mode.as_str(), "rank" | "rank-jsonl") {
        let [order, count, pointer, rest @ ..] = rest else { bail!("{HELP}") };
        let (mut rows, mut group, mut files) = (None, None, rest);
        while let [flag, tail @ ..] = files {
            let slot = match flag.as_str() {
                "--rows" => &mut rows,
                "--group" => &mut group,
                _ => break,
            };
            let [path, remaining @ ..] = tail else { bail!("{HELP}") };
            ensure!(slot.replace(path.as_str()).is_none(), "{HELP}");
            files = remaining;
        }
        ensure!(files.len() <= 1, "{HELP}");
        let input = read(files.first().map(String::as_str), 256 * 1024)?;
        let from = if mode == "rank" { "array" } else { "jsonl" };
        println!("{}", rank(&input, from, rows.unwrap_or(""), pointer, order, count, group)?);
        return Ok(());
    }
    let (pointer, rest) = match (mode.as_str(), rest) {
        ("select" | "keys" | "find-key", [pointer, tail @ ..]) if tail.len() <= 1 => (Some(pointer), tail),
        (mode, tail) if MODES.contains(&mode) && tail.len() <= 1 => (None, tail),
        _ => bail!("{HELP}"),
    };
    fn read(path: Option<&str>, limit: usize) -> Result<String> {
        let reader: Box<dyn Read> = match path {
            None | Some("-") => Box::new(std::io::stdin().lock()),
            Some(path) => Box::new(std::fs::File::open(path)?),
        };
        let mut text = String::new();
        reader.take(limit as u64 + 1).read_to_string(&mut text)?;
        Ok(text)
    }
    let text = read(rest.first().map(String::as_str), LIMIT)?;
    let output = match pointer {
        Some(key) if mode == "find-key" => find_key(&text, key)?,
        Some(path) if mode == "keys" => keys(&text, path)?,
        Some(path) => select(&text, path)?,
        None => transform(&text, mode)?,
    };
    if !matches!(mode.as_str(), "to-jsonl" | "unique-jsonl" | "reverse-jsonl") || !output.is_empty() {
        writeln!(
            std::io::stdout().lock(),
            "{}",
            if validation(mode) { "true" } else { &output }
        )?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn recursive_key_search_keeps_original_values() -> Result<()> {
        let text = r#"{"a/b":[{"~": {"~":1e9999},"\u007e":9007199254740993}],"":"x","A":0}"#;
        assert_eq!(find_key(text, "~")?, r#"[
{"pointer":"/a~1b/0/~0","value":{"~":1e9999}},
{"pointer":"/a~1b/0/~0/~0","value":1e9999},
{"pointer":"/a~1b/0/~0","value":9007199254740993}
]"#);
        assert_eq!(find_key(text, "")?, "[\n{\"pointer\":\"/\",\"value\":\"x\"}\n]");
        assert_eq!(find_key(text, "a")?, "[]");
        assert_eq!(find_key(text, "0")?, "[]");
        assert!(find_key(r#"{"k":3}!"#, "k").is_err());
        let huge = format!("{}\"{}\"{}", r#"{"k":"#.repeat(8), "a".repeat(600000), "}".repeat(8));
        assert!(find_key(&huge, "k").unwrap_err().to_string().contains("4 MiB"));
        Ok(())
    }

    #[test]
    fn flattened_pointers_select_the_original_values() -> Result<()> {
        let mut doc = serde_json::Map::new();
        for key in ["", "~", "/", "~0", "~1", "\"", "\\", "\n", "\t", "🐚", "台北",
                    "__proto__", "0", "null", "x/y~", "foo.bar"] {
            doc.insert(key.into(), json!([null, true, false, {}, [], 9007199254740993u64, {"toString":key}]));
        }
        let input = serde_json::to_string(&doc)?;
        let rows: Vec<serde_json::Value> = serde_json::from_str(&transform(&input, "flatten")?)?;
        let mut paths = std::collections::HashSet::new();
        for row in &rows {
            let pointer = row["pointer"].as_str().unwrap();
            assert!(paths.insert(pointer));
            let selected = select(&input, pointer)?;
            assert_eq!(serde_json::from_str::<serde_json::Value>(&selected)?, row["value"]);
        }
        assert_eq!(paths.len(), doc.len() * 7);
        Ok(())
    }

    #[test]
    fn jsonl_reports_keep_physical_lines_and_separate_records() -> Result<()> {
        let log = "\r\n{\"💡\":1,\"💡\":2}\r\n \t\n{\"💡\":3}\n";
        let duplicates = transform(log, "duplicates-jsonl")?;
        assert_eq!(serde_json::from_str::<serde_json::Value>(&duplicates)?, json!([
            {"pointer":"/💡","first_line":2,"first_column":2,"line":2,"column":8}
        ]));
        let flat = transform("\n{\"a/b\":[1e999,{}]}\n\n-0.0", "flatten-jsonl")?;
        assert_eq!(flat, r#"[
{"line":2,"pointer":"/a~1b/0","value":1e999},
{"line":2,"pointer":"/a~1b/1","value":{}},
{"line":4,"pointer":"","value":-0.0}
]"#);
        for mode in ["flatten-jsonl", "duplicates-jsonl"] {
            assert_eq!(transform("  \r\n\t", mode)?, "[]");
            assert!(transform("1\n\n[1,]", mode).unwrap_err().to_string().contains("第 3 行"));
            let large = "{\"a\":0,\"a\":1}\n".repeat(60_000);
            assert!(transform(&large, mode).unwrap_err().to_string().contains("4 MiB"));
        }
        Ok(())
    }

    #[test]
    fn line_summary_counts_records_without_an_outer_array() -> Result<()> {
        let stats = |text: &str| -> Result<serde_json::Value> {
            Ok(serde_json::from_str(&transform(text, "summary-jsonl")?)?)
        };
        let input = "\r\n{\"id\":1,\"id\":[false,null]}\r\n \t\n\"private\"\n1e999";
        assert_eq!(stats(input)?, json!({
            "arrays":1,"booleans":1,"keys":2,"max_depth":2,"nulls":1,
            "numbers":2,"objects":1,"records":3,"strings":1,"values":7
        }));
        assert_eq!(stats(" \n\t\r\n")?["records"], 0);
        assert_eq!(stats("0\ntrue")?["max_depth"], 0);
        assert_eq!(stats(&"0\n".repeat(LIMIT / 2))?["records"], LIMIT / 2);
        assert!(transform("0\n\n[1,]", "summary-jsonl").unwrap_err().to_string().contains("第 3 行"));
        let deep = format!("{}{}", "[".repeat(128), "]".repeat(128));
        assert_eq!(stats(&deep)?["max_depth"], 128);
        Ok(())
    }

    #[test]
    fn summary_counts_source_values_without_disclosing_content() -> Result<()> {
        let stats = |s: &str| -> Result<serde_json::Value> {
            Ok(serde_json::from_str(&transform(s, "summary")?)?)
        };
        let input = r#"{"secret":"\":,{}[]","secret":[true,false,null,-1.5e+22,{},[]]}"#;
        assert_eq!(stats(input)?, json!({
            "arrays":2,"booleans":2,"keys":2,"max_depth":3,"nulls":1,
            "numbers":1,"objects":2,"strings":1,"values":9
        }));
        assert_eq!(stats(" -0.0 ")?["max_depth"], 0);
        assert_eq!(stats(" [ ] ")?["values"], 1);
        assert_eq!(stats(&format!("{}{}", "[".repeat(128), "]".repeat(128)))?["max_depth"], 128);
        assert!(stats(&format!("{}{}", "[".repeat(129), "]".repeat(129))).is_err());
        assert!(stats("[1,]").is_err());
        Ok(())
    }

    #[test]
    fn flatten_preserves_paths_tokens_and_output_limit() -> Result<()> {
        let input = r#"{"a/b":{"~":[1e9999,{},[ ],null]},"":true,"\u0061":1,"a":2}"#;
        assert_eq!(transform(input, "flatten")?, r#"[
{"pointer":"/a~1b/~0/0","value":1e9999},
{"pointer":"/a~1b/~0/1","value":{}},
{"pointer":"/a~1b/~0/2","value":[]},
{"pointer":"/a~1b/~0/3","value":null},
{"pointer":"/","value":true},
{"pointer":"/a","value":1},
{"pointer":"/a","value":2}
]"#);
        for raw in ["{ }", "[]", "true", "null", "-0.00", r#""\u0041""#] {
            assert_eq!(transform(raw, "flatten")?,
                format!("[\n{{\"pointer\":\"\",\"value\":{}}}\n]", raw.replace(' ', "")));
        }
        assert!(transform("[1,]", "flatten").is_err());
        let large = format!(r#"{{"{}":[{}0]}}"#, "遠".repeat(1500), "0,".repeat(1000));
        assert!(transform(&large, "flatten").unwrap_err().to_string().contains("4 MiB"));
        Ok(())
    }

    #[test]
    fn flat_arrays_keep_object_boundaries_and_tokens() -> Result<()> {
        let raw = r#"[ [],[1,[],[2]],null,{"x":[[3]],"x":-0},[[1e999]],"[,]"]"#;
        assert_eq!(transform(raw, "flat")?, r#"[1,[],[2],null,{"x":[[3]],"x":-0},[1e999],"[,]"]"#);
        assert_eq!(transform(raw, "flat-deep")?, r#"[1,2,null,{"x":[[3]],"x":-0},1e999,"[,]"]"#);
        for mode in ["flat", "flat-deep"] {
            assert_eq!(transform("[[],[]]", mode)?, "[]");
            assert!(transform("{}", mode).is_err());
            assert!(transform("[[1],]", mode).is_err());
            assert!(transform(&format!("{}0{}", "[".repeat(129), "]".repeat(129)), mode).is_err());
        }
        Ok(())
    }

    #[test]
    fn duplicate_keys_preserve_locations_and_scope() -> Result<()> {
        let input = "{\"😀\":0,\"a/b\":[{\"~\":1,\"~\":2}],\"😀\":3,\n \"😀\":4}";
        let rows: serde_json::Value = serde_json::from_str(&transform(input,"duplicates")?)?;
        assert_eq!(rows, json!([
            {"pointer":"/a~1b/0/~0","first_line":1,"first_column":16,"line":1,"column":22},
            {"pointer":"/😀","first_line":1,"first_column":2,"line":1,"column":30},
            {"pointer":"/😀","first_line":1,"first_column":2,"line":2,"column":2}
        ]));
        assert_eq!(transform(r#"[{"x":1},{"x":1}]"#,"duplicates")?, "[]");
        assert!(transform(r#"{"a":1,"a":2,}"#,"duplicates").is_err());
        let large = format!(r#"{{"{}":{{{}"a":2}}}}"#, "x".repeat(4096), "\"a\":1,".repeat(1100));
        assert!(transform(&large,"duplicates").unwrap_err().to_string().contains("4 MiB"));
        Ok(())
    }
    #[test]
    fn json_tools_install_once_without_document_privileges() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let source = std::path::Path::new(".");
        let mut store = crate::store::Store::open(dir.path())?;
        store.seed(source)?;
        let package = &store.desktop.apps[ID];
        assert!(package.installed);
        assert!(!crate::workbench_apps::trusted(package));
        store.update(|desktop| {
            let previous = &mut desktop.apps.get_mut(ID).unwrap().manifest;
            previous.revision = 8;
            previous.view = None;
            desktop.install(ID, false)
        })?;
        drop(store);
        let mut store = crate::store::Store::open(dir.path())?;
        store.seed(source)?;
        assert!(!store.desktop.apps[ID].installed);
        assert!(store.desktop.apps[ID].manifest == manifest()?);
        Ok(())
    }

    #[test]
    fn json_lines_preserve_tokens_and_physical_lines() -> Result<()> {
        let array = r#"[{"x":1e9999,"x":9007199254740993},"a,]\n[",[1,2],null,true]"#;
        let lines = transform(array, "to-jsonl")?;
        assert_eq!(lines.lines().count(), 5);
        assert_eq!(
            transform(&lines.replace('\n', "\r\n \t\n"), "from-jsonl")?,
            array
        );
        assert_eq!(transform(" \r\n\t", "from-jsonl")?, "[]");
        assert_eq!(transform(" [] ", "to-jsonl")?, "");
        assert!(transform("{}", "to-jsonl").is_err());
        for mode in ["from-jsonl", "validate-jsonl"] {
            let err = transform("true\r\n\t\nnull\n[1,]", mode).unwrap_err();
            assert!(err.to_string().contains("第 4 行"));
        }
        let deep = format!("{}{}", "[".repeat(128), "]".repeat(128));
        assert!(transform(&deep, "validate-jsonl").is_ok());
        assert!(transform(&deep, "from-jsonl").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_keys_keep_order_and_duplicates() -> Result<()> {
        let doc = r#"{"9":1e9999,"0":null,"":{},"a/b":[[],true],"9":2,"\u0039":3}"#;
        assert_eq!(keys(doc, "")?, r#"["9","0","","a/b","9","9"]"#);
        assert_eq!(keys(doc, "/a~1b")?, "[0,1]");
        assert_eq!(keys(doc, "/a~1b/0")?, "[]");
        assert_eq!(keys(doc, "/")?, "[]");
        for path in ["/9", "/0", "/a~1b/1", "/a~1b/01", "/missing"] {
            assert!(keys(doc, path).is_err());
        }
        assert!(keys("[{}] false", "/0").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_pointer_keeps_json_values() -> Result<()> {
        let text = r#" {"a/b":{"~":[1.00e+99, "a\u002fb", null]},"":true,"b":1,"b":2} "#;
        assert_eq!(select(text, "")?, text.trim());
        assert_eq!(select(text, "/")?, "true");
        assert_eq!(select(text, "/a~1b/~0/0")?, "1.00e+99");
        assert_eq!(select(text, "/a~1b/~0/1")?, r#""a\u002fb""#);
        assert_eq!(select(text, "/a~1b/~0/2")?, "null");
        for bad in ["/b", "/a~1b/~0/01", "/a~1b/~0/3", "/~2", "a", "/missing"] {
            assert!(select(text, bad).is_err(), "{bad}");
        }
        assert!(select(r#"{"a":1,"\u0061":2}"#, "/a").is_err());
        assert!(select(r#"{"a":1} x"#, "/a").is_err());
        Ok(())
    }

    #[test]
    fn json_tools_stable_key_sort() -> Result<()> {
        let input = r#"{"z":[{"b":1e9999,"a":-0},null,{}],"a":9007199254740993,"\u0061":1.00,"":0,"😀":2}"#;
        let sorted = transform(input, "sort")?;
        assert_eq!(
            transform(&sorted, "compact")?,
            r#"{"a":9007199254740993,"\u0061":1.00,"z":[{"a":-0,"b":1e9999},null,{}],"😀":2,"":0}"#
        );
        assert_eq!(transform(&sorted, "sort")?, sorted);
        assert_eq!(transform("true", "sort")?, "true");
        assert!(transform("[1,]", "sort").is_err());
        for depth in [128, 129] {
            let text = format!("{}0{}", r#"{"x":"#.repeat(depth), "}".repeat(depth));
            assert_eq!(transform(&text, "sort").is_ok(), depth == 128);
        }
        Ok(())
    }

    #[test]
    fn json_tools_preserve_tokens() -> Result<()> {
        let raw = r#"{"a":9007199254740993,"a":[1.00e+30,{},[],"中文\\\",:[]"]}"#;
        let formatted = transform(raw, "pretty")?;
        assert!(formatted.contains("\n  \"a\": [\n    1.00e+30,\n    {},\n    [],"));
        assert_eq!(transform(&formatted, "compact")?, raw);
        assert_eq!(transform(&formatted, "pretty")?, formatted);
        assert_eq!(transform(" 1e9999 ", "compact")?, "1e9999");
        for invalid in ["", "1 2", "[1,]", "{", "true false", "[01]", "/*x*/1"] {
            assert!(transform(invalid, "validate").is_err(), "{invalid}");
        }
        assert!(
            transform(
                &format!("{}{}", "[".repeat(129), "]".repeat(129)),
                "validate"
            )
            .is_err()
        );
        assert!(transform(&" ".repeat(LIMIT + 1), "compact").is_err());
        assert!(
            transform(
                &format!(
                    "{}{}0{}",
                    "[".repeat(128),
                    "0,".repeat(17000),
                    "]".repeat(128)
                ),
                "pretty"
            )
            .is_err()
        );
        assert_eq!(manifest()?.id, ID);
        Ok(())
    }
}
