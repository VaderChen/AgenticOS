//! 僅允許無副作用的資料轉換。額外的工具結果須由呼叫端在執行前解析，不解譯為命令。
mod coalesce;
mod collect;
mod filter;
mod group;
mod rank;
mod slice;
mod validate;
pub(crate) mod text_lines;
use crate::{store::Observation, tool_outcome::ToolOutcome, tool_result::validate_pointer};
use anyhow::{Context, Result, bail, ensure};
use serde::{
    Deserialize, Deserializer,
    de::{MapAccess, SeqAccess, Visitor},
};
use serde_json::{Value, json, value::RawValue};
use sha2::{Digest, Sha256};
use std::{
    borrow::Cow,
    fmt,
    io::{Read, Write},
};

const LIMIT: usize = 256 * 1024;
const HELP: &str = r#"agenticos --transform '步驟 JSON 陣列' [檔案|-]
agenticos --transform --check '步驟 JSON 陣列'
--check 只檢查設定並回傳 JSON，不讀輸入、不執行轉換。
依序執行 1 到 8 步本機文字轉換。預設讀取標準輸入，輸入和各步結果最多 256 KiB。
slice 指定 limit 筆數，offset 從 0 起算，負數從尾端算。from 選 array（預設，可加 pointer）、jsonl、lines 或 text（Unicode 碼點）。前兩者輸出 JSON 陣列。
pluck 以 pointer 從每筆取出單一值為 JSON 陣列，可選 from（array 或 jsonl）與 rows_pointer。lines=true 改為每行一個純量，拒絕內含換行的字串。
dedup 用 fields（各含 name 與 pointer）依純量欄位組合去重，keep 選 first（預設）或 last，依保留列的原順序輸出完整紀錄，支援 from 與 rows_pointer。
group_count 用 fields（各含 name 與 pointer）依純量欄位組合計數，輸出欄位與 count，stats_pointer 指定數值路徑，另回傳 stats（count、non_numeric、min、max、mean，非數值不轉型，缺欄報錯），distinct_pointer 指定組內純量路徑，另回傳 distinct_count（null 算一種），include_rows 為 true 時另以 rows 陣列保留每組完整原列，支援 from 與 rows_pointer。
rank 依 pointer 取數值最高的 limit 筆（1 至 4096），選填 group_pointer 按純量分組各取 limit 筆，依組別首次出現順序平鋪，合計最多 4096 筆，ascending 為 true 改取最低，text 為 true 按文字排序。同分保留原順序，支援 from 與 rows_pointer。
filter 以 pointer 指定每列欄位，value 一律填字串。test 選文字 eq、ne、contains、starts_with、ends_with 或十進位 num_eq、num_ne、gt、gte、lt、lte。支援 from（array 或 jsonl）與 rows_pointer，缺欄失敗。
project 從 JSON 陣列逐筆取欄，輸出物件陣列。from 可選 array（預設）或 jsonl，fields 指定 1 到 16 個不重名的欄位，各含 name 和相對每筆的 JSON Pointer。
rows_pointer 可指定陣列的 JSON Pointer，例如 /data/items。JSONL 逐行展開陣列並依序合併。
例  agenticos --transform '[{"op":"project","fields":[{"name":"名稱","pointer":"/user/name"}]}]' rows.json
lines 以 start、end 指定含首尾的行號（從 1 開始），contains 搜尋單行字面文字，before、after 各最多 100 行，ignore_case 忽略大小寫，numbered 加上行號。
text_diff 輸出 patch 時可用 patch_path 指定 Git 專案相對路徑，只寫入標頭。
text_diff 的 hunks 也可用 changed:文字、added:文字、removed:文字 比對增刪行、新增行或刪除行，區分大小寫，命中時選取整個區塊，不搜尋前後文。old:2-5,8 依原文刪除行號、new:3-6 依新版新增行號選取完整區塊，從 1 起算。kind:insert、kind:delete、kind:replace 分別選取含純插入、純刪除、替換的區塊。連續變更中同時有增刪行即為替換。前置 ! 可排除命中區塊。text_diff 以 right 指定新版，ignore_case 為 true 時忽略大小寫，context 預設 3，whitespace 可選 exact、leading、trailing、edges、tabs2、tabs4、tabs8、collapse 或 all（leading 忽略行首空白，tabs2/4/8 以定位點欄數比較縮排），可用 hunks 字串選取區塊（1-3,6）或排除區塊（!2-4），output 預設 patch 輸出統一格式差異，added 只取新增行，removed 只取刪除行，merged 輸出套用所選區塊後的全文，ranges 以 JSONL 列出連續變更位置與兩側行數。segments 逐段列出原文與新版欄位（JSONL）。spans 以 JSONL 列出變更範圍，等行數替換逐行附 column（從 1 開始）、old_chars、new_chars（Unicode 碼點數，不含行末 LF）和 old_lf、new_lf。其他區段只列行號與行數。text_patch 以 patch 指定差異，輸出新版。加上 reverse=true 則由新版還原原文。
table_join 以 from、to、lookup_format、join 物件和 lookup 對照表合併。
regex_values 和 regex_unique 以 pattern、group 字串擷取群組值陣列，後者依首次出現順序去重。regex_frequency 用 pattern、group 字串（0、群組編號或名稱）統計出現次數，回傳 value、count 陣列。regex_csv 以 pattern 依群組順序擷取含欄名的 CSV。regex_records 以 pattern 擷取所有捕獲群組為 JSON 物件陣列。regex_split 切分為 JSON 字串陣列，regex_format 用 pattern 和 template 擷取符合內容並以換行串接，regex_replace 以 replacement 取代，可加 only 字串指定全文比對筆次（從 1 起算，例如 2,4-6）。regex_lines 逐行篩選文字，lines 必填 keep 或 exclude，keep 可加 context（前後各 0 至 20 行），before_context 和 after_context 分別覆寫前文與後文行數（各 0 至 20）。兩種篩行皆可用 line_numbers=true 加上原文行號，選取行用冒號，前後文用連字號。四者皆需 pattern，可選 flags（imsl，l 以純文字搜尋和取代）。
json_find_key 以 key 指定完整鍵名，遞迴列出所有相符的路徑與原值。
coalesce 依 pointers（1 至 16 個 JSON Pointer）選首個存在且非 null 的值，保留 JSON 型別。skip_empty=true 也跳過空字串、空陣列和空物件。全缺時預設失敗，可用 default_json 字串指定 JSON 預設值。省略 from 處理整份輸入，指定 array 或 jsonl 則逐列選值，可用 rows_pointer。
collect 的 items 指定 1 至 16 項，各用 pointer 取值，依序組成陣列。每項都加不同的 name 則組成物件。從 JSON 字串內再取值可加 json_pointer。collect 的 items 及 project、group_count、dedup 的 fields 每欄可改用 pointers 陣列依序取首個非 null 值，支援 skip_empty 和 default_json，不能與 pointer 混用。
例 [{"op":"collect","items":[{"pointer":"/stdout","json_pointer":"/rows/0"},{"pointer":"/backup"}]}]
json_set 用 mode 選 union、intersection、difference 或 symmetric-difference，pointer 和 right 用法同 json_concat。
json_zip 依位置配對兩份等長陣列，pointer 和 right 用法同 json_concat。
json_concat 依序串接兩份陣列，保留重複項目。例 [{"op":"json_concat","pointer":"/first","right":{"pointer":"/second"}}]
json_patch 以 right 指定目標並產生 JSON Patch，json_apply 套用操作清單，json_merge 合併部分設定，後兩者以 patch 指定變更。
以上雙輸入步驟可用 pointer 選主資料，right、patch、lookup 可傳字串或 {"pointer":"/欄位"}，兩側均從本步輸入取值。
例  agenticos --transform '[{"op":"text_diff","pointer":"/old","right":{"pointer":"/new"}}]' pair.json
text_lines 逐行整理，mode 可用 asc、desc（自然排序）、unique、duplicates（保序去重、只取重複）、reverse、trim、nonblank。
table_mask 用 policy 物件設定欄位遮蔽，例如 {"op":"table_mask","policy":{"format":"csv","columns":[{"name":"姓名","action":"alias"}]}}。
table_query 以 from、to 與 query 物件查詢，可用 {"header":true,"unpivot":[2,3]} 將指定欄轉列，詳見 --table --help。
table 以 from 和 to 指定 csv、tsv、json、records（JSON 物件陣列）、jsonl（每行一個 JSON 物件），action 可用 convert、transpose、unique、fill_down、fill_up、fill_right、fill_left、trim（首尾空白）、drop_blank_rows（全空列）、drop_blank_columns（全空欄）、clean（三項整理）。uppercase、lowercase 轉換每格大小寫，compact 去除首尾空白並把連續空白（含換行）合為單一空格，包含欄名。halfwidth 將英數轉半形，fullwidth 將英數轉全形。填滿保留首列欄名。
支援 select（pointer）、codec（from、to，含 xml-text、codepoints、unicode-escape、utf16le-hex、utf16be-hex、binary、octal、json-bytes、hex-array、hex-escape、hexdump、base58、ascii85、base85、z85、mime-subject 和 quoted-printable）、json（mode 為 compact、pretty、from-jsonc、sort、flat、flat-deep、number-range、percentiles、infer-schema、infer-schema-jsonl、sort-asc、sort-desc、argsort-asc、argsort-desc、transpose、to-matrix、from-matrix、to-columns、from-columns、entries、from-entries、strip-nulls、strip-nulls-jsonl、camel-keys、snake-keys、camel-keys-jsonl、snake-keys-jsonl、pascal-keys、kebab-keys、constant-keys、pascal-keys-jsonl、kebab-keys-jsonl、constant-keys-jsonl、reverse、reverse-jsonl、unique、unique-jsonl、frequency、frequency-jsonl、duplicates、flatten、summary、profile、profile-jsonl、validate、validate-jsonl、summary-jsonl、duplicates-jsonl、flatten-jsonl、from-jsonl、to-jsonl）、sha256。
例  agenticos --transform '[{"op":"select","pointer":"/stdout"},{"op":"sha256"}]' result.json"#;

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Step {
    Coalesce(coalesce::Choice),
    Collect { items: Vec<collect::Item> },
    Select {
        pointer: String,
    },
    Lines(Lines),
    TextLines { mode: String },
    Slice(slice::Slice),
    Rank {
        group_pointer: Option<String>,
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        pointer: String,
        limit: usize,
        #[serde(default)]
        ascending: bool,
        #[serde(default)]
        text: bool,
    },
    Filter {
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        pointer: String,
        test: filter::Test,
        value: String,
    },
    Pluck {
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        pointer: String,
        #[serde(default)]
        lines: bool,
    },
    Dedup {
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        fields: Vec<Field>,
        #[serde(default)]
        keep: group::Keep,
    },
    GroupCount {
        distinct_pointer: Option<String>,
        stats_pointer: Option<String>,
        #[serde(default)]
        include_rows: bool,
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        fields: Vec<Field>,
    },
    Project {
        #[serde(default)]
        from: RowSource,
        #[serde(default)]
        rows_pointer: String,
        fields: Vec<Field>,
    },
    TextDiff {
        patch_path: Option<String>,
        output: Option<String>,
        hunks: Option<String>,
        whitespace: Option<String>,
        #[serde(default)]
        ignore_case: bool,
        pointer: Option<String>,
        right: Operand,
        context: Option<usize>,
    },
    TextPatch {
        #[serde(default)]
        reverse: bool,
        pointer: Option<String>,
        patch: Operand,
    },
    JsonSet {
        pointer: Option<String>,
        right: Operand,
        mode: String,
    },
    JsonZip {
        pointer: Option<String>,
        right: Operand,
    },
    JsonConcat {
        pointer: Option<String>,
        right: Operand,
    },
    JsonPatch {
        pointer: Option<String>,
        right: Operand,
    },
    JsonApply {
        pointer: Option<String>,
        patch: Operand,
    },
    JsonMerge {
        pointer: Option<String>,
        patch: Operand,
    },
    TableJoin {
        pointer: Option<String>,
        from: String,
        to: String,
        lookup_format: String,
        lookup: Operand,
        join: crate::data::table_tools::Join,
    },
    TableMask { policy: crate::data::table_mask::Policy },
    TableQuery {
        from: String,
        to: String,
        query: crate::data::table_tools::Query,
    },
    Table {
        from: String,
        to: String,
        action: String,
    },
    Codec {
        from: String,
        to: String,
    },
    #[serde(skip)]
    PreparedRegex(Box<crate::data::regex_lab::Prepared>),
    RegexValues {
        pattern: String,
        #[serde(default)]
        flags: String,
        group: String,
    },
    RegexUnique {
        pattern: String,
        #[serde(default)]
        flags: String,
        group: String,
    },
    RegexFrequency {
        pattern: String,
        #[serde(default)]
        flags: String,
        group: String,
    },
    RegexCsv {
        pattern: String,
        #[serde(default)]
        flags: String,
    },
    RegexRecords {
        pattern: String,
        #[serde(default)]
        flags: String,
    },
    RegexLines {
        pattern: String,
        lines: crate::data::regex_lab::LineMode,
        #[serde(default)]
        flags: String,
        #[serde(default)]
        context: usize,
        before_context: Option<usize>,
        after_context: Option<usize>,
        #[serde(default)]
        line_numbers: bool,
    },
    RegexSplit {
        pattern: String,
        #[serde(default)]
        flags: String,
    },
    RegexFormat {
        pattern: String,
        template: String,
        #[serde(default)]
        flags: String,
    },
    RegexReplace {
        #[serde(default, deserialize_with = "crate::data::regex_lab::only_string")]
        only: Option<String>,
        pattern: String,
        replacement: String,
        #[serde(default)]
        flags: String,
    },
    JsonFindKey {
        key: String,
    },
    Json {
        mode: String,
    },
    Sha256 {},
}

