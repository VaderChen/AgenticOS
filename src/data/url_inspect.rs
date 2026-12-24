//! 離線拆解網址。篩選時沿用原始查詢片段，避免改寫保留的參數。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};
use url::Url;
pub(crate) const ID: &str = "development.url-inspect";
pub(crate) const HELP: &str = r#"離線檢視 HTTP 或 HTTPS 網址。request 為 JSON 字串，例如 {"url":"https://example.org/?a=1&utm_source=test","remove_tracking":true}。選填 base 為完整 HTTP 或 HTTPS 基準網址，url 可改用相對路徑、查詢或片段，例如 {"base":"https://example.org/docs/","url":"../index?q=1"}。移除與編輯套用在解析後的網址。remove 選填，指定從 1 起算的參數索引陣列。replace 選填，例如 [{"index":2,"value":"新值"}]，按位置修改查詢值，同一位置不可重複修改或同時移除。append 選填，例如 [{"key":"tag","value":"A B"}]，依序新增參數，可同名，不可使用空名稱。remove_tracking 同樣會過濾新增的追蹤參數。remove_fragment 可移除 # 片段。保留其他欄位原始編碼與順序。結果含查詢值，勿傳入敏感網址。"#;
const LIMIT: usize = 16384;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    url: String,
    base: Option<String>,
    #[serde(default)]
    remove: Vec<usize>,
    #[serde(default)]
    remove_tracking: bool,
    #[serde(default)]
    remove_fragment: bool,
    #[serde(default)]
    replace: Vec<Replacement>,
    #[serde(default)]
    append: Vec<Parameter>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Parameter {
    key: String,
    value: String,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Replacement {
    index: usize,
    value: String,
}
fn validate_text(raw: &str) -> Result<()> {
    let invalid = "請提供不含帳密的完整 HTTP 或 HTTPS 網址，最多 4095 位元組";
    ensure!(
        !raw.is_empty()
            && raw.len() <= 4095
            && !raw.contains('\\')
            && !raw.chars().any(|c| c.is_control() || c.is_whitespace()),
        invalid
    );
    Ok(())
}

fn absolute(raw: &str) -> Result<Url> {
    validate_text(raw)?;
    let invalid = "請提供不含帳密的完整 HTTP 或 HTTPS 網址";
    let url = Url::parse(raw).map_err(|_| anyhow::anyhow!(invalid))?;
    ensure!(
        matches!(url.scheme(), "https" | "http")
            && url.has_host()
            && url.username().is_empty()
            && url.password().is_none()
            && raw
                .split_once("://")
                .is_some_and(|(scheme, tail)| scheme.eq_ignore_ascii_case(url.scheme())
                    && !tail.starts_with('/')),
        invalid
    );
    Ok(url)
}

// 交由 URL 解析器處理路徑和來源，只保留原始的查詢與片段，避免重新編碼。
fn resolve(raw: &str, base: Option<&str>) -> Result<String> {
    let Some(base) = base else {
        return Ok(raw.to_owned());
    };
    let root = absolute(base)?;
    validate_text(raw)?;
    if !matches!(
        Url::parse(raw),
        Err(url::ParseError::RelativeUrlWithoutBase)
    ) {
        return Ok(raw.to_owned());
    }
    ensure!(!raw.starts_with("///"), "請檢查相對網址");
    let joined = root
        .join(raw)
        .map_err(|_| anyhow::anyhow!("請檢查相對網址"))?;
    let mut result = joined[..url::Position::AfterPath].to_owned();
    if raw.starts_with('#') {
        let head = base.split('#').next().unwrap_or_default();
        if let Some((_, query)) = head.split_once('?') {
            result.push('?');
            result.push_str(query);
        }
    }
    if let Some(pos) = raw.find(['?', '#']) {
        result.push_str(&raw[pos..]);
    }
    Ok(result)
}

fn is_tracking(key: &str) -> bool {
    let k = key.to_ascii_lowercase();
    k.starts_with("utm_") || matches!(k.as_str(), "gclid" | "fbclid" | "msclkid" | "dclid")
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 16 KiB");
    let req: Request = serde_json::from_str(input)?;
    let raw = resolve(&req.url, req.base.as_deref())?;
    let url = absolute(&raw)?;
    let (base, fragment) = raw.split_at(raw.find('#').unwrap_or(raw.len()));
    let mut edits = std::collections::BTreeMap::new();
    for change in req.replace {
        ensure!((1..=128).contains(&change.index), "修改索引超出範圍");
        ensure!(
            edits.insert(change.index, change.value).is_none(),
            "修改索引重複"
        );
    }
    let (path, query) = base
        .split_once('?')
        .map_or((base, None), |(p, q)| (p, Some(q)));
    let mut keep = vec![];
    let mut parameters = vec![];
    if let Some(query) = query {
        for (i, part) in query.split('&').enumerate() {
            ensure!(i < 128, "最多 128 個查詢欄位");
            let (key, value) = url::form_urlencoded::parse(part.as_bytes())
                .next()
                .unwrap_or_default();
            let tracking = is_tracking(&key);
            let index = i + 1;
            let removed = req.remove.contains(&index) || (req.remove_tracking && tracking);
            if let Some(new_value) = edits.remove(&index) {
                ensure!(!removed, "同一欄位不能同時修改與移除");
                if new_value == value {
                    keep.push(std::borrow::Cow::Borrowed(part));
                } else {
                    let raw_key = part.split_once('=').map_or(part, |(name, _)| name);
                    let encoded: String =
                        url::form_urlencoded::byte_serialize(new_value.as_bytes()).collect();
                    keep.push(std::borrow::Cow::Owned(format!("{raw_key}={encoded}")));
                }
            } else if !removed {
                keep.push(std::borrow::Cow::Borrowed(part));
            }
            parameters.push(json!({"index":index,"key":key,"value":value,"tracking":tracking,"removed":removed}));
        }
    }
    ensure!(edits.is_empty(), "修改索引超出範圍");
    ensure!(req.append.len() <= 128, "最多新增 128 個查詢欄位");
    for field in req.append {
        ensure!(!field.key.is_empty(), "新增參數須填寫名稱");
        if req.remove_tracking && is_tracking(&field.key) {
            continue;
        }
        // 單獨的問號是空查詢，第一筆直接接在問號之後。
        if query == Some("") && matches!(keep.as_slice(), [std::borrow::Cow::Borrowed("")]) {
            keep.clear();
        }
        ensure!(keep.len() < 128, "最多 128 個查詢欄位");
        let encoded = url::form_urlencoded::Serializer::new(String::new())
            .append_pair(&field.key, &field.value)
            .finish();
        keep.push(std::borrow::Cow::Owned(encoded));
    }
    let mut output = path.to_owned();
    if !keep.is_empty() {
        output.push('?');
        output.push_str(&keep.join("&"));
    }
    if !req.remove_fragment {
        output.push_str(fragment);
    }
    ensure!(output.len() <= 4095, "結果網址超過 4095 位元組");
    ensure!(
        req.remove
            .iter()
            .all(|i| (1..=parameters.len()).contains(i)),
        "移除索引超出範圍"
    );
    Ok(
        json!({"origin":url.origin().ascii_serialization(),"path":url.path(),"fragment":fragment.strip_prefix('#'),"parameters":parameters,"output":output}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --url-inspect [JSON|-]\n{HELP}");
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
