//! 以固定大小的緩衝區擷取指定 JSON 欄位的序列化片段。
use super::{
    FIELD_VALUE_BYTES, FieldSource, Observation, ToolOutcome, field_document, json_kind,
    validate_pointer,
};
use anyhow::{Result, ensure};
use serde_json::{Value, json};
use std::io::{self, Write};

struct Window {
    begin: usize,
    end: usize,
    total: usize,
    bytes: Vec<u8>,
}

impl Write for Window {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        let from = self.begin.saturating_sub(self.total);
        let to = self.end.saturating_sub(self.total).min(bytes.len());
        if from < to {
            self.bytes.extend_from_slice(&bytes[from..to]);
        }
        self.total += bytes.len();
        Ok(bytes.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

// 分頁界線若落在 UTF-8 字元內，將整個字元留給下一頁。
// 額外保留前方三個位元組及後方一個位元組，讓任意一頁都可獨立讀取。
fn fragment(node: &impl serde::Serialize, page: usize) -> Result<(String, usize)> {
    ensure!(
        (1..=usize::MAX / FIELD_VALUE_BYTES - 1).contains(&page),
        "欄位頁碼無效"
    );
    let start = (page - 1) * FIELD_VALUE_BYTES;
    let end = start + FIELD_VALUE_BYTES;
    let mut out = Window {
        begin: start.saturating_sub(3),
        end: end + 1,
        total: 0,
        bytes: Vec::with_capacity(FIELD_VALUE_BYTES + 4),
    };
    serde_json::to_writer(&mut out, node)?;
    ensure!(start < out.total, "欄位頁碼超出範圍");
    let boundary = |pos: usize| {
        let mut i = pos.min(out.total) - out.begin;
        while i > 0 && out.bytes.get(i).is_some_and(|b| b & 0xc0 == 0x80) {
            i -= 1;
        }
        i
    };
    let chunk = std::str::from_utf8(&out.bytes[boundary(start)..boundary(end)])?;
    Ok((chunk.to_owned(), out.total.div_ceil(FIELD_VALUE_BYTES)))
}

pub(crate) fn json_page(node: &impl serde::Serialize, page: usize) -> Result<Value> {
    let (chunk, pages) = fragment(node, page)?;
    Ok(json!({"chunk":chunk,"page":page,"pages":pages,"next_page":(page<pages).then_some(page+1)}))
}

pub(crate) fn field_page(
    record: &Observation,
    reference: &str,
    source: FieldSource,
    pointer: &str,
    page: usize,
) -> Result<Value> {
    ensure!(
        !record.result_is_private(),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
    validate_pointer(pointer)?;
    ensure!(page > 0, "頁碼從 1 起算");
    let document = field_document(&record.result, source)?;
    let node = document.pointer(pointer);
    let mut result = json!({"result_ref":reference,"tool":record.name,"status":ToolOutcome::of(record).status(),
        "source":source,"pointer":pointer,"found":node.is_some()});
    if let Some(node) = node {
        result["type"] = json!(json_kind(node));
        let Value::Object(fields) = json_page(node, page)? else {
            unreachable!()
        };
        result.as_object_mut().unwrap().extend(fields);
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn field_pages_reassemble_every_boundary() -> Result<()> {
        for prefix in 0..8 {
            let node =
                json!({"項目":["x".repeat(prefix)+&"🌊臺éa\\\"\n".repeat(620),null,true,42]});
            let original = node.to_string();
            let pages = original.len().div_ceil(FIELD_VALUE_BYTES);
            let mut text = String::new();
            for page in 1..=pages {
                let (chunk, total) = fragment(&node, page)?;
                assert_eq!(total, pages);
                assert!(chunk.len() <= FIELD_VALUE_BYTES + 3);
                text.push_str(&chunk);
            }
            assert_eq!(text, original);
            for page in [0, pages + 1, usize::MAX] {
                assert!(fragment(&node, page).is_err());
            }
        }
        assert_eq!(fragment(&Value::Null, 1)?, ("null".into(), 1));
        assert_eq!(fragment(&json!("a".repeat(FIELD_VALUE_BYTES - 2)), 1)?.1, 1);
        Ok(())
    }
}