#[derive(Deserialize, Default)]
#[serde(default, deny_unknown_fields)]
struct Lines {
    start: Option<usize>,
    end: Option<usize>,
    contains: Option<String>,
    ignore_case: bool,
    before: usize,
    after: usize,
    numbered: bool,
}

impl Lines {
    fn validate(&self) -> Result<()> {
        let start = self.start.unwrap_or(1);
        let end = self.end.unwrap_or(usize::MAX);
        ensure!(
            start > 0 && end >= start,
            InvalidSetting(if start == 0 { "start" } else { "end" }, "行號從 1 開始，結束行不可早於起始行".into())
        );
        ensure!(
            self.before <= 100 && self.after <= 100,
            InvalidSetting(if self.before > 100 { "before" } else { "after" }, "前後文各最多 100 行".into())
        );
        match &self.contains {
            Some(value) => {
                ensure!(
                    !value.is_empty() && !value.contains(['\r', '\n']),
                    InvalidSetting("contains", "請提供非空的單行搜尋文字".into())
                );
            }
            None => {
                ensure!(
                    !self.ignore_case && self.before == 0 && self.after == 0,
                    InvalidSetting("contains", "大小寫與前後文選項需要 contains".into())
                );
            }
        }
        Ok(())
    }

    fn extract(&self, input: &str) -> Result<String> {
        use std::collections::VecDeque;
        use std::fmt::Write as _;

        let start = self.start.unwrap_or(1);
        let end = self.end.unwrap_or(usize::MAX);
        let needle = self.contains.as_ref().map(|value| {
            if self.ignore_case { value.to_lowercase() } else { value.clone() }
        });
        let mut output = String::new();
        let mut emit = |number: usize, line: &str| -> Result<()> {
            if self.numbered {
                write!(output, "{number}\t")?;
            }
            ensure!(output.len() + line.len() <= LIMIT, "行擷取結果超過 256 KiB");
            output.push_str(line);
            Ok(())
        };
        // 只緩存尚未輸出的前文，連續命中時不會重複輸出同一行。
        let mut pending = VecDeque::with_capacity(self.before);
        let mut through = 0;
        for (index, line) in input
            .split_inclusive('\n')
            .take(end)
            .enumerate()
            .skip(start - 1)
        {
            let number = index + 1;
            let matched = match &needle {
                None => true,
                Some(value) if self.ignore_case => line.to_lowercase().contains(value),
                Some(value) => line.contains(value),
            };
            if matched {
                for (n, text) in pending.drain(..) {
                    emit(n, text)?;
                }
                through = number + self.after;
            }
            if number <= through {
                emit(number, line)?;
            } else if self.before > 0 {
                if pending.len() == self.before {
                    pending.pop_front();
                }
                pending.push_back((number, line));
            }
        }
        Ok(output)
    }
}

