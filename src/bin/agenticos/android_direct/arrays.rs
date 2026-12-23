//! 比較函式可回到 DEX 並拋出例外，合併完成後才寫回原陣列。
use super::*;
#[derive(Clone, Copy)]
pub(super) struct SetRange {
    root: u32,
    lo: Option<(u32, bool)>,
    hi: Option<(u32, bool)>,
}
pub(super) const TREE_RANGE: &str = "Ljava/util/TreeMap$NavigableSubMap;";
pub(super) const SUB_LIST: &str = "Ljava/util/ArrayList$SubList;";

// 子清單共用根清單的儲存空間。id 為絕對起點，scalar 為區段長度，
// listener 指向上一層，base_context 記錄建立時的根清單長度。
impl App {
    pub(super) fn list_region(&mut self, id: u32) -> Result<(u32, std::ops::Range<usize>)> {
        let mut root = id;
        while self.obj(root)?.ty == SUB_LIST {
            let parent = self.obj(root)?.listener;
            ensure!(parent < root, "子清單來源無效");
            root = parent;
        }
        let base = root;
        if self.obj(root)?.ty == "Ljava/util/Arrays$ArrayList;" {
            root = self.obj(root)?.listener;
        }
        let size = self.obj(root)?.items.len();
        if base == id {
            return Ok((root, 0..size));
        }
        let view = self.obj(id)?;
        let start = view.id as usize;
        let end = start
            .checked_add(view.scalar as usize)
            .context("子清單長度溢位")?;
        if size != view.base_context as usize || end > size {
            return self.exception(
                "Ljava/util/ConcurrentModificationException;",
                "來源清單長度改變",
            );
        }
        Ok((root, start..end))
    }

    pub(super) fn sub_list(&mut self, key: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少清單")?;
        let (root, range) = self.list_region(id)?;
        let len = range.len();
        let start = range.start;
        let size = self.obj(root)?.items.len();
        let fixed = self.obj(root)?.ty.starts_with('[');
        if fixed && matches!(key.name.as_str(), "add" | "remove" | "clear" | "addAll") {
            return self.exception("Ljava/lang/UnsupportedOperationException;", "固定長度清單");
        }
        let result = match (key.name.as_str(), key.sig.as_str(), tail) {
            ("subList", "(II)Ljava/util/List;", [a, b]) => {
                if (*a as i32) < 0 || (*b as i32) > len as i32 {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "子清單超出範圍");
                }
                if (*a as i32) > (*b as i32) {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "子清單起點超過終點");
                }
                let child = self.named(SUB_LIST, "")?;
                let obj = self.obj_mut(child)?;
                obj.listener = id;
                obj.id = start as u32 + *a;
                obj.scalar = u64::from(*b - *a);
                obj.base_context = size as u32;
                return Ok(child);
            }
            ("size", "()I", []) => return Ok(len as u32),
            ("isEmpty", "()Z", []) => return Ok((len == 0).into()),
            ("iterator", "()Ljava/util/Iterator;", []) => return self.new_list_iterator(id, 0),
            ("clear", "()V", []) => {
                self.obj_mut(root)?.items.drain(range);
                0
            }
            ("add", "(Ljava/lang/Object;)Z", [value]) => {
                self.charge(4)?;
                self.obj_mut(root)?.items.insert(range.end, *value);
                1
            }
            ("get" | "set" | "remove" | "add", sig, [index, ..]) if sig.starts_with("(I") => {
                let pos = *index as usize;
                if pos > len || (pos == len && key.name != "add") {
                    return self.exception(
                        "Ljava/lang/IndexOutOfBoundsException;",
                        "子清單索引超出範圍",
                    );
                }
                if fixed {
                    let previous = self.obj(root)?.items[start + pos];
                    if key.name == "set" {
                        let value = *tail.get(1).context("缺少要更新的項目")?;
                        let ty = self.obj(root)?.ty[1..].to_owned();
                        if value != 0 && !self.is_type(value, &ty)? {
                            return self.exception("Ljava/lang/ArrayStoreException;", &ty);
                        }
                        self.obj_mut(root)?.items[start + pos] = value;
                    }
                    return Ok(previous);
                }
                let mut params = args.to_vec();
                params[0] = root;
                params[1] = (start + pos) as u32;
                self.api(
                    &Member::new("Ljava/util/ArrayList;", &key.name, sig),
                    &params,
                )?
            }
            (
                "indexOf" | "lastIndexOf" | "contains" | "remove",
                "(Ljava/lang/Object;)I" | "(Ljava/lang/Object;)Z",
                [value],
            ) => {
                let data = &self.obj(root)?.items[range];
                let pos = if key.name == "lastIndexOf" {
                    data.iter().rposition(|&v| self.equal(v, *value))
                } else {
                    data.iter().position(|&v| self.equal(v, *value))
                };
                if key.name == "remove"
                    && let Some(i) = pos
                {
                    self.obj_mut(root)?.items.remove(start + i);
                }
                if key.sig.ends_with('Z') {
                    pos.is_some().into()
                } else {
                    pos.map_or(u32::MAX, |i| i as u32)
                }
            }
            _ => bail!("尚未支援此子清單操作"),
        };
        let updated = self.obj(root)?.items.len();
        if updated != size {
            let mut current = id;
            while current != root {
                let view = self.obj_mut(current)?;
                view.scalar = (view.scalar + updated as u64) - size as u64;
                view.base_context = updated as u32;
                current = view.listener;
            }
        }
        Ok(result)
    }
}

