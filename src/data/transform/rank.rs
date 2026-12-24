//! 只保留前 K 筆，原列與未跳脫文字直接借用輸入。
use super::{pointer_path, scalar};
use crate::data::table_tools::{Decimal, decimal};
use anyhow::{Context, Result, ensure};
use serde_json::value::RawValue;
use std::{
    borrow::Cow,
    cmp::Reverse,
    collections::{BinaryHeap, HashMap},
};

#[derive(PartialEq, Eq, PartialOrd, Ord)]
enum Key<'a> {
    Number(Decimal),
    Text(Cow<'a, str>),
}

#[derive(PartialEq, Eq, PartialOrd, Ord)]
enum Order<'a> {
    Asc(Key<'a>),
    Desc(Reverse<Key<'a>>),
}

type Heap<'a> = BinaryHeap<(Order<'a>, usize, &'a str)>;

#[derive(Default)]
struct Partitions<'a> {
    path: Vec<String>,
    indices: HashMap<Cow<'a, str>, usize>,
    heaps: Vec<Heap<'a>>,
    retained: usize,
}

pub(super) struct Rank<'a> {
    path: Vec<String>,
    limit: usize,
    ascending: bool,
    text: bool,
    seen: usize,
    // 堆頂是最先淘汰的列。只反轉排序鍵，跨 JSONL 陣列的同分列也依抵達順序保留。
    heap: Heap<'a>,
    partitions: Option<Box<Partitions<'a>>>,
}

impl<'a> Rank<'a> {
    pub(super) fn new(
        pointer: &str,
        limit: usize,
        ascending: bool,
        text: bool,
        group_pointer: Option<&str>,
    ) -> Result<Self> {
        Ok(Self {
            path: pointer_path(pointer)?,
            limit,
            ascending,
            text,
            seen: 0,
            heap: BinaryHeap::new(),
            partitions: match group_pointer {
                Some(path) => Some(Box::new(Partitions {
                    path: pointer_path(path)?,
                    ..Default::default()
                })),
                None => None,
            },
        })
    }

    pub(super) fn push(&mut self, row: &'a RawValue) -> Result<()> {
        let field = scalar(row, &self.path)?;
        let key = if self.text {
            Key::Text(field)
        } else {
            Key::Number(decimal(&field).context("排名欄位須為十進位數字，不支援指數")?)
        };
        let order = if self.ascending {
            Order::Asc(key)
        } else {
            Order::Desc(Reverse(key))
        };
        let candidate = (order, self.seen, row.get());
        self.seen += 1;
        let heap = if let Some(groups) = &mut self.partitions {
            let raw = super::lookup(row, &groups.path)?;
            ensure!(!raw.starts_with(['{', '[']), "排名分組欄位須為純量");
            let key = super::group::scalar_key(raw)?;
            let index = *groups.indices.entry(key).or_insert_with(|| {
                groups.heaps.push(Heap::new());
                groups.heaps.len() - 1
            });
            let heap = &mut groups.heaps[index];
            if heap.len() < self.limit {
                ensure!(groups.retained < 4096, "分組排名合計超過 4096 筆");
                groups.retained += 1;
            }
            heap
        } else {
            &mut self.heap
        };
        if heap.len() < self.limit {
            heap.push(candidate);
        } else if let Some(mut worst) = heap.peek_mut() {
            if candidate < *worst {
                *worst = candidate;
            }
        }
        Ok(())
    }

    pub(super) fn write(self, out: &mut String) {
        if let Some(groups) = self.partitions {
            for heap in groups.heaps {
                Self::write_heap(heap, out);
            }
        } else {
            Self::write_heap(self.heap, out);
        }
    }

    fn write_heap(heap: Heap<'a>, out: &mut String) {
        for (_, _, row) in heap.into_sorted_vec() {
            if out.len() > 1 {
                out.push(',');
            }
            out.push_str(row);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::run;
    use anyhow::Result;

    #[test]
    fn rank_is_stable_across_arrays_and_preserves_raw_rows() -> Result<()> {
        let input = r#"{"rows":[{"k":"1.00","i":1},{"k":-3}]}
{"rows":[{"k":1,"i":2},{"k":9007199254740993.0001,"z":1e9999}]}"#;
        let step =
            r#"[{"op":"rank","from":"jsonl","rows_pointer":"/rows","pointer":"/k","limit":2}]"#;
        assert_eq!(
            run(input, step)?,
            r#"[{"k":9007199254740993.0001,"z":1e9999},{"k":"1.00","i":1}]"#
        );
        let asc = step.replace("\"limit\"", "\"ascending\":true,\"limit\"");
        assert_eq!(run(input, &asc)?, r#"[{"k":-3},{"k":"1.00","i":1}]"#);
        Ok(())
    }

    #[test]
    fn rank_checks_all_rows_even_after_filling_the_heap() {
        let step = r#"[{"op":"rank","pointer":"/n","limit":1}]"#;
        for bad in [
            "{}",
            r#"{"n":1,"n":3}"#,
            r#"{"n":[]}"#,
            r#"{"n":1e3}"#,
            r#"{"n":null}"#,
        ] {
            assert!(run(&format!(r#"[{{"n":9}},{bad}]"#), step).is_err());
        }
        for limit in ["0", "4097", "-1"] {
            assert!(run("[]", &step.replace(":1}", &format!(":{limit}}}"))).is_err());
        }
    }
}