// 只保留命中的原始 JSON 片段，避免重排物件、合併重複鍵或改變大數值。
struct Lookup<'a>(&'a str);
impl<'de> Visitor<'de> for Lookup<'_> {
    type Value = Option<&'de RawValue>;
    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str("JSON 物件或陣列")
    }
    fn visit_map<M: MapAccess<'de>>(self, mut map: M) -> Result<Self::Value, M::Error> {
        use serde::de::Error;
        let mut found = None;
        while let Some(key) = map.next_key::<String>()? {
            let value = map.next_value::<&RawValue>()?;
            if key == self.0 && found.replace(value).is_some() {
                return Err(M::Error::custom("指定的 JSON 欄位重複，無法唯一判定"));
            }
        }
        Ok(found)
    }
    fn visit_seq<S: SeqAccess<'de>>(self, mut seq: S) -> Result<Self::Value, S::Error> {
        use serde::de::Error;
        let index = self
            .0
            .parse::<usize>()
            .ok()
            .filter(|i| i.to_string() == self.0)
            .ok_or_else(|| S::Error::custom("陣列索引必須是從 0 開始的十進位整數"))?;
        let mut found = None;
        let mut pos = 0;
        while let Some(value) = seq.next_element::<&RawValue>()? {
            if pos == index {
                found = Some(value)
            }
            pos += 1;
        }
        Ok(found)
    }
}
pub(crate) fn select_raw<'a>(input: &'a str, pointer: &str) -> Result<&'a str> {
    let path = pointer_path(pointer)?;
    lookup(serde_json::from_str(input)?, &path)
}

fn check_path(pointer: &str) -> Result<()> {
    validate_pointer(pointer)?;
    ensure!(pointer.matches('/').count() <= 32, "JSON 路徑最多 32 層");
    Ok(())
}

fn pointer_path(pointer: &str) -> Result<Vec<String>> {
    check_path(pointer)?;
    Ok(pointer
        .split('/')
        .skip(1)
        .map(|token| token.replace("~1", "/").replace("~0", "~"))
        .collect())
}

fn lookup<'a>(row: &'a RawValue, path: &[String]) -> Result<&'a str> {
    lookup_optional(row, path, false)?.context("找不到指定的 JSON 欄位")
}