fn stable_sort<T: Copy>(
    values: &mut [T],
    mut less: impl FnMut(T, T) -> Result<bool>,
) -> Result<()> {
    let mut scratch = values.to_vec();
    let mut width = 1;
    while width < values.len() {
        for (src, dest) in values.chunks(width * 2).zip(scratch.chunks_mut(width * 2)) {
            let (left, right) = src.split_at(width.min(src.len()));
            let (mut a, mut b) = (0, 0);
            for slot in dest {
                if a == left.len() || (b < right.len() && less(right[b], left[a])?) {
                    *slot = right[b];
                    b += 1;
                } else {
                    *slot = left[a];
                    a += 1;
                }
            }
        }
        values.copy_from_slice(&scratch);
        width *= 2;
    }
    Ok(())
}
fn compare_method(cmp: u32) -> Member {
    if cmp == 0 {
        Member::new(
            "Ljava/lang/Comparable;",
            "compareTo",
            "(Ljava/lang/Object;)I",
        )
    } else {
        Member::new(
            "Ljava/util/Comparator;",
            "compare",
            "(Ljava/lang/Object;Ljava/lang/Object;)I",
        )
    }
}
impl App {
    pub(super) fn reflect_array(&mut self, component: u32, dimensions: &[u32]) -> Result<u32> {
        if component == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少陣列型別");
        }
        let ty = self.obj(component)?.text.clone();
        if ty == "V"
            || dimensions.is_empty()
            || dimensions.len() + ty.bytes().take_while(|c| *c == b'[').count() > 255
        {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "無效的陣列型別或維度",
            );
        }
        if dimensions.iter().any(|&n| (n as i32) < 0) {
            return self.exception("Ljava/lang/NegativeArraySizeException;", "陣列長度小於零");
        }
        let class = format!("{}{ty}", "[".repeat(dimensions.len()));
        let root = self.array(&class, dimensions[0] as usize)?;
        // 逐層建立獨立陣列，零長度以下不分配物件。所有陣列都沿用工作階段配額。
        let mut level = vec![root];
        for (depth, &n) in dimensions.iter().enumerate().skip(1) {
            let mut next = vec![];
            for parent in level {
                for i in 0..self.obj(parent)?.items.len() {
                    let child = self.array(&class[depth..], n as usize)?;
                    self.obj_mut(parent)?.items[i] = child;
                    next.push(child);
                }
            }
            level = next;
        }
        Ok(root)
    }
    pub(super) fn copy_array(
        &mut self,
        src: u32,
        start: i32,
        end: i32,
        range: bool,
    ) -> Result<u32> {
        self.copy_array_as(src, start, end, range, None)
    }
    pub(super) fn copy_array_as(
        &mut self,
        src: u32,
        start: i32,
        end: i32,
        range: bool,
        class: Option<u32>,
    ) -> Result<u32> {
        if start > end {
            return self.exception(
                if range {
                    "Ljava/lang/IllegalArgumentException;"
                } else {
                    "Ljava/lang/NegativeArraySizeException;"
                },
                "陣列長度不可為負",
            );
        }
        if src == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "來源陣列不可為空");
        }
        let source = self.obj(src)?;
        if start < 0 || start as usize > source.array_len() {
            return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "起點超出範圍");
        }
        let (from, len) = (start as usize, (end - start) as usize);
        let n = len.min(source.array_len() - from);
        let ty = if let Some(class) = class {
            if class == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少目的陣列型別");
            }
            let dest = self.obj(class)?;
            if dest.ty != "Ljava/lang/Class;"
                || !(dest.text.starts_with("[L") || dest.text.starts_with("[["))
            {
                return self.exception("Ljava/lang/ClassCastException;", "目的型別必須是參照陣列");
            }
            dest.text.clone()
        } else {
            source.ty.clone()
        };
        let dest = self.array(&ty, len)?;
        self.api(
            &Member::new(
                "Ljava/lang/System;",
                "arraycopy",
                "(Ljava/lang/Object;ILjava/lang/Object;II)V",
            ),
            &[src, from as u32, dest, 0, n as u32],
        )?;
        Ok(dest)
    }
    pub(super) fn order_comparator(&mut self, mut reversed: bool, cmp: u32) -> Result<u32> {
        let ty = "Ljava/util/Comparator;";
        if cmp != 0 {
            let inner = self.obj(cmp)?;
            if inner.ty != ty || inner.text == "CASE_INSENSITIVE_ORDER" {
                let id = self.named(ty, "")?;
                self.obj_mut(id)?.listener = cmp;
                self.obj_mut(id)?.scalar = 1;
                return Ok(id);
            }
            if inner.listener != 0 {
                return Ok(inner.listener);
            }
            reversed = inner.scalar == 0;
        }
        let key = Member::new(ty, if reversed { "reverse" } else { "natural" }, ty);
        if let Some(&id) = self.statics.get(&key) {
            return Ok(id as u32);
        }
        let id = self.named(ty, "")?;
        self.obj_mut(id)?.scalar = reversed.into();
        self.statics.insert(key, id.into());
        Ok(id)
    }

    pub(super) fn compare_order(&mut self, id: u32, a: u32, b: u32) -> Result<u32> {
        // 交換比較方向。直接取負值在比較器回傳 Integer.MIN_VALUE 時會溢位。
        let order = self.obj(id)?;
        if order.text == "CASE_INSENSITIVE_ORDER" {
            if a == 0 || b == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少字串");
            }
            if self.obj(a)?.ty != "Ljava/lang/String;" || self.obj(b)?.ty != "Ljava/lang/String;" {
                return self.exception("Ljava/lang/ClassCastException;", "比較器需要字串");
            }
            return self.api(
                &Member::new(
                    "Ljava/lang/String;",
                    "compareToIgnoreCase",
                    "(Ljava/lang/String;)I",
                ),
                &[a, b],
            );
        }
        let (a, b) = if order.scalar != 0 { (b, a) } else { (a, b) };
        let cmp = order.listener;
        Ok(self.compare_objects(&compare_method(cmp), cmp, a, b)? as u32)
    }

    fn search_ordered(
        &mut self,
        mut lo: u32,
        mut hi: u32,
        args: &[u32],
        mut get: impl FnMut(&mut Self, u32) -> Result<u32>,
    ) -> Result<u32> {
        let (&item, tail) = args.split_first().context("缺少搜尋項目")?;
        let cmp = tail.first().copied().unwrap_or(0);
        let key = compare_method(cmp);
        while lo < hi {
            let mid = lo + (hi - lo - 1) / 2;
            let val = get(self, mid)?;
            match self.compare_objects(&key, cmp, val, item)? {
                0 => return Ok(mid),
                x if x < 0 => lo = mid + 1,
                _ => hi = mid,
            }
        }
        Ok(!lo)
    }

    pub(super) fn find_ordered(&mut self, name: &str, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少集合")?;
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少集合");
        }
        if name == "binarySearch" {
            let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
            let len = self.list_size(id)?;
            return self.search_ordered(0, len, rest, |app, mid| {
                Ok(app.invoke(&get, &[id, mid], 0x72)? as u32)
            });
        }
        let cmp = rest.first().copied().unwrap_or(0);
        let key = compare_method(cmp);
        let iter = self.invoke(
            &Member::new(
                "Ljava/util/Collection;",
                "iterator",
                "()Ljava/util/Iterator;",
            ),
            &[id],
            0x72,
        )? as u32;
        let has = Member::new("Ljava/util/Iterator;", "hasNext", "()Z");
        let next = Member::new("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;");
        if self.invoke(&has, &[iter], 0x72)? == 0 {
            return self.exception("Ljava/util/NoSuchElementException;", "集合為空");
        }
        let mut best = self.invoke(&next, &[iter], 0x72)? as u32;
        while self.invoke(&has, &[iter], 0x72)? != 0 {
            let val = self.invoke(&next, &[iter], 0x72)? as u32;
            let result = self.compare_objects(&key, cmp, val, best)?;
            if if name == "min" {
                result < 0
            } else {
                result > 0
            } {
                best = val
            }
        }
        Ok(best)
    }

    fn compare_objects(&mut self, key: &Member, cmp: u32, a: u32, b: u32) -> Result<i32> {
        if cmp == 0 && (a == 0 || b == 0) {
            return self.exception("Ljava/lang/NullPointerException;", "自然排序不可比較空值");
        }
        let words = [cmp, a, b];
        Ok(self.invoke(key, &words[usize::from(cmp == 0)..], 0x72)? as i32)
    }
    // 比較結果為 0 代表集合中已有這個值。呼叫自訂比較器時不能持有物件的借用。
    fn tree_neighbor(&mut self, id: u32, name: &str, pos: usize, exact: bool) -> Result<u32> {
        let index = if name.starts_with("lower") || name.starts_with("floor") && !exact {
            let Some(i) = pos.checked_sub(1) else {
                return Ok(0);
            };
            i
        } else {
            pos + usize::from(exact && name.starts_with("higher"))
        };
        let Some(&[key, value]) = self.obj(id)?.items.get(2 * index..2 * index + 2) else {
            return Ok(0);
        };
        if name.ends_with("Key") {
            return Ok(key);
        }
        let id = self.named("Ljava/util/AbstractMap$SimpleImmutableEntry;", "")?;
        self.obj_mut(id)?.items = vec![key, value];
        Ok(id)
    }
    pub(super) fn tree_range(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少範圍物件")?;
        let name = m.name.as_str();
        if matches!(name, "headMap" | "tailMap" | "subMap") {
            return self.tree_set(m, args);
        }
        let range = *self.tree_ranges.get(&id).context("缺少排序範圍")?;
        let root = range.root;
        let cmp = self.obj(root)?.listener;
        let key = Member::new("Ljava/util/TreeMap;", name, &m.sig);
        if matches!(name, "containsKey" | "put" | "remove" | "get") {
            if !self.within_set(range, *params.first().context("缺少鍵")?, true)? {
                return if name == "put" {
                    self.exception("Ljava/lang/IllegalArgumentException;", "鍵超出範圍")
                } else {
                    Ok(0)
                };
            }
            let mut words = args.to_vec();
            words[0] = root;
            return self.tree_map(&key, &words);
        }
        let version = self.obj(root)?.scalar;
        let from = if let Some((v, inc)) = range.lo {
            self.sorted_cut(root, v, !inc, 2)?
        } else {
            0
        };
        let to = if let Some((v, inc)) = range.hi {
            self.sorted_cut(root, v, inc, 2)?
        } else {
            self.obj(root)?.items.len() / 2
        };
        if self.obj(root)?.scalar != version {
            return self.exception(
                "Ljava/util/ConcurrentModificationException;",
                "比較時對照表已變更",
            );
        }
        let to = to.max(from);
        match name {
            "clear" => {
                let t = self.obj_mut(root)?;
                let keys = t.id;
                t.items.drain(2 * from..2 * to);
                if to > from {
                    t.scalar += 1;
                }
                if keys != 0 {
                    self.obj_mut(keys)?.items.drain(from..to);
                }
                Ok(0)
            }
            "size" => Ok((to - from) as u32),
            "isEmpty" => Ok(u32::from(from == to)),
            "comparator" => Ok(cmp),
            "firstKey" | "lastKey" => {
                if to == from {
                    return self.exception("Ljava/util/NoSuchElementException;", "範圍為空");
                }
                Ok(self.obj(root)?.items[2 * if name == "firstKey" { from } else { to - 1 }])
            }
            "entrySet" | "keySet" | "values" | "containsValue" | "ceilingKey" | "ceilingEntry"
            | "floorKey" | "floorEntry" | "higherKey" | "higherEntry" | "lowerKey"
            | "lowerEntry" => {
                self.charge((to - from) * 8)?;
                let copy = self.named("Ljava/util/TreeMap;", "")?;
                self.obj_mut(copy)?.items = self.obj(root)?.items[from * 2..to * 2].to_vec();
                self.obj_mut(copy)?.listener = cmp;
                let mut words = args.to_vec();
                words[0] = copy;
                self.api(&key, &words)
            }
            _ => bail!("不支援此有序範圍操作 {name}"),
        }
    }
    pub(super) fn tree_map(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        if matches!(m.name.as_str(), "subMap" | "headMap" | "tailMap") {
            return self.tree_set(m, args);
        }
        let (&id, params) = args.split_first().context("缺少有序對照表")?;
        let name = m.name.as_str();
        match (name, m.sig.as_str(), params) {
            ("<init>", "()V", []) => (),
            ("<init>", "(Ljava/util/Comparator;)V", [cmp]) => self.obj_mut(id)?.listener = *cmp,
            ("comparator", "()Ljava/util/Comparator;", []) => return Ok(self.obj(id)?.listener),
            ("isEmpty", "()Z", []) => return Ok(self.obj(id)?.items.is_empty().into()),
            ("clear", "()V", []) => {
                let view = self.obj(id)?.id;
                if view != 0 {
                    self.obj_mut(view)?.items.clear();
                }
                self.obj_mut(id)?.items.clear();
            }
            ("keySet", "()Ljava/util/Set;", []) => {
                // 保留鍵集合的身分，後續構造清單、走訪與查詢均須看見最新的鍵。
                let view = self.obj(id)?.id;
                if view != 0 {
                    return Ok(view);
                }
                self.charge(self.obj(id)?.items.len() * 2)?;
                let view = self.named("Ljava/util/LinkedHashSet;", "")?;
                let keys = self.obj(id)?.items.iter().step_by(2).copied().collect();
                self.obj_mut(view)?.listener = id;
                self.obj_mut(view)?.items = keys;
                self.obj_mut(id)?.id = view;
                return Ok(view);
            }
            ("firstKey" | "lastKey", "()Ljava/lang/Object;", []) => {
                let list = &self.obj(id)?.items;
                if list.is_empty() {
                    return self.exception("Ljava/util/NoSuchElementException;", "對照表為空");
                }
                return Ok(list[if name == "firstKey" {
                    0
                } else {
                    list.len() - 2
                }]);
            }
            (
                "ceilingEntry" | "floorEntry" | "higherEntry" | "lowerEntry",
                "(Ljava/lang/Object;)Ljava/util/Map$Entry;",
                [key],
            )
            | (
                "ceilingKey" | "floorKey" | "higherKey" | "lowerKey",
                "(Ljava/lang/Object;)Ljava/lang/Object;",
                [key],
            )
            | ("get" | "remove", "(Ljava/lang/Object;)Ljava/lang/Object;", [key])
            | ("containsKey", "(Ljava/lang/Object;)Z", [key])
            | ("put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;", [key, _]) => {
                let tree = self.obj(id)?;
                let cmp = tree.listener;
                let count = tree.items.len() / 2;
                let version = tree.scalar;
                let method = compare_method(cmp);
                if cmp == 0 && *key == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "自然排序不接受空鍵");
                }
                if count == 0 && name == "put" {
                    self.compare_objects(&method, cmp, *key, *key)?;
                }
                let (mut lo, mut hi) = (0, count);
                while lo < hi {
                    let i = lo + (hi - lo) / 2;
                    let other = *self
                        .obj(id)?
                        .items
                        .get(2 * i)
                        .context("比對時對照表已變更")?;
                    let order = self.compare_objects(&method, cmp, *key, other)?;
                    if self.obj(id)?.scalar != version {
                        return self.exception(
                            "Ljava/util/ConcurrentModificationException;",
                            "比對時對照表已變更",
                        );
                    }
                    if order == 0 {
                        if name.ends_with("Entry") || name.ends_with("Key") && name != "containsKey"
                        {
                            return self.tree_neighbor(id, name, i, true);
                        }
                        let tree = self.obj_mut(id)?;
                        let old = tree.items[i * 2 + 1];
                        match name {
                            "containsKey" => return Ok(1),
                            "put" => tree.items[2 * i + 1] = params[1],
                            "remove" => {
                                tree.items.drain(i * 2..i * 2 + 2);
                                tree.scalar += 1;
                                let view = tree.id;
                                if view != 0 {
                                    self.obj_mut(view)?.items.remove(i);
                                }
                            }
                            _ => (),
                        }
                        return Ok(old);
                    }
                    if order < 0 { hi = i } else { lo = i + 1 }
                }
                if name.ends_with("Entry") || name.ends_with("Key") && name != "containsKey" {
                    return self.tree_neighbor(id, name, lo, false);
                }
                if name == "put" {
                    ensure!(self.obj(id)?.scalar == version, "比對時對照表已變更");
                    self.charge(8)?;
                    let tree = self.obj_mut(id)?;
                    tree.items.splice(2 * lo..2 * lo, [*key, params[1]]);
                    tree.scalar += 1;
                    let view = tree.id;
                    if view != 0 {
                        self.charge(4)?;
                        self.obj_mut(view)?.items.insert(lo, *key);
                    }
                }
                return Ok(0);
            }
            _ => bail!("尚未支援此有序對照表操作"),
        }
        if name == "clear" {
            self.obj_mut(id)?.scalar += 1;
        }
        Ok(0)
    }
    // 只保留端點。每次操作依根集合當時的鍵重算界線，能看見父集合及其他檢視的異動。
    fn within_set(&mut self, r: SetRange, v: u32, include: bool) -> Result<bool> {
        let cmp = self.obj(r.root)?.listener;
        let key = compare_method(cmp);
        for (is_lo, endpoint) in [(true, r.lo), (false, r.hi)] {
            if let Some((at, inclusive)) = endpoint {
                let order = self.compare_objects(&key, cmp, v, at)?;
                if (is_lo && order < 0)
                    || (!is_lo && order > 0)
                    || (order == 0 && include && !inclusive)
                {
                    return Ok(false);
                }
            }
        }
        Ok(true)
    }
    fn sorted_cut(&mut self, root: u32, v: u32, after: bool, stride: usize) -> Result<usize> {
        let cmp = self.obj(root)?.listener;
        let len = self.obj(root)?.items.len();
        let pos = self.search_ordered(0, (len / stride) as u32, &[v, cmp], |app, i| {
            app.obj(root)?
                .items
                .get(i as usize * stride)
                .copied()
                .context("比較期間集合長度改變")
        })?;
        ensure!(self.obj(root)?.items.len() == len, "比較期間集合長度改變");
        Ok(if pos as i32 >= 0 {
            pos as usize + usize::from(after)
        } else {
            (!pos) as usize
        })
    }
    pub(super) fn set_slice(&mut self, id: u32) -> Result<(u32, std::ops::Range<usize>)> {
        let Some(&r) = self.tree_ranges.get(&id) else {
            return Ok((id, 0..self.obj(id)?.items.len()));
        };
        let lo = if let Some((v, inc)) = r.lo {
            self.sorted_cut(r.root, v, !inc, 1)?
        } else {
            0
        };
        let hi = if let Some((v, inc)) = r.hi {
            self.sorted_cut(r.root, v, inc, 1)?
        } else {
            self.obj(r.root)?.items.len()
        };
        ensure!(hi <= self.obj(r.root)?.items.len(), "比較期間集合長度改變");
        Ok((r.root, lo.min(hi)..hi))
    }
    pub(super) fn tree_set(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少有序集合")?;
        let name = m.name.as_str();
        let parent = self.tree_ranges.get(&id).copied().unwrap_or(SetRange {
            root: id,
            lo: None,
            hi: None,
        });
        let root = parent.root;
        if matches!(
            name,
            "subSet" | "headSet" | "tailSet" | "subMap" | "headMap" | "tailMap"
        ) {
            let (lo, hi) = match (name, params) {
                ("subSet" | "subMap", [a, b]) => (Some((*a, true)), Some((*b, false))),
                ("subSet" | "subMap", [a, x, b, y]) => (Some((*a, *x != 0)), Some((*b, *y != 0))),
                ("headSet" | "headMap", [b] | [b, _]) => {
                    (None, Some((*b, params.get(1).copied().unwrap_or(0) != 0)))
                }
                ("tailSet" | "tailMap", [a] | [a, _]) => {
                    (Some((*a, params.get(1).copied().unwrap_or(1) != 0)), None)
                }
                _ => bail!("有序集合範圍參數不符"),
            };
            let cmp = self.obj(root)?.listener;
            let key = compare_method(cmp);
            for (v, include) in [lo, hi].into_iter().flatten() {
                if !self.within_set(parent, v, include)? {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "端點超出父集合範圍");
                }
            }
            let a = lo.or(hi).unwrap().0;
            let b = hi.or(lo).unwrap().0;
            if self.compare_objects(&key, cmp, a, b)? > 0 {
                return self.exception("Ljava/lang/IllegalArgumentException;", "集合端點次序相反");
            }
            let out = self.named(
                if name.ends_with("Map") {
                    TREE_RANGE
                } else {
                    "Ljava/util/TreeSet;"
                },
                "",
            )?;
            self.charge(64)?;
            self.obj_mut(out)?.listener = cmp;
            self.tree_ranges.insert(
                out,
                SetRange {
                    root,
                    lo: lo.or(parent.lo),
                    hi: hi.or(parent.hi),
                },
            );
            return Ok(out);
        }
        if id != root
            && matches!(name, "add" | "remove" | "contains")
            && let [value] = params
        {
            if !self.within_set(parent, *value, true)? {
                if name == "add" {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "值超出集合範圍");
                }
                return Ok(0);
            }
            return self.tree_set(m, &[root, *value]);
        }
        let (_, range) = self.set_slice(id)?;
        match (name, m.sig.as_str(), params) {
            ("<init>", "()V", []) => {}
            ("<init>", "(Ljava/util/SortedSet;)V", [other]) => {
                let cmp = self.invoke(
                    &Member::new(
                        "Ljava/util/SortedSet;",
                        "comparator",
                        "()Ljava/util/Comparator;",
                    ),
                    &[*other],
                    0x72,
                )? as u32;
                self.obj_mut(id)?.listener = cmp;
                self.api(
                    &Member::new("Ljava/util/TreeSet;", "addAll", "(Ljava/util/Collection;)Z"),
                    &[id, *other],
                )?;
            }
            ("<init>", "(Ljava/util/Comparator;)V", [cmp]) => self.obj_mut(id)?.listener = *cmp,
            ("comparator", "()Ljava/util/Comparator;", []) => return Ok(self.obj(id)?.listener),
            ("size", "()I", []) => return Ok(range.len() as u32),
            ("isEmpty", "()Z", []) => return Ok(range.is_empty() as u32),
            ("clear", "()V", []) => {
                self.obj_mut(root)?.items.drain(range);
            }
            ("iterator" | "descendingIterator", "()Ljava/util/Iterator;", []) => {
                self.charge(range.len() * 4)?;
                let iter = self.named("Ljava/util/Iterator;", "")?;
                let mut entries = self.obj(root)?.items[range].to_vec();
                if name == "iterator" {
                    entries.reverse()
                }
                self.obj_mut(iter)?.items = entries;
                self.obj_mut(iter)?.id = id;
                self.obj_mut(iter)?.base_context = (name == "descendingIterator").into();
                return Ok(iter);
            }
            (
                "floor" | "lower" | "ceiling" | "higher",
                "(Ljava/lang/Object;)Ljava/lang/Object;",
                [value],
            ) => {
                let index = self.sorted_cut(root, *value, matches!(name, "floor" | "higher"), 1)?;
                let pos = if matches!(name, "lower" | "floor") {
                    index.min(range.end).checked_sub(1)
                } else {
                    Some(index.max(range.start))
                };
                return Ok(pos
                    .filter(|i| range.contains(i))
                    .and_then(|i| self.objects[root as usize].items.get(i).copied())
                    .unwrap_or(0));
            }
            ("first" | "last" | "pollFirst" | "pollLast", "()Ljava/lang/Object;", []) => {
                let rows = &mut self.obj_mut(root)?.items;
                if range.is_empty() {
                    if name.starts_with("poll") {
                        return Ok(0);
                    }
                    return self.exception("Ljava/util/NoSuchElementException;", "集合為空");
                }
                let i = if matches!(name, "last" | "pollLast") {
                    range.end - 1
                } else {
                    range.start
                };
                return Ok(if name.starts_with("poll") {
                    rows.remove(i)
                } else {
                    rows[i]
                });
            }
            ("add" | "contains" | "remove", "(Ljava/lang/Object;)Z", [v]) => {
                let cmp = self.obj(id)?.listener;
                let key = compare_method(cmp);
                let len = self.obj(id)?.items.len();
                let (mut lo, mut hi) = (0, len);
                if len == 0 && name == "add" {
                    self.compare_objects(&key, cmp, *v, *v)?;
                }
                while lo < hi {
                    let i = lo + (hi - lo) / 2;
                    let x = self.obj(id)?.items[i];
                    let n = self.compare_objects(&key, cmp, *v, x)?;
                    ensure!(self.obj(id)?.items.len() == len, "比較期間集合長度改變");
                    if n == 0 {
                        if name == "remove" {
                            self.obj_mut(id)?.items.remove(i);
                        }
                        return Ok((name != "add") as u32);
                    }
                    if n < 0 {
                        hi = i;
                    } else {
                        lo = i + 1;
                    }
                }
                if name == "add" {
                    self.charge(4)?;
                    self.obj_mut(id)?.items.insert(lo, *v);
                    return Ok(1);
                }
            }
            _ => bail!("尚未支援此有序集合操作"),
        }
        Ok(0)
    }

    pub(super) fn priority_queue(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少優先佇列")?;
        let name = m.name.as_str();
        let queue = self.obj(id)?;
        let cmp = queue.listener;
        let len = queue.items.len();
        match (name, m.sig.as_str(), tail) {
            ("<init>", "()V", []) => (),
            ("<init>", "(Ljava/util/Comparator;)V", [comparator]) => {
                self.obj_mut(id)?.listener = *comparator
            }
            ("<init>", "(I)V" | "(ILjava/util/Comparator;)V", [capacity, ..]) => {
                if (*capacity as i32) <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "佇列容量必須為正");
                }
                self.obj_mut(id)?.listener = tail.get(1).copied().unwrap_or(0);
            }
            ("size", "()I", []) => return Ok(len as u32),
            ("isEmpty", "()Z", []) => return Ok((len == 0).into()),
            ("clear", "()V", []) => self.obj_mut(id)?.items.clear(),
            ("comparator", "()Ljava/util/Comparator;", []) => return Ok(cmp),
            ("peek" | "poll" | "remove" | "element", "()Ljava/lang/Object;", []) => {
                if len == 0 {
                    if matches!(name, "poll" | "peek") {
                        return Ok(0);
                    }
                    return self.exception("Ljava/util/NoSuchElementException;", "優先佇列為空");
                }
                let value = queue.items[0];
                if matches!(name, "remove" | "poll") {
                    self.obj_mut(id)?.items.remove(0);
                }
                return Ok(value);
            }
            ("contains" | "remove", "(Ljava/lang/Object;)Z", [value]) => {
                let index = queue.items.iter().position(|&v| self.equal(v, *value));
                if name == "remove"
                    && let Some(i) = index
                {
                    self.obj_mut(id)?.items.remove(i);
                }
                return Ok(index.is_some().into());
            }
            ("offer" | "add", "(Ljava/lang/Object;)Z", [value]) => {
                if *value == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "佇列不可存放空值");
                }
                ensure!(len < 65536, "優先佇列過大");
                let compare = compare_method(cmp);
                let (mut lo, mut hi) = (0, len);
                while lo < hi {
                    let mid = (lo + hi) / 2;
                    let item = self.obj(id)?.items[mid];
                    let order = self.compare_objects(&compare, cmp, *value, item)?;
                    ensure!(self.obj(id)?.items.len() == len, "比較期間佇列長度改變");
                    if order < 0 {
                        hi = mid;
                    } else {
                        lo = mid + 1;
                    }
                }
                self.charge(4)?;
                self.obj_mut(id)?.items.insert(lo, *value);
                return Ok(1);
            }
            _ => bail!("尚未支援此優先佇列操作"),
        }
        Ok(0)
    }
    pub(super) fn reorder_list(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&list, rest) = args.split_first().context("缺少清單")?;
        let get = Member::new("Ljava/util/List;", "get", "(I)Ljava/lang/Object;");
        let set = Member::new(
            "Ljava/util/List;",
            "set",
            "(ILjava/lang/Object;)Ljava/lang/Object;",
        );
        let swap = |app: &mut Self, i, j| -> Result<()> {
            let value = app.invoke(&get, &[list, i], 0x72)? as u32;
            let old = app.invoke(&set, &[list, j, value], 0x72)? as u32;
            app.invoke(&set, &[list, i, old], 0x72)?;
            Ok(())
        };
        if let ("swap", "(Ljava/util/List;II)V", [i, j]) = (m.name.as_str(), m.sig.as_str(), rest) {
            swap(self, *i, *j)?;
            return Ok(0);
        }
        let n = self.list_size(list)?;
        ensure!(n <= 65536, "清單操作過大");
        let reverse = |app: &mut Self, start: u32, end: u32| -> Result<()> {
            for i in 0..(end - start) / 2 {
                swap(app, start + i, end - 1 - i)?
            }
            Ok(())
        };
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("reverse", "(Ljava/util/List;)V", []) => reverse(self, 0, n)?,
            ("rotate", "(Ljava/util/List;I)V", [count]) => {
                if n != 0 {
                    let pivot = n - (*count as i32).rem_euclid(n as i32) as u32;
                    if pivot != n {
                        reverse(self, 0, pivot)?;
                        reverse(self, pivot, n)?;
                        reverse(self, 0, n)?;
                    }
                }
            }
            ("shuffle", "(Ljava/util/List;)V", [])
            | ("shuffle", "(Ljava/util/List;Ljava/util/Random;)V", [_]) => {
                let rng = if let Some(&given) = rest.first() {
                    given
                } else {
                    let id = self.named(random::TYPE, "")?;
                    self.random_api(&Member::new(random::TYPE, "<init>", "()V"), &[id])?;
                    id
                };
                let next = Member::new(random::TYPE, "nextInt", "(I)I");
                for bound in (2..=n).rev() {
                    let at = self.invoke(&next, &[rng, bound], 0x6e)? as u32;
                    swap(self, bound - 1, at)?;
                }
            }
            _ => bail!("清單操作簽章錯誤"),
        }
        Ok(0)
    }
    fn list_size(&mut self, id: u32) -> Result<u32> {
        let size = Member::new("Ljava/util/List;", "size", "()I");
        let n = self.invoke(&size, &[id], 0x72)? as u32;
        ensure!(n <= i32::MAX as u32, "清單長度無效");
        Ok(n)
    }
    pub(super) fn new_list_iterator(&mut self, list: u32, start: u32) -> Result<u32> {
        if start > self.list_size(list)? {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "清單起點越界");
        }
        let id = self.named("Ljava/util/ListIterator;", "")?;
        let iter = self.obj_mut(id)?;
        iter.listener = list;
        iter.id = start;
        Ok(id)
    }
    pub(super) fn list_iterator(&mut self, key: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少清單走訪器")?;
        let obj = self.obj(id)?;
        // 游標在兩個元素之間，最近取過的索引加一，零代表不能移除或替換。
        let (list, cursor, last) = (obj.listener, obj.id, obj.scalar as u32);
        let ty = "Ljava/util/List;";
        match (key.name.as_str(), key.sig.as_str(), tail) {
            ("hasPrevious", "()Z", []) => return Ok((cursor != 0).into()),
            ("hasNext", "()Z", []) => return Ok((cursor < self.list_size(list)?).into()),
            ("nextIndex", "()I", []) => return Ok(cursor),
            ("previousIndex", "()I", []) => return Ok(cursor.wrapping_sub(1)),
            ("next" | "previous", "()Ljava/lang/Object;", []) => {
                let forward = key.name == "next";
                let i = if forward {
                    cursor
                } else {
                    cursor.wrapping_sub(1)
                };
                if i >= self.list_size(list)? {
                    return self.exception("Ljava/util/NoSuchElementException;", "清單沒有下一筆");
                }
                let value = self.invoke(
                    &Member::new(ty, "get", "(I)Ljava/lang/Object;"),
                    &[list, i],
                    0x72,
                )?;
                let iter = self.obj_mut(id)?;
                iter.id = i + u32::from(forward);
                iter.scalar = u64::from(i + 1);
                return Ok(value as u32);
            }
            ("add" | "remove" | "set", _, _)
                if self.obj(list)?.ty == "Ljava/util/Collections$UnmodifiableList;"
                    || (key.name != "set"
                        && self.obj(list)?.ty == "Ljava/util/Arrays$ArrayList;") =>
            {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "清單不支援此變更",
                );
            }
            ("add", "(Ljava/lang/Object;)V", [item]) => {
                self.invoke(
                    &Member::new(ty, "add", "(ILjava/lang/Object;)V"),
                    &[list, cursor, *item],
                    0x72,
                )?;
                self.obj_mut(id)?.id = cursor + 1;
                self.obj_mut(id)?.scalar = 0;
            }
            ("set" | "remove", _, _) if last == 0 => {
                return self.exception("Ljava/lang/IllegalStateException;", "尚未選取清單項目");
            }
            ("set", "(Ljava/lang/Object;)V", [item]) => {
                self.invoke(
                    &Member::new(ty, "set", "(ILjava/lang/Object;)Ljava/lang/Object;"),
                    &[list, last - 1, *item],
                    0x72,
                )?;
            }
            ("remove", "()V", []) => {
                self.invoke(
                    &Member::new(ty, "remove", "(I)Ljava/lang/Object;"),
                    &[list, last - 1],
                    0x72,
                )?;
                self.obj_mut(id)?.id = cursor - u32::from(last <= cursor);
                self.obj_mut(id)?.scalar = 0;
            }
            _ => bail!("未知的清單走訪器操作"),
        }
        Ok(0)
    }

    pub(super) fn sort_list(&mut self, id: u32, cmp: u32) -> Result<u32> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少待排序清單");
        }
        let data = match self.obj(id)?.ty.as_str() {
            "Ljava/util/ArrayList;" | "Ljava/util/concurrent/CopyOnWriteArrayList;" => id,
            "Ljava/util/Arrays$ArrayList;" => self.obj(id)?.listener,
            "Ljava/util/Collections$UnmodifiableList;" => {
                return self.exception("Ljava/lang/UnsupportedOperationException;", "清單唯讀");
            }
            _ => {
                // 自訂 List 以虛擬呼叫存取，不能假設資料存在平台的 items 裡。
                let owner = "Ljava/util/List;";
                let size = Member::new(owner, "size", "()I");
                let get = Member::new(owner, "get", "(I)Ljava/lang/Object;");
                let set = Member::new(owner, "set", "(ILjava/lang/Object;)Ljava/lang/Object;");
                let n = self.invoke(&size, &[id], 0x72)? as u32;
                ensure!(n <= 65536, "清單排序數量過大");
                let mut values = Vec::with_capacity(n as usize);
                for i in 0..n {
                    values.push(self.invoke(&get, &[id, i], 0x72)? as u32);
                }
                self.order_values(&mut values, cmp)?;
                ensure!(
                    self.invoke(&size, &[id], 0x72)? == u64::from(n),
                    "排序時清單長度改變"
                );
                for (i, value) in values.into_iter().enumerate() {
                    self.invoke(&set, &[id, i as u32, value], 0x72)?;
                }
                return Ok(0);
            }
        };
        let mut values = self.obj(data)?.items.clone();
        self.order_values(&mut values, cmp)?;
        ensure!(
            self.obj(data)?.items.len() == values.len(),
            "排序時清單長度改變"
        );
        self.obj_mut(data)?.items = values;
        Ok(0)
    }

    fn order_values(&mut self, values: &mut [u32], cmp: u32) -> Result<()> {
        let key = compare_method(cmp);
        stable_sort(values, |right, left| {
            self.compare_objects(&key, cmp, right, left).map(|n| n < 0)
        })
    }

    pub(super) fn deep_hash(&mut self, id: u32, depth: usize) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        if depth > 64 {
            return self.exception("Ljava/lang/StackOverflowError;", "巢狀陣列過深");
        }
        self.tick()?;
        let a = self.obj(id)?;
        if !a.ty.starts_with('[') {
            return self.element_hash(id);
        }
        if !a.ty.starts_with("[L") && !a.ty.starts_with("[[") {
            return self.primitive_hash(id, &format!("({})I", a.ty));
        }
        let mut hash = 1u32;
        for i in 0..a.items.len() {
            let item = self.obj(id)?.items[i];
            hash = hash
                .wrapping_mul(31)
                .wrapping_add(self.deep_hash(item, depth + 1)?);
        }
        Ok(hash)
    }
    pub(super) fn deep_equal(&mut self, left: u32, right: u32, depth: usize) -> Result<bool> {
        if left == right {
            return Ok(true);
        }
        if left == 0 || right == 0 {
            return Ok(false);
        }
        if depth > 64 {
            return self.exception("Ljava/lang/StackOverflowError;", "巢狀陣列過深");
        }
        self.tick()?;
        let a = self.obj(left)?;
        let b = self.obj(right)?;
        let refs = |ty: &str| ty.starts_with("[L") || ty.starts_with("[[");
        if refs(&a.ty) && refs(&b.ty) {
            if a.items.len() != b.items.len() {
                return Ok(false);
            }
            for i in 0..a.items.len() {
                if !self.deep_equal(
                    self.obj(left)?.items[i],
                    self.obj(right)?.items[i],
                    depth + 1,
                )? {
                    return Ok(false);
                }
            }
            return Ok(true);
        }
        if a.ty.starts_with('[') {
            if a.ty != b.ty {
                return Ok(false);
            }
            let sig = format!("({}{})Z", a.ty, b.ty);
            return Ok(self.api(
                &Member::new("Ljava/util/Arrays;", "equals", &sig),
                &[left, right],
            )? != 0);
        }
        self.element_equal(left, right)
    }
    pub(super) fn primitive_hash(&self, id: u32, sig: &str) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        let a = self.obj(id)?;
        ensure!(sig == format!("({})I", a.ty), "雜湊陣列型別不符");
        let mut hash = 1u32;
        for i in 0..a.array_len() {
            let bits = match a.ty.as_str() {
                "[B" => a.bytes[i] as i8 as u32,
                "[Z" => {
                    if a.items[i] != 0 {
                        1231
                    } else {
                        1237
                    }
                }
                "[C" => a.items[i] as u16 as u32,
                "[S" => a.items[i] as i16 as u32,
                "[I" => a.items[i],
                "[J" => a.items[i] ^ a.high_words[i],
                "[F" => {
                    if f32::from_bits(a.items[i]).is_nan() {
                        0x7fc00000
                    } else {
                        a.items[i]
                    }
                }
                "[D" => {
                    if f64::from_bits((u64::from(a.high_words[i]) << 32) | u64::from(a.items[i]))
                        .is_nan()
                    {
                        0x7ff80000
                    } else {
                        a.items[i] ^ a.high_words[i]
                    }
                }
                _ => bail!("不支援的雜湊陣列型別"),
            };
            hash = hash.wrapping_mul(31).wrapping_add(bits);
        }
        Ok(hash)
    }

    // 排序與二分搜尋共用比較規則。NaN 排在最後，-0.0 排在 +0.0 之前。
    pub(super) fn primitive_array(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&array, params) = args.split_first().context("缺少陣列")?;
        if array == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
        }
        let obj = self.obj(array)?;
        let ty = obj.ty.clone();
        let kind = ty.strip_prefix('[').context("需要陣列")?;
        let wide = matches!(kind, "J" | "D");
        let search = m.name == "binarySearch";
        let suffix = if search {
            format!("{kind})I")
        } else {
            ")V".into()
        };
        let (mut lo, mut hi, key) = if m.sig == format!("({ty}{suffix}") {
            (0, obj.array_len(), params)
        } else {
            ensure!(m.sig == format!("({ty}II{suffix}"), "陣列型別不符");
            let [start, end, key @ ..] = params else {
                bail!("缺少陣列範圍");
            };
            if (*start as i32) > (*end as i32) {
                return self.exception("Ljava/lang/IllegalArgumentException;", "起點大於終點");
            }
            if *end as usize > obj.array_len() || (*start as i32) < 0 {
                return self
                    .exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "陣列範圍越界");
            }
            (*start as usize, *end as usize, key)
        };
        let compare = |a: u64, b: u64| match kind {
            "B" => (a as i8).cmp(&(b as i8)),
            "S" => (a as i16).cmp(&(b as i16)),
            "C" => (a as u16).cmp(&(b as u16)),
            "I" => (a as i32).cmp(&(b as i32)),
            "J" => (a as i64).cmp(&(b as i64)),
            "F" => {
                let value = |x: u64| {
                    let f = f32::from_bits(x as u32);
                    if f.is_nan() { f32::NAN } else { f }
                };
                value(a).total_cmp(&value(b))
            }
            _ => {
                let value = |x| {
                    let f = f64::from_bits(x);
                    if f.is_nan() { f64::NAN } else { f }
                };
                value(a).total_cmp(&value(b))
            }
        };
        if search {
            let target = if wide {
                api::pair(key, 0)?
            } else {
                *key.first().context("缺少搜尋值")? as u64
            };
            while lo < hi {
                let i = (lo + hi) / 2;
                let mut v = if kind == "B" {
                    u64::from(obj.bytes[i])
                } else {
                    u64::from(obj.items[i])
                };
                if wide {
                    v |= u64::from(obj.high_words[i]) << 32;
                }
                match compare(v, target) {
                    std::cmp::Ordering::Equal => return Ok(i as u32),
                    std::cmp::Ordering::Less => lo = i + 1,
                    std::cmp::Ordering::Greater => hi = i,
                }
            }
            return Ok(!(lo as u32));
        }
        ensure!(key.is_empty(), "排序參數過多");
        let obj = self.obj_mut(array)?;
        if kind == "B" {
            obj.bytes[lo..hi].sort_unstable_by_key(|&b| b as i8);
            return Ok(0);
        }
        let items = &mut obj.items[lo..hi];
        if wide {
            let high = &mut obj.high_words[lo..hi];
            let mut values: Vec<_> = items
                .iter()
                .zip(high.iter())
                .map(|(&l, &h)| u64::from(l) | (u64::from(h) << 32))
                .collect();
            values.sort_unstable_by(|&a, &b| compare(a, b));
            for ((l, h), v) in items.iter_mut().zip(high.iter_mut()).zip(values) {
                *l = v as u32;
                *h = (v >> 32) as u32;
            }
        } else {
            items.sort_unstable_by(|&x, &y| compare(x.into(), y.into()));
        }
        Ok(0)
    }
    pub(super) fn ordered_array(&mut self, search: bool, args: &[u32]) -> Result<u32> {
        let (&id, range) = args.split_first().context("缺少陣列")?;
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
        }
        let arr = self.obj(id)?;
        ensure!(
            arr.ty.starts_with("[L") || arr.ty.starts_with("[["),
            "需為物件陣列"
        );
        let (start, end, tail) = if range.len() >= 2 + usize::from(search) {
            (range[0] as usize, range[1] as usize, &range[2..])
        } else {
            (0, arr.items.len(), range)
        };
        if (start as i32) > (end as i32) {
            return self.exception("Ljava/lang/IllegalArgumentException;", "起點大於終點");
        }
        let Some(slice) = arr.items.get(start..end) else {
            return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "陣列索引越界");
        };
        if search {
            return self.search_ordered(start as u32, end as u32, tail, |app, mid| {
                app.obj(id)?
                    .items
                    .get(mid as usize)
                    .copied()
                    .context("搜尋時陣列長度改變")
            });
        }
        let cmp = tail.first().copied().unwrap_or(0);
        let mut values = slice.to_vec();
        self.order_values(&mut values, cmp)?;
        self.obj_mut(id)?
            .items
            .get_mut(start..end)
            .context("排序時陣列長度改變")?
            .copy_from_slice(&values);
        Ok(0)
    }
}
#[cfg(test)]
#[test]
fn sort_keeps_ties() -> Result<()> {
    let mut items = [(5, 0), (0, 1), (5, 2), (1, 3), (1, 4), (0, 5), (1, 6)];
    stable_sort(&mut items, |a, b| Ok(a.0 < b.0))?;
    assert_eq!(
        items,
        [(0, 1), (0, 5), (1, 3), (1, 4), (1, 6), (5, 0), (5, 2)]
    );
    assert!(stable_sort(&mut items, |_, _| bail!("測試例外")).is_err());
    Ok(())
}
