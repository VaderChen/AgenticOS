//! 連續存放由最久未用到最近使用的項目。執行 APK 回呼前先釋放對快取的借用。
use super::*;
use std::collections::VecDeque;
pub(super) const TYPE: &str = "Landroid/util/LruCache;";
const ONE: &str = "(Ljava/lang/Object;)Ljava/lang/Object;";
const TWO: &str = "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;";
#[derive(Default)]
pub(super) struct Cache {
    entries: VecDeque<(u32, u32, u32)>,
    size: u64,
    max: u32,
    hits: u32,
    misses: u32,
    puts: u32,
    creates: u32,
    evictions: u32,
}
impl App {
    fn cache_removed(
        &mut self,
        id: u32,
        evicted: bool,
        key: u32,
        old: u32,
        new: u32,
    ) -> Result<()> {
        self.invoke(
            &Member::new(
                TYPE,
                "entryRemoved",
                "(ZLjava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)V",
            ),
            &[id, evicted.into(), key, old, new],
            0x6e,
        )?;
        Ok(())
    }
    fn trim_cache(&mut self, id: u32, max: i32) -> Result<u32> {
        loop {
            self.tick()?;
            let cache = self.caches.get_mut(&id).context("未建立 LruCache")?;
            if max >= 0 && cache.size <= max as u64 {
                break;
            }
            let Some((key, value, size)) = cache.entries.pop_front() else {
                break;
            };
            cache.size -= u64::from(size);
            cache.evictions = cache.evictions.wrapping_add(1);
            self.cache_removed(id, true, key, value, 0)?;
        }
        Ok(0)
    }
    fn cache_index(&mut self, id: u32, key: u32) -> Result<Option<usize>> {
        for i in 0..self.caches[&id].entries.len() {
            let entry = *self.caches[&id].entries.get(i).context("比較時快取改變")?;
            let same = self.element_equal(key, entry.0)?;
            ensure!(
                self.caches[&id].entries.get(i) == Some(&entry),
                "比較時快取改變"
            );
            if same {
                return Ok(Some(i));
            }
        }
        Ok(None)
    }
    pub(super) fn lru_cache(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少快取")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        match (name, sig, params) {
            ("<init>" | "resize", "(I)V", [max]) => {
                if (*max as i32) <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "快取容量應為正數");
                }
                if name == "<init>" {
                    self.charge(size_of::<Cache>() + 48)?;
                    self.caches.insert(
                        id,
                        Cache {
                            max: *max,
                            ..Default::default()
                        },
                    );
                    return Ok(0);
                }
                self.caches.get_mut(&id).context("未建立 LruCache")?.max = *max;
                return self.trim_cache(id, *max as i32);
            }
            ("create", ONE, [_]) => return Ok(0),
            ("sizeOf", "(Ljava/lang/Object;Ljava/lang/Object;)I", [_, _]) => return Ok(1),
            (
                "entryRemoved",
                "(ZLjava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)V",
                [_, _, _, _],
            ) => return Ok(0),
            _ => (),
        }
        let c = self.caches.get(&id).context("未建立 LruCache")?;
        let key = match (name, sig, params) {
            ("size", "()I", []) => return Ok(c.size as u32),
            ("maxSize", "()I", []) => return Ok(c.max),
            ("hitCount", "()I", []) => return Ok(c.hits),
            ("missCount", "()I", []) => return Ok(c.misses),
            ("putCount", "()I", []) => return Ok(c.puts),
            ("createCount", "()I", []) => return Ok(c.creates),
            ("evictionCount", "()I", []) => return Ok(c.evictions),
            ("snapshot", "()Ljava/util/Map;", []) => {
                let values: Vec<_> = c.entries.iter().flat_map(|&(k, v, _)| [k, v]).collect();
                self.charge(values.len() * 4)?;
                let map = self.named("Ljava/util/LinkedHashMap;", "")?;
                self.obj_mut(map)?.items = values;
                return Ok(map);
            }
            ("toString", "()Ljava/lang/String;", []) => {
                let rate =
                    100 * u64::from(c.hits) / (u64::from(c.hits) + u64::from(c.misses)).max(1);
                return self.string(&format!(
                    "LruCache[maxSize={},hits={},misses={},hitRate={rate}%]",
                    c.max, c.hits, c.misses
                ));
            }
            ("evictAll", "()V", []) => return self.trim_cache(id, -1),
            ("trimToSize", "(I)V", [limit]) => return self.trim_cache(id, *limit as i32),
            ("put", TWO, [k, _]) | ("get" | "remove", ONE, [k]) => *k,
            _ => bail!("不支援 LruCache.{name}{sig}"),
        };
        if key == 0 || params.get(1) == Some(&0) {
            return self.exception("Ljava/lang/NullPointerException;", "快取鍵值不可為空");
        }
        let value = if name == "get" || name == "remove" {
            let found = self.cache_index(id, key)?;
            let c = self.caches.get_mut(&id).context("未建立 LruCache")?;
            if let Some(entry) = found.and_then(|i| c.entries.remove(i)) {
                if name == "get" {
                    c.hits = c.hits.wrapping_add(1);
                    c.entries.push_back(entry);
                } else {
                    c.size -= u64::from(entry.2);
                    self.cache_removed(id, false, key, entry.1, 0)?;
                }
                return Ok(entry.1);
            }
            if name == "remove" {
                return Ok(0);
            }
            c.misses = c.misses.wrapping_add(1);
            let value = self.invoke(&Member::new(TYPE, "create", ONE), &[id, key], 0x6e)? as u32;
            if value == 0 {
                return Ok(0);
            }
            let c = self.caches.get_mut(&id).context("未建立 LruCache")?;
            c.creates = c.creates.wrapping_add(1);
            // create 內可能已經加入同一個鍵。
            if let Some(i) = self.cache_index(id, key)? {
                let c = self.caches.get_mut(&id).context("未建立 LruCache")?;
                let entry = c.entries.remove(i).context("快取項目遺失")?;
                c.entries.push_back(entry);
                self.cache_removed(id, false, key, value, entry.1)?;
                return Ok(entry.1);
            }
            value
        } else {
            params[1]
        };
        let weight = self.invoke(
            &Member::new(TYPE, "sizeOf", "(Ljava/lang/Object;Ljava/lang/Object;)I"),
            &[id, key, value],
            0x6e,
        )? as i32;
        if weight < 0 {
            return self.exception("Ljava/lang/IllegalStateException;", "項目大小不可為負");
        }
        let pos = self.cache_index(id, key)?;
        if pos.is_none() {
            self.charge(16)?;
        }
        let c = self.caches.get_mut(&id).context("未建立 LruCache")?;
        if name == "put" {
            c.puts = c.puts.wrapping_add(1);
        }
        let old = pos.and_then(|i| c.entries.remove(i));
        if let Some((_, _, weight)) = old {
            c.size -= u64::from(weight)
        }
        c.size += weight as u64;
        c.entries.push_back((key, value, weight as u32));
        let previous = old.map_or(0, |(_, v, _)| v);
        if previous != 0 {
            self.cache_removed(id, false, key, previous, value)?;
        }
        self.trim_cache(id, self.caches[&id].max as i32)?;
        Ok(if name == "get" { value } else { previous })
    }
}