// 僅備選路徑允許缺值，格式錯誤與重複鍵仍向上傳遞。
fn lookup_optional<'a>(row: &'a RawValue, path: &[String], optional: bool) -> Result<Option<&'a str>> {
    let mut current = row.get();
    for key in path {
        if optional && current == "null" {
            return Ok(None);
        }
        ensure!(current.starts_with(['{', '[']), "JSON 路徑經過非容器值");
        let Some(value) = serde_json::Deserializer::from_str(current).deserialize_any(Lookup(key))? else {
            if optional { return Ok(None); }
            if current.starts_with('[') { bail!("陣列索引超出範圍"); }
            bail!("找不到指定的 JSON 欄位");
        };
        current = value.get();
    }
    Ok(Some(current))
}

fn scalar<'a>(row: &'a RawValue, path: &[String]) -> Result<Cow<'a, str>> {
    let raw = lookup(row, path)?;
    let field: Cow<'_, str> = if raw.starts_with('"') {
        if raw.contains('\\') {
            serde_json::from_str::<String>(raw)?.into()
        } else {
            Cow::Borrowed(&raw[1..raw.len() - 1])
        }
    } else if raw.starts_with(['{', '[']) {
        bail!("欄位須為純量");
    } else {
        raw.into()
    };
    Ok(field)
}

#[derive(Deserialize, Default)]
#[serde(rename_all = "lowercase")]
enum RowSource {
    #[default]
    Array,
    Jsonl,
}

#[derive(Deserialize)]
struct Field {
    name: String,
    #[serde(flatten)]
    selector: coalesce::Selector,
}

// 欄名只編碼一次，逐筆借用原文，避免展開整份結果或改寫數字。
enum RowAction<'a> {
    Coalesce(coalesce::Choice),
    Rank(rank::Rank<'a>),
    Project(Vec<(String, coalesce::Selector)>),
    Dedup(group::Dedup<'a>),
    Group(group::Groups<'a>),
    Pluck { path: Vec<String>, lines: bool },
    Filter(filter::Predicate),
}

struct Rows<'a> {
    action: RowAction<'a>,
    out: String,
}

impl<'a> Rows<'a> {
    fn append(&mut self, row: &'a RawValue, index: usize) -> Result<()> {
        let separator = self.out.len() > 1;
        let fields = match &mut self.action {
            RowAction::Coalesce(choice) => {
                let raw = choice.pick(row).map_err(|e| anyhow::anyhow!("第 {index} 列，{e}"))?;
                ensure!(self.out.len() + usize::from(separator) + raw.len() < LIMIT, "取值結果超過 256 KiB");
                if separator { self.out.push(','); }
                self.out.push_str(raw);
                return Ok(());
            }
            RowAction::Dedup(rows) => return rows.push(row, index),
            RowAction::Group(groups) => return groups.push(row, index),
            RowAction::Rank(rank) => {
                return rank.push(row).map_err(|e| anyhow::anyhow!("第 {index} 列，{e}"));
            }
            RowAction::Filter(predicate) => {
                if predicate.matches(row).map_err(|e| anyhow::anyhow!("第 {index} 列，{e}"))? {
                    ensure!(self.out.len() + usize::from(separator) + row.get().len() < LIMIT,
                        "篩選結果超過 256 KiB");
                    if separator { self.out.push(','); }
                    self.out.push_str(row.get());
                }
                return Ok(());
            }
            RowAction::Pluck { path, lines } => {
                let raw = lookup(row, path).map_err(|e| anyhow::anyhow!("第 {index} 列，{e}"))?;
                if *lines {
                    ensure!(!raw.starts_with(['{', '[']), "第 {index} 列須為純量");
                    let value: Cow<'_, str> = if raw.starts_with('"') {
                        Cow::Owned(serde_json::from_str(raw)?)
                    } else {
                        Cow::Borrowed(raw)
                    };
                    ensure!(!value.contains(['\r', '\n']), "第 {index} 列含換行");
                    ensure!(self.out.len() + value.len() < LIMIT, "清單超過 256 KiB");
                    self.out.push_str(&value);
                    self.out.push('\n');
                } else {
                    ensure!(self.out.len() + usize::from(separator) + raw.len() < LIMIT,
                        "取值結果超過 256 KiB");
                    if separator { self.out.push(','); }
                    self.out.push_str(raw);
                }
                return Ok(());
            }
            RowAction::Project(fields) => fields,
        };
        if separator {
            self.out.push(',');
        }
        self.out.push('{');
        for (i, (name, path)) in fields.iter().enumerate() {
            let value = path.pick(row)
                .map_err(|e| anyhow::anyhow!("第 {index} 列第 {} 欄，{e}", i + 1))?;
            ensure!(
                self.out.len() + name.len() + value.len() + 3 + usize::from(i > 0) <= LIMIT,
                "擷取結果超過 256 KiB"
            );
            if i > 0 {
                self.out.push(',');
            }
            self.out.push_str(name);
            self.out.push(':');
            self.out.push_str(value);
        }
        self.out.push('}');
        Ok(())
    }

    fn append_array(&mut self, array: &'a str) -> Result<()> {
        let mut decoder = serde_json::Deserializer::from_str(array);
        decoder.deserialize_seq(self)?;
        decoder.end()?;
        Ok(())
    }

    fn columns(fields: Vec<Field>) -> Result<Vec<(String, coalesce::Selector)>> {
        let mut columns = Vec::with_capacity(fields.len());
        for field in fields {
            let name = serde_json::to_string(&field.name)?;
            columns.push((name, field.selector));
        }
        Ok(columns)
    }

    fn scan(input: &'a str, from: RowSource, rows_pointer: &str, action: RowAction<'a>) -> Result<String> {
        let path = pointer_path(rows_pointer)?;
        let out = match &action {
            RowAction::Pluck { lines: true, .. } => String::new(),
            _ => String::from("["),
        };
        let mut plan = Self { action, out };
        match from {
            RowSource::Array => {
                let array = if path.is_empty() {
                    input
                } else {
                    lookup(serde_json::from_str(input)?, &path)?
                };
                plan.append_array(array)?;
            }
            RowSource::Jsonl => {
                for (i, line) in input.lines().enumerate() {
                    if line.trim_matches([' ', '\t', '\r']).is_empty() {
                        continue;
                    }
                    let row = serde_json::from_str(line)
                        .map_err(|_| anyhow::anyhow!("第 {} 列 JSON 格式錯誤", i + 1))?;
                    if path.is_empty() {
                        plan.append(row, i + 1)?;
                    } else {
                        lookup(row, &path)
                            .and_then(|array| plan.append_array(array))
                            .map_err(|e| anyhow::anyhow!("JSONL 第 {} 行，{e}", i + 1))?;
                    }
                }
            }
        }
        match plan.action {
            RowAction::Pluck { lines: true, .. } => return Ok(plan.out),
            RowAction::Rank(rank) => rank.write(&mut plan.out),
            RowAction::Dedup(rows) => rows.write(&mut plan.out)?,
            RowAction::Group(groups) => groups.write(&mut plan.out)?,
            _ => {}
        }
        plan.out.push(']');
        Ok(plan.out)
    }
}

impl<'de> Visitor<'de> for &mut Rows<'de> {
    type Value = ();
    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str("JSON 陣列")
    }
    fn visit_seq<S: SeqAccess<'de>>(self, mut seq: S) -> Result<(), S::Error> {
        let mut n = 0;
        while let Some(row) = seq.next_element::<&RawValue>()? {
            n += 1;
            self.append(row, n).map_err(serde::de::Error::custom)?;
        }
        Ok(())
    }
}

fn select(input: &str, pointer: &str) -> Result<String> {
    let current = select_raw(input, pointer)?;
    if current.starts_with('"') {
        Ok(serde_json::from_str(current)?)
    } else {
        Ok(current.to_owned())
    }
}
#[derive(Deserialize)]
#[serde(untagged, deny_unknown_fields)]
enum Operand {
    Literal(String),
    Field {
        pointer: String,
        call_id: Option<String>,
    },
}

impl Operand {
    fn read(self, input: &str) -> Result<String> {
        match self {
            Self::Literal(value) => Ok(value),
            Self::Field { pointer, call_id: None } => select(input, &pointer),
            Self::Field { .. } => bail!("未解析的工具結果"),
        }
    }
}

fn primary<'a>(input: &'a str, pointer: Option<String>) -> Result<Cow<'a, str>> {
    match pointer {
        Some(path) => Ok(Cow::Owned(select(input, &path)?)),
        None => Ok(Cow::Borrowed(input)),
    }
}

fn result_text(mut result: Value) -> Result<String> {
    match result["text"].take() {
        Value::String(text) => Ok(text),
        _ => bail!("缺少文字結果"),
    }
}

// 預檢只公開程式指定的欄名，詳細訊息仍供命令列顯示。
#[derive(Debug)]
pub(crate) struct InvalidSetting(pub(crate) &'static str, pub(crate) String);

impl fmt::Display for InvalidSetting {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.1)
    }
}

impl std::error::Error for InvalidSetting {}

pub(crate) fn setting<T>(field: &'static str, result: Result<T>) -> Result<T> {
    result.map_err(|err| InvalidSetting(field, err.to_string()).into())
}

impl Step {
    fn prepare(self) -> Result<Self> {
        use crate::data::regex_lab::{Transform, prepare};
        use Step::*;
        let (pattern, flags, mode) = match self {
            RegexValues { pattern, flags, group } => (pattern, flags, Transform::Values(group, false)),
            RegexUnique { pattern, flags, group } => (pattern, flags, Transform::Values(group, true)),
            RegexFrequency { pattern, flags, group } => (pattern, flags, Transform::Frequency(group)),
            RegexCsv { pattern, flags } => (pattern, flags, Transform::Csv),
            RegexRecords { pattern, flags } => (pattern, flags, Transform::Records),
            RegexSplit { pattern, flags } => (pattern, flags, Transform::Split),
            RegexFormat { pattern, flags, template } => (pattern, flags, Transform::Format(template)),
            RegexReplace { pattern, flags, replacement, only } => (pattern, flags, Transform::Replace(replacement, only)),
            RegexLines { pattern, flags, lines, context, before_context, after_context, line_numbers } => (
                pattern, flags, Transform::Lines(lines, context, before_context, after_context, line_numbers),
            ),
            other => {
                other.validate()?;
                return Ok(other);
            }
        };
        Ok(PreparedRegex(Box::new(prepare(pattern, flags, mode)?)))
    }
}

pub(crate) struct Pipeline(Vec<Step>);

impl Pipeline {
    pub(crate) const MAX_STEPS: usize = 8;
    pub(crate) const MAX_STEP_BYTES: usize = 4096;

    pub(crate) fn parse(steps: &str) -> Result<Self> {
        Self::parse_with(steps, |_| bail!("只有對話工具結果轉換可指定 call_id"))
    }

    fn parse_with<'a>(
        steps: &str,
        resolve: impl Fn(&str) -> Result<&'a Observation>,
    ) -> Result<Self> {
        ensure!(steps.len() <= Self::MAX_STEP_BYTES, "步驟說明超過 {} 位元組", Self::MAX_STEP_BYTES);
        let steps: Vec<Step> = serde_json::from_str(steps).context("步驟須為 JSON 陣列")?;
        ensure!((1..=Self::MAX_STEPS).contains(&steps.len()), "請提供 1 到 {} 個轉換步驟", Self::MAX_STEPS);
        let mut steps = steps.into_iter().enumerate().map(|(index, step)| {
            step.prepare().map_err(|e| {
                let message = format!("第 {} 步設定錯誤，{e}", index + 1);
                if let Some(setting) = e.downcast_ref::<InvalidSetting>() {
                    anyhow::Error::new(InvalidSetting(setting.0, message))
                } else {
                    anyhow::anyhow!(message)
                }
            })
        }).collect::<Result<Vec<_>>>()?;
        // 只解析步驟明列的參照。欄位內容永遠視為資料，不再解譯為步驟或參照。
        for (index, step) in steps.iter_mut().enumerate() {
            if let Step::Collect { items } = step {
                collect::prepare(items, &resolve)
                    .map_err(|e| anyhow::anyhow!("第 {} 步彙整失敗，{e}", index + 1))?;
                continue;
            }
            let (pointer, operand) = match step {
                Step::JsonSet { pointer, right, .. }
                | Step::JsonZip { pointer, right }
                | Step::JsonConcat { pointer, right }
                | Step::TextDiff { pointer, right, .. }
                | Step::JsonPatch { pointer, right } => (pointer, right),
                Step::TextPatch { pointer, patch, .. }
                | Step::JsonApply { pointer, patch }
                | Step::JsonMerge { pointer, patch } => (pointer, patch),
                Step::TableJoin { pointer, lookup, .. } => (pointer, lookup),
                _ => continue,
            };
            validate::operands(pointer.as_deref(), operand)
                .map_err(|e| anyhow::anyhow!("第 {} 步路徑錯誤，{e}", index + 1))?;
            if let Operand::Field { pointer, call_id: Some(id) } = operand {
                let value = resolve(id)
                    .and_then(verified_input)
                    .and_then(|input| select(input, pointer))
                    .map_err(|e| anyhow::anyhow!("第 {} 步無法讀取第二份資料，{e}", index + 1))?;
                *operand = Operand::Literal(value);
            }
        }
        Ok(Self(steps))
    }

    pub(crate) fn len(&self) -> usize {
        self.0.len()
    }

    pub(crate) fn apply(self, input: &str) -> Result<String> {
        self.apply_observed(input, None, |_| Ok(()))
    }

    pub(crate) fn apply_observed(
        self,
        input: &str,
        stop: Option<&std::sync::atomic::AtomicBool>,
        mut completed: impl FnMut(usize) -> Result<()>,
    ) -> Result<String> {
        ensure!(input.len() <= LIMIT, "輸入超過 256 KiB");
        let mut text = Cow::Borrowed(input);
        for (index, step) in self.0.into_iter().enumerate() {
            ensure!(!stop.is_some_and(|flag| flag.load(std::sync::atomic::Ordering::Acquire)), "轉換已取消");
            let result = (|| match step {
                Step::Coalesce(choice) => choice.apply(&text),
                Step::Collect { items } => collect::apply(items, &text),
                Step::TextDiff { pointer, right, context, hunks, whitespace, output, ignore_case, patch_path } => result_text(crate::data::text_diff::compare_selected(
                    &primary(&text, pointer)?, &right.read(&text)?, context.unwrap_or(3), hunks.as_deref(), whitespace.as_deref().unwrap_or("exact"), output.as_deref().unwrap_or("patch"), ignore_case, patch_path.as_deref(),
                )?),
                Step::TextPatch { pointer, patch, reverse } => result_text(crate::data::text_diff::apply(
                    &primary(&text, pointer)?, &patch.read(&text)?, reverse,
                )?),
                Step::JsonSet { pointer, right, mode } => crate::data::json_tools::array_set(
                    &primary(&text, pointer)?, &right.read(&text)?, &mode,
                ),
                Step::JsonZip { pointer, right } => crate::data::json_tools::zip_arrays(
                    &primary(&text, pointer)?, &right.read(&text)?,
                ),
                Step::JsonConcat { pointer, right } => crate::data::json_tools::concat(
                    &primary(&text, pointer)?, &right.read(&text)?,
                ),
                Step::JsonPatch { pointer, right } => crate::data::json_tools::patch(
                    &primary(&text, pointer)?, &right.read(&text)?,
                ).map(|(output, _)| output),
                Step::JsonApply { pointer, patch } => crate::data::json_tools::apply(
                    &primary(&text, pointer)?, &patch.read(&text)?,
                ).map(|(output, _)| output),
                Step::JsonMerge { pointer, patch } => crate::data::json_tools::merge(
                    &primary(&text, pointer)?, &patch.read(&text)?,
                ),
                Step::TableJoin { pointer, from, to, lookup_format, lookup, join } => {
                    crate::data::table_tools::join_with(
                        &primary(&text, pointer)?, &from, &to, &lookup.read(&text)?, &lookup_format, join,
                    ).map(|out| out.text)
                }
                Step::Select { pointer } => select(&text, &pointer),
                Step::Pluck { from, rows_pointer, pointer, lines } => {
                    let path = pointer_path(&pointer)?;
                    Rows::scan(&text, from, &rows_pointer, RowAction::Pluck { path, lines })
                }
                Step::Dedup { from, rows_pointer, fields, keep } => {
                    let rows = group::Dedup::new(Rows::columns(fields)?, keep);
                    Rows::scan(&text, from, &rows_pointer, RowAction::Dedup(rows))
                }
                Step::GroupCount { from, rows_pointer, fields, include_rows, distinct_pointer, stats_pointer } => {
                    let groups = group::Groups::new(Rows::columns(fields)?, include_rows, distinct_pointer.as_deref(), stats_pointer.as_deref())?;
                    Rows::scan(&text, from, &rows_pointer, RowAction::Group(groups))
                }
                Step::Project { from, rows_pointer, fields } =>
                    Rows::scan(&text, from, &rows_pointer, RowAction::Project(Rows::columns(fields)?)),
                Step::Rank { from, rows_pointer, group_pointer, pointer, limit, ascending, text: as_text } => {
                    let rank = rank::Rank::new(&pointer, limit, ascending, as_text, group_pointer.as_deref())?;
                    Rows::scan(&text, from, &rows_pointer, RowAction::Rank(rank))
                }
                Step::Filter { from, rows_pointer, pointer, test, value } => {
                    let predicate = filter::Predicate::new(&pointer, test, value)?;
                    Rows::scan(&text, from, &rows_pointer, RowAction::Filter(predicate))
                }
                Step::Slice(options) => options.extract(&text),
                Step::TextLines { mode } => text_lines::run(&text, &mode),
                Step::Lines(options) => options.extract(&text),
                Step::TableMask { policy } => policy.transform(&text),
                Step::TableQuery { from, to, query } => {
                    crate::data::table_tools::query(&text, &from, &to, &query).map(|out| out.text)
                }
                Step::Table { from, to, action } => {
                    crate::data::table_tools::convert(&text, &from, &to, &action).map(|out| out.text)
                }
                Step::Codec { from, to } => crate::data::codec::text(&text, &from, &to),
                Step::PreparedRegex(prepared) => prepared.apply(&text, stop),
                Step::RegexValues { .. } | Step::RegexUnique { .. } | Step::RegexFrequency { .. }
                | Step::RegexCsv { .. } | Step::RegexRecords { .. } | Step::RegexLines { .. }
                | Step::RegexSplit { .. } | Step::RegexFormat { .. } | Step::RegexReplace { .. } => {
                    bail!("正規表示式尚未預檢")
                }
                Step::JsonFindKey { key } => crate::data::json_tools::find_key(&text, &key),
                Step::Json { mode } => crate::data::json_tools::transform(&text, &mode).map(|out| {
                    if crate::data::json_tools::validation(&mode) {
                        "true".to_owned()
                    } else {
                        out
                    }
                }),
                Step::Sha256 {} => Ok(format!("{:x}", Sha256::digest(text.as_bytes()))),
            })()
            .map_err(|e| anyhow::anyhow!("第 {} 步失敗，{e}", index + 1))?;
            ensure!(result.len() <= LIMIT, "第 {} 步輸出超過 256 KiB", index + 1);
            text = Cow::Owned(result);
            completed(index + 1)?;
        }
        Ok(text.into_owned())
    }
}

#[cfg(test)]
fn run(input: &str, steps: &str) -> Result<String> {
    Pipeline::parse(steps)?.apply(input)
}

pub(crate) fn verified_input(record: &Observation) -> Result<&str> {
    ensure!(!record.result_is_private(), "無法轉換憑證金庫紀錄");
    ensure!(
        matches!(
            ToolOutcome::of(record),
            ToolOutcome::Returned | ToolOutcome::Verified
        ),
        "只能轉換已成功回傳的工具結果"
    );
    ensure!(record.result.len() <= LIMIT, "輸入超過 256 KiB");
    Ok(&record.result)
}

pub(crate) fn observation<'a>(
    record: &Observation,
    reference: &str,
    steps: &str,
    resolve: impl Fn(&str) -> Result<&'a Observation>,
) -> Result<Value> {
    let input = verified_input(record)?;
    let output = Pipeline::parse_with(steps, resolve)?.apply(input)?;
    Ok(json!({"result_ref":reference,"bytes":output.len(),"text":output}))
}
pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="--help" || flag=="-h") {
        println!("{HELP}");
        return Ok(());
    }
    if let [flag, steps] = args && flag == "--check" {
        let pipeline = Pipeline::parse(steps)?;
        writeln!(std::io::stdout().lock(), "{}", json!({
            "schema_valid": true, "steps_checked": pipeline.len(), "executed": false
        }))?;
        return Ok(());
    }
    let [steps, tail @ ..] = args else {
        bail!("{HELP}")
    };
    ensure!(tail.len() <= 1, "{HELP}");
    let pipeline = Pipeline::parse(steps)?;
    let reader: Box<dyn Read> = match tail.first().map(String::as_str) {
        None | Some("-") => Box::new(std::io::stdin().lock()),
        Some(path) => Box::new(std::fs::File::open(path)?),
    };
    let mut input = String::new();
    reader.take(LIMIT as u64 + 1).read_to_string(&mut input)?;
    std::io::stdout()
        .lock()
        .write_all(pipeline.apply(&input)?.as_bytes())?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn codec_base32_pipeline() -> Result<()> {
        let steps = r#"[{"op":"codec","from":"base32","to":"base32hex"},{"op":"codec","from":"base32hex","to":"hex"}]"#;
        assert_eq!(run("MZXW6YTBOI======", steps)?, "666F6F626172");
        assert!(run("MZ======", steps).is_err());
        Ok(())
    }

    #[test]
    fn codec_form_and_json_string_pipeline() -> Result<()> {
        let steps = r#"[{"op":"codec","from":"form","to":"json-string"},{"op":"codec","from":"json-string","to":"url"}]"#;
        assert_eq!(run("a+b%2B%0A", steps)?, "a%20b%2B%0A");
        Ok(())
    }

    #[test]
    fn transform_lines_bounds_context_and_raw_endings() -> Result<()> {
        let text = "第一行\r\n前文\nERR 甲\r\nerr 乙\n\n最後";
        let wrapped = json!({"stdout":text}).to_string();
        let steps = r#"[{"op":"select","pointer":"/stdout"},{"op":"lines","contains":"err","ignore_case":true,"before":1,"after":1,"numbered":true}]"#;
        assert_eq!(
            run(&wrapped, steps)?,
            "2\t前文\n3\tERR 甲\r\n4\terr 乙\n5\t\n"
        );
        assert_eq!(
            run(
                text,
                r#"[{"op":"lines","start":3,"end":4,"contains":"ERR","before":9,"after":9}]"#
            )?,
            "ERR 甲\r\nerr 乙\n"
        );
        assert_eq!(run(text, r#"[{"op":"lines","start":6}]"#)?, "最後");
        assert_eq!(run(text, r#"[{"op":"lines","start":7}]"#)?, "");
        assert_eq!(run(text, r#"[{"op":"lines","contains":".*"}]"#)?, "");
        assert_eq!(
            run("甲\n\n", r#"[{"op":"lines","numbered":true}]"#)?,
            "1\t甲\n2\t\n"
        );
        assert_eq!(
            run(
                "CAFÉ\nx\ny\ncafé",
                r#"[{"op":"lines","contains":"café","ignore_case":true,"numbered":true}]"#
            )?,
            "1\tCAFÉ\n4\tcafé"
        );
        assert_eq!(run("", r#"[{"op":"lines","numbered":true}]"#)?, "");
        Ok(())
    }

    #[test]
    fn transform_lines_reject_invalid_options_and_expansion() {
        for invalid in [
            json!({"start":0}),
            json!({"end":0}),
            json!({"start":2,"end":1}),
            json!({"contains":""}),
            json!({"contains":"x\n"}),
            json!({"contains":"x","before":101}),
            json!({"after":1}),
            json!({"ignore_case":true}),
            json!({"unknown":1}),
        ] {
            let mut step = invalid;
            step["op"] = json!("lines");
            assert!(run("x", &json!([step]).to_string()).is_err());
        }
        assert!(run(&"\n".repeat(LIMIT), r#"[{"op":"lines","numbered":true}]"#).is_err());
    }

    #[test]
    fn transform_preserves_lexical_values() -> Result<()> {
        let raw =
            r#"{"a/b":{"~name":[1.00e+20,90071992547409931234,{"a":1,"a":2},"中\n文",null]}}"#;
        let path = "/a~1b/~0name/";
        for (i, value) in [
            "1.00e+20",
            "90071992547409931234",
            r#"{"a":1,"a":2}"#,
            "中\n文",
            "null",
        ]
        .iter()
        .enumerate()
        {
            assert_eq!(select(raw, &format!("{path}{i}"))?, *value);
        }
        for bad in ["01", "+1", "-", "6", "~2"] {
            assert!(select(raw, &format!("{path}{bad}")).is_err())
        }
        assert!(select(r#"{"a":1,"\u0061":2}"#, "/a").is_err());
        assert!(select("[] trailing", "").is_err());
        Ok(())
    }
    #[test]
    fn transform_project_preserves_original_values() -> Result<()> {
        let steps = r#"[{"op":"project","fields":[{"name":"id","pointer":"/a~1b/~0/0"},{"name":"說明","pointer":"/note"}]}]"#;
        assert_eq!(
            run(
                r#"[{"note":"\u7532","a/b":{"~":[9007199254740993]}},{"a/b":{"~":[1.230e+21]},"note":null}]"#,
                steps
            )?,
            r#"[{"id":9007199254740993,"說明":"\u7532"},{"id":1.230e+21,"說明":null}]"#
        );
        let lines = r#"[{"op":"project","from":"jsonl","fields":[{"name":"值","pointer":""}]}]"#;
        assert_eq!(
            run("true\r\n\n[1, 2]\n", lines)?,
            r#"[{"值":true},{"值":[1, 2]}]"#
        );
        assert!(
            run("true\n\nfalse null", lines)
                .unwrap_err()
                .to_string()
                .contains("第 3 列")
        );
        assert!(run(&"0\n".repeat(40000), lines).is_err());
        Ok(())
    }

    #[test]
    fn transform_project_nested_arrays() -> Result<()> {
        let steps = r#"[{"op":"project","rows_pointer":"/a~1b/0/~0","fields":[{"name":"k","pointer":"/id"}]}]"#;
        let input = r#"{"a/b":[{"~":[{"id":9007199254740993},{"id":1.20e+50}]}]}"#;
        assert_eq!(
            run(input, steps)?,
            r#"[{"k":9007199254740993},{"k":1.20e+50}]"#
        );
        for invalid in [
            r#"{"a/b":[{"~":"[]"}]}"#,
            r#"{"a/b":[{"~":[],"\u007e":[]}]}"#,
            r#"{"a/b":[]}"#,
            r#"{"a/b":[{"~":[]}]} 0"#,
        ] {
            assert!(run(invalid, steps).is_err());
        }
        let lines = r#"[{"op":"project","from":"jsonl","rows_pointer":"/items","fields":[{"name":"v","pointer":""}]}]"#;
        let data = "{\"items\":[null,1]}\n\n{\"items\":[]}\n{\"items\":[true]}";
        assert_eq!(run(data, lines)?, r#"[{"v":null},{"v":1},{"v":true}]"#);
        let err = run(&format!("{data}\n{{}}"), lines).unwrap_err();
        assert!(format!("{err:#}").contains("JSONL 第 5 行"));
        assert!(run("", &lines.replace("/items", "/~2")).is_err());
        Ok(())
    }

    #[test]
    fn transform_project_rejects_ambiguous_rows() {
        let steps = r#"[{"op":"project","fields":[{"name":"a","pointer":"/a"}]}]"#;
        for input in [r#"[{"a":0},{"a":1,"a":2}]"#, r#"[{"a":0},{}]"#] {
            assert!(
                run(input, steps)
                    .unwrap_err()
                    .to_string()
                    .contains("第 2 列第 1 欄")
            );
        }
        for input in ["{}", "[] true", "[null]"] {
            assert!(run(input, steps).is_err());
        }
        for invalid in [
            r#"[]"#,
            r#"[{"name":"x","pointer":"/~2"}]"#,
            r#"[{"name":" ","pointer":""}]"#,
            r#"[{"name":"x","pointer":""},{"name":"x","pointer":"/b"}]"#,
        ] {
            assert!(run("[]", &format!(r#"[{{"op":"project","fields":{invalid}}}]"#)).is_err());
        }
    }

    #[test]
    fn transform_pair_inputs_and_error_boundaries() -> Result<()> {
        let input = json!({"a":"甲\r\n乙","b":"甲\r\n丙"}).to_string();
        let diff = run(&input,r#"[{"op":"text_diff","pointer":"/a","right":{"pointer":"/b"},"context":0}]"#)?;
        assert!(diff.contains("@@ -2 +2 @@"));
        let data = json!({"old":"甲\r\n乙","delta":diff}).to_string();
        let patch = r#"[{"op":"text_patch","pointer":"/old","patch":{"pointer":"/delta"}}]"#;
        assert_eq!(run(&data,patch)?,"甲\r\n丙");
        assert_eq!(run("甲",r#"[{"op":"text_diff","right":"甲"}]"#)?,"");
        for bad in [
            r#"{"op":"text_diff","right":{"pointer":"/missing"}}"#,
            r#"{"op":"text_diff","right":{"pointer":"/b","call_id":"elsewhere"}}"#,
            r#"{"op":"text_diff","right":{"pointer":"/b","unknown":true}}"#,
            r#"{"op":"text_diff","right":"x","context":21}"#,
            r#"{"op":"text_patch","patch":"invalid"}"#,
        ] {
            assert!(run(&input, &format!("[{bad}]")).is_err());
        }
        assert!(run(r#"{"a":"x","b":"y","b":"z"}"#,
            r#"[{"op":"text_diff","pointer":"/a","right":{"pointer":"/b"}}]"#).is_err());
        Ok(())
    }

    #[test]
    fn transform_limits_and_failures() -> Result<()> {
        for steps in [
            "[]",
            r#"[{"op":"execute"}]"#,
            r#"[{"op":"codec","from":"raw","to":"hex"}]"#,
            r#"[{"op":"select","pointer":"/absent"}]"#,
        ] {
            assert!(run("{}", steps).is_err());
        }
        assert!(run("ok", r#"[{"op":"sha256","extra":true}]"#).is_err());
        assert!(run("ok", &json!(vec![json!({"op":"sha256"}); 9]).to_string()).is_err());
        assert!(run(&"x".repeat(LIMIT + 1), r#"[{"op":"sha256"}]"#).is_err());
        assert!(
            run(
                &"x".repeat(LIMIT),
                r#"[{"op":"codec","from":"utf8","to":"hex"}]"#
            )
            .is_err()
        );
        assert_eq!(
            run("abc", r#"[{"op":"sha256"}]"#)?,
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        Ok(())
    }
}
