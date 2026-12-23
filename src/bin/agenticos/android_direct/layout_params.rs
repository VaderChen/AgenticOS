//! ViewGroup 與各容器的公開版面參數。依建構子宣告複製欄位，不共用來源物件。
use super::*;
pub(super) const BASE: &str = "Landroid/view/ViewGroup$LayoutParams;";
pub(super) const MARGIN: &str = "Landroid/view/ViewGroup$MarginLayoutParams;";
pub(super) const FRAME: &str = "Landroid/widget/FrameLayout$LayoutParams;";
pub(super) const LIST: &str = "Landroid/widget/AbsListView$LayoutParams;";
pub(super) const LINEAR: &str = "Landroid/widget/LinearLayout$LayoutParams;";
pub(super) const RELATIVE: &str = "Landroid/widget/RelativeLayout$LayoutParams;";
const WINDOW: &str = "Landroid/view/WindowManager$LayoutParams;";
// 陣列順序依 Android RelativeLayout 的公開規則編號。
pub(super) const RULE_NAMES: [&str; 22] = [
    "layout_toLeftOf",
    "layout_toRightOf",
    "layout_above",
    "layout_below",
    "layout_alignBaseline",
    "layout_alignLeft",
    "layout_alignTop",
    "layout_alignRight",
    "layout_alignBottom",
    "layout_alignParentLeft",
    "layout_alignParentTop",
    "layout_alignParentRight",
    "layout_alignParentBottom",
    "layout_centerInParent",
    "layout_centerHorizontal",
    "layout_centerVertical",
    "layout_toStartOf",
    "layout_toEndOf",
    "layout_alignStart",
    "layout_alignEnd",
    "layout_alignParentStart",
    "layout_alignParentEnd",
];
impl App {
    pub(super) fn relative_rules(&mut self, params: u32) -> Result<u32> {
        let key = Member::new(RELATIVE, "mRules", "[I");
        if let Some(id) = self.obj(params)?.fields.get(&key) {
            return Ok(*id as u32);
        }
        let id = self.array("[I", RULE_NAMES.len())?;
        self.put_instance_field(params, &key, id.into())?;
        Ok(id)
    }
    pub(super) fn init_relative_rules(&mut self, params: u32, mut rules: [u32; 22]) -> Result<()> {
        for (i, n) in rules.iter_mut().enumerate() {
            if matches!(i, 9..=15 | 20 | 21) && *n != 0 {
                *n = u32::MAX;
            }
        }
        let id = self.relative_rules(params)?;
        self.obj_mut(id)?.items.copy_from_slice(&rules);
        Ok(())
    }
    pub(super) fn resolve_child_direction(&mut self, parent: u32) -> Result<()> {
        let children = self.obj(parent)?.children.clone();
        for child in children {
            let params = self.obj(child)?.layout_params;
            if params != 0 && !Self::platform(&self.obj(params)?.ty) {
                let dir = self.layout_dir(child)?;
                self.lifecycle(params, "resolveLayoutDirection", "(I)V", &[params, dir])?;
            }
        }
        Ok(())
    }
    // 重新掛到不同容器時，原版面參數可能屬於舊父層。連同檢查與轉換
    // 都經過虛擬派送，讓自訂 ViewGroup 可以提供自己的 LayoutParams。
    pub(super) fn child_params(&mut self, parent: u32, child: u32, supplied: u32) -> Result<u32> {
        let call = |op: &str, sig: &str| Member::new("Landroid/view/ViewGroup;", op, sig);
        let mut params = if supplied == 0 {
            self.obj(child)?.layout_params
        } else {
            supplied
        };
        if params == 0 {
            params = self.invoke(
                &call(
                    "generateDefaultLayoutParams",
                    "()Landroid/view/ViewGroup$LayoutParams;",
                ),
                &[parent],
                0x6e,
            )? as u32;
        }
        if params == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "容器沒有預設版面參數");
        }
        if self.invoke(
            &call(
                "checkLayoutParams",
                "(Landroid/view/ViewGroup$LayoutParams;)Z",
            ),
            &[parent, params],
            0x6e,
        )? == 0
        {
            params = self.invoke(
                &call(
                    "generateLayoutParams",
                    "(Landroid/view/ViewGroup$LayoutParams;)Landroid/view/ViewGroup$LayoutParams;",
                ),
                &[parent, params],
                0x6e,
            )? as u32;
        }
        if params == 0 || !self.is_type(params, BASE)? {
            return self.exception(
                "Ljava/lang/ClassCastException;",
                "容器傳回的版面參數型別不符",
            );
        }
        Ok(params)
    }
    pub(super) fn window_attributes(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&window, tail) = args.split_first().context("缺少視窗")?;
        let key = Member::new("Landroid/view/Window;", "attributes", WINDOW);
        let attrs = if let Some(v) = self.obj(window)?.fields.get(&key) {
            *v as u32
        } else {
            let v = self.named(WINDOW, "")?;
            self.put_instance_field(window, &key, v.into())?;
            for dim in ["width", "height"] {
                self.put_instance_field(v, &Member::new(BASE, dim, "I"), u32::MAX.into())?;
            }
            for (name, value) in [
                ("alpha", 1f32),
                ("dimAmount", 1f32),
                ("screenBrightness", -1f32),
                ("buttonBrightness", -1f32),
            ] {
                self.put_instance_field(
                    v,
                    &Member::new(WINDOW, name, "F"),
                    value.to_bits().into(),
                )?;
            }
            v
        };
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("getAttributes", "()Landroid/view/WindowManager$LayoutParams;", []) => {
                return Ok(attrs);
            }
            ("setLayout", "(II)V", [w, h]) => {
                self.put_instance_field(attrs, &Member::new(BASE, "width", "I"), (*w).into())?;
                self.put_instance_field(attrs, &Member::new(BASE, "height", "I"), (*h).into())?;
            }
            ("setAttributes", "(Landroid/view/WindowManager$LayoutParams;)V", [other]) => {
                if *other == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少視窗參數");
                }
                if attrs != *other {
                    let fields = self.obj(*other)?.fields.clone();
                    self.charge(fields.len() * 128)?;
                    self.obj_mut(attrs)?.fields = fields;
                }
            }
            ("addFlags" | "clearFlags", "(I)V", [_]) | ("setFlags", "(II)V", [_, _]) => {
                let key = Member::new(WINDOW, "flags", "I");
                let flags = self.obj(attrs)?.fields.get(&key).copied().unwrap_or(0) as u32;
                let mask = tail.get(1).copied().unwrap_or(tail[0]);
                let value = if m.name == "clearFlags" { 0 } else { tail[0] };
                self.put_instance_field(attrs, &key, ((flags & !mask) | (value & mask)).into())?;
            }
            ("setSoftInputMode" | "setGravity" | "setType", "(I)V", [v])
            | ("setDimAmount", "(F)V", [v]) => {
                let (name, sig) = match m.name.as_str() {
                    "setSoftInputMode" => ("softInputMode", "I"),
                    "setGravity" => ("gravity", "I"),
                    "setType" => ("type", "I"),
                    _ => ("dimAmount", "F"),
                };
                self.put_instance_field(attrs, &Member::new(WINDOW, name, sig), (*v).into())?;
            }
            _ => bail!("未支援此視窗參數操作"),
        }
        // 僅更新工作階段內的視窗屬性，不改動主機亮度、視窗尺寸或電源設定。
        self.invalidate_frame();
        Ok(0)
    }
    // FrameLayout 依序疊放每個子檢視。座標以父容器的內距為起點，保留有號邊距。
    pub(super) fn measured_to_fill(&self, child: u32, size: [u32; 2]) -> Result<bool> {
        let v = self.obj(child)?;
        if v.measured != Some(size) || v.layout_params == 0 {
            return Ok(false);
        }
        let fields = &self.obj(v.layout_params)?.fields;
        Ok(["width", "height"].iter().all(|key| {
            fields
                .get(&Member::new(BASE, key, "I"))
                .is_some_and(|value| *value as i32 == -1)
        }))
    }
    pub(super) fn frame_child_bounds(
        &self,
        direction: u32,
        child: u32,
        bounds: [u32; 4],
        padding: [u32; 4],
    ) -> Result<[u32; 4]> {
        let obj = self.obj(child)?;
        let fields = if obj.layout_params == 0 {
            None
        } else {
            Some(&self.obj(obj.layout_params)?.fields)
        };
        let get = |ty, name, default| {
            fields
                .and_then(|map| map.get(&Member::new(ty, name, "I")))
                .map(|v| *v as i32)
                .unwrap_or(default)
        };
        let mut gravity = get(FRAME, "gravity", -1);
        if gravity < 0 {
            gravity = 0x800033
        }
        let gravity = api::absolute_gravity(gravity as u32, direction);
        let mut rect = [0; 4];
        for (i, (key, a, b)) in [
            ("width", "leftMargin", "rightMargin"),
            ("height", "topMargin", "bottomMargin"),
        ]
        .into_iter()
        .enumerate()
        {
            let before = padding[i] as i32 as i64;
            let after = padding[i + 2] as i32 as i64;
            let space = i64::from(bounds[i + 2]) - before - after;
            let near = i64::from(get(MARGIN, a, 0));
            let far = i64::from(get(MARGIN, b, 0));
            let free = (space - near - far).max(0);
            let size = match get(BASE, key, -1) {
                px if px >= 0 => i64::from(px),
                -2 => obj
                    .measured
                    .map(|m| i64::from(m[i] & 0xffffff).min(free))
                    .unwrap_or(free),
                _ => free,
            };
            let offset = match gravity >> (i * 4) & 7 {
                1 => (space - size) / 2 + near - far,
                5 => space - size - far,
                _ => near,
            };
            ensure!(
                size <= 16384 && (before + offset).abs() <= 16384,
                "子檢視尺寸或位置超限"
            );
            rect[i] = bounds[i].wrapping_add((before + offset) as u32);
            rect[i + 2] = size as u32;
        }
        ensure!(rect[2] * rect[3] <= 4 * 1024 * 1024, "子檢視畫布過大");
        Ok(rect)
    }

    pub(super) fn child_spec(&self, spec: u32, padding: u32, dimension: u32) -> u32 {
        let mode = spec >> 30;
        let remaining = ((spec & 0x3fff_ffff) as i32)
            .wrapping_sub(padding as i32)
            .max(0) as u32
            & 0x3fff_ffff;
        let child = dimension as i32;
        match (mode, child) {
            (0..=2, 0..) => 0x4000_0000 | (child as u32 & 0x3fff_ffff),
            (1, -1) => 0x4000_0000 | remaining,
            (1, -2) | (2, -1 | -2) => 0x8000_0000 | remaining,
            (0, -1 | -2) if self.package.metadata["target_sdk"].as_u64().unwrap_or(1) >= 23 => {
                remaining
            }
            _ => 0,
        }
    }

    pub(super) fn measure_child(
        &mut self,
        parent: u32,
        child: u32,
        specs: [u32; 2],
        used: Option<[u32; 2]>,
    ) -> Result<()> {
        if child == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "子檢視為空");
        }
        let params = self.obj(child)?.layout_params;
        let pad = self.resolved_padding(parent)?;
        let fields = if params != 0 {
            Some(&self.obj(params)?.fields)
        } else {
            None
        };
        let read = |owner, name, default| {
            fields
                .and_then(|map| map.get(&Member::new(owner, name, "I")))
                .map(|n| *n as u32)
                .unwrap_or(default)
        };
        let mut out = [0; 2];
        for (axis, (size, near, far)) in [
            ("width", "leftMargin", "rightMargin"),
            ("height", "topMargin", "bottomMargin"),
        ]
        .into_iter()
        .enumerate()
        {
            let mut fixed = pad[axis].wrapping_add(pad[axis + 2]);
            if let Some(consumed) = used {
                fixed = fixed
                    .wrapping_add(consumed[axis])
                    .wrapping_add(read(MARGIN, near, 0))
                    .wrapping_add(read(MARGIN, far, 0));
            }
            out[axis] = self.child_spec(specs[axis], fixed, read(BASE, size, (-2i32) as u32));
        }
        self.invoke(
            &Member::new("Landroid/view/View;", "measure", "(II)V"),
            &[child, out[0], out[1]],
            0x6e,
        )?;
        Ok(())
    }

    pub(super) fn layout_params_init(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let owner = m.owner.as_str();
        let (&id, params) = args.split_first().context("缺少版面參數")?;
        let (w, h);
        let mut gravity = u32::MAX;
        let mut weight = 0;
        let mut align_parent = false;
        let mut margins = [0; 4];
        let keys = ["leftMargin", "topMargin", "rightMargin", "bottomMargin"];
        match (m.sig.as_str(), params) {
            ("(II)V", [x, y]) => {
                w = *x;
                h = *y
            }
            ("(III)V", [x, y, kind]) if owner == LIST => {
                w = *x;
                h = *y;
                self.put_instance_field(id, &Member::new(LIST, "viewType", "I"), u64::from(*kind))?;
            }
            ("(III)V", [x, y, g]) if owner == FRAME => {
                w = *x;
                h = *y;
                gravity = *g
            }
            ("(IIF)V", [x, y, f]) if owner == LINEAR => {
                w = *x;
                h = *y;
                weight = *f
            }
            ("(Landroid/content/Context;Landroid/util/AttributeSet;)V", [context, attrs]) => {
                self.obj(*context)?;
                let mut attr = |k: u32, default: u32| -> Result<u32> {
                    let raw = if let Some(parser) = self.xml_parsers.get(attrs) {
                        parser.value(k)?
                    } else {
                        None
                    };
                    let Some(raw) = raw else { return Ok(default) };
                    if raw.kind == 1 && matches!(k,0x01010182..=0x0101018a|0x010103b7..=0x010103ba)
                    {
                        return Ok(raw.data);
                    }
                    let v = self.resolve_attr(raw)?;
                    if matches!(k, 0x010100b3 | 0x01010181..=0x01010192 | 0x010103b7..=0x010103bc) {
                        return Ok(v.data);
                    }
                    Ok(Self::dimension(&v, "getLayoutDimension").unwrap_or(default))
                };
                w = attr(0x010100f4, (-2i32) as u32)?;
                h = attr(0x010100f5, (-2i32) as u32)?;
                if !matches!(owner, BASE | LIST) {
                    let all = attr(0x010100f6, 0)?;
                    let horizontal = attr(0x0101053b, all)?;
                    let vertical = attr(0x0101053c, all)?;
                    let l = attr(0x010100f7, horizontal)?;
                    let r = attr(0x010100f9, horizontal)?;
                    margins = [
                        attr(0x010103b5, l)?,
                        attr(0x010100f8, vertical)?,
                        attr(0x010103b6, r)?,
                        attr(0x010100fa, vertical)?,
                    ];
                }
                if matches!(owner, LINEAR | FRAME) {
                    gravity = attr(0x010100b3, gravity)?
                }
                if owner == LINEAR {
                    weight = attr(0x01010181, 0)?
                }
                if owner == RELATIVE {
                    let mut rules = [0; 22];
                    for (i, v) in rules.iter_mut().enumerate() {
                        *v = attr(
                            if i < 16 {
                                0x01010182 + i as u32
                            } else {
                                0x010103b7 + (i - 16) as u32
                            },
                            0,
                        )?;
                    }
                    align_parent = attr(0x01010192, 0)? != 0;
                    self.init_relative_rules(id, rules)?;
                }
            }
            (sig, [source])
                if sig.starts_with("(L") && sig.ends_with("$LayoutParams;)V")
                    || sig == "(Landroid/view/ViewGroup$MarginLayoutParams;)V" =>
            {
                if *source == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少版面參數來源");
                }
                let declared = &sig[1..sig.len() - 2];
                ensure!(
                    matches!(declared, BASE | MARGIN | FRAME | LINEAR | RELATIVE | LIST)
                        && self.is_type(*source, declared)?,
                    "版面參數來源型別不符"
                );
                let fields = &self.obj(*source)?.fields;
                let read = |ty, name, sig, default| {
                    fields
                        .get(&Member::new(ty, name, sig))
                        .copied()
                        .map(|n| n as u32)
                        .unwrap_or(default)
                };
                w = read(BASE, "width", "I", 0);
                h = read(BASE, "height", "I", 0);
                if !matches!(owner, BASE | LIST) && !matches!(declared, BASE | LIST) {
                    for (i, key) in keys.iter().enumerate() {
                        margins[i] = read(MARGIN, key, "I", 0)
                    }
                }
                if declared == owner {
                    gravity = read(owner, "gravity", "I", gravity);
                    weight = read(owner, "weight", "F", 0);
                    if owner == RELATIVE {
                        align_parent = read(RELATIVE, "alignWithParent", "Z", 0) != 0;
                        let src = self.relative_rules(*source)?;
                        let dst = self.relative_rules(id)?;
                        self.obj_mut(dst)?.items = self.obj(src)?.items.clone();
                    }
                }
            }
            _ => bail!("尚未支援此版面參數建構子 {}{}", owner, m.sig),
        }
        let fields = &mut self.obj_mut(id)?.fields;
        fields.insert(Member::new(BASE, "width", "I"), w.into());
        fields.insert(Member::new(BASE, "height", "I"), h.into());
        if !matches!(owner, BASE | LIST) {
            for (k, v) in keys.into_iter().zip(margins) {
                fields.insert(Member::new(MARGIN, k, "I"), v.into());
            }
        }
        if matches!(owner, LINEAR | FRAME) {
            fields.insert(Member::new(owner, "gravity", "I"), gravity.into());
        }
        if owner == RELATIVE {
            fields.insert(
                Member::new(RELATIVE, "alignWithParent", "Z"),
                align_parent.into(),
            );
        }
        if owner == LINEAR {
            fields.insert(Member::new(owner, "weight", "F"), weight.into());
        }
        Ok(0)
    }
}
// 同一個子檢視在水平與垂直方向可以依賴不同的兄弟節點。
// 各軸分開解，保留宣告順序給繪製和觸控使用。
struct RelativeChild {
    rect: [u32; 4],
    margin: [i64; 4],
    rules: [u32; 22],
    fill: [bool; 2],
    align_parent: bool,
    fixed: bool,
    gone: bool,
}
impl App {
    pub(super) fn relative_bounds(
        &mut self,
        parent: u32,
        bounds: [u32; 4],
        padding: [u32; 4],
        rtl: bool,
    ) -> Result<HashMap<u32, [u32; 4]>> {
        let ids = self.obj(parent)?.children.clone();
        ensure!(ids.len() <= 1024, "相對版面子檢視過多");
        let mut anchors = HashMap::new();
        let mut nodes = Vec::with_capacity(ids.len());
        for (i, &id) in ids.iter().enumerate() {
            let child = self.obj(id)?;
            let params = child.layout_params;
            let gone = child.hidden && !child.invisible;
            if !matches!(child.id, 0 | u32::MAX) {
                anchors.insert(child.id, i);
            }
            let explicit = child.layout_rect;
            let rect = if let Some([x, y, w, h]) = explicit {
                [bounds[0].wrapping_add(x), bounds[1].wrapping_add(y), w, h]
            } else if gone {
                [0; 4]
            } else {
                self.measure_wrapped(parent, id, bounds[2], bounds[3])?;
                self.frame_child_bounds(rtl as u32, id, bounds, padding)?
            };
            let mut node = RelativeChild {
                rect,
                margin: [0; 4],
                rules: [0; 22],
                fill: [false; 2],
                align_parent: false,
                fixed: explicit.is_some(),
                gone,
            };
            if params != 0 {
                let fields = &self.obj(params)?.fields;
                node.align_parent = fields
                    .get(&Member::new(RELATIVE, "alignWithParent", "Z"))
                    .is_some_and(|&v| v != 0);
                node.margin =
                    ["leftMargin", "topMargin", "rightMargin", "bottomMargin"].map(|key| {
                        fields
                            .get(&Member::new(MARGIN, key, "I"))
                            .map_or(0, |&n| n as i32 as i64)
                    });
                node.fill = ["width", "height"].map(|key| {
                    fields
                        .get(&Member::new(BASE, key, "I"))
                        .is_some_and(|&v| v as i32 == -1)
                });
                if let Some(&arr) = fields.get(&Member::new(RELATIVE, "mRules", "[I")) {
                    node.rules.copy_from_slice(&self.obj(arr as u32)?.items);
                    for (start, near, far) in [(16, 0, 1), (18, 5, 7), (20, 9, 11)] {
                        if node.rules[start] != 0 || node.rules[start + 1] != 0 {
                            node.rules[near] = node.rules[start + usize::from(rtl)];
                            node.rules[far] = node.rules[start + usize::from(!rtl)];
                        }
                    }
                }
            }
            nodes.push(node);
        }
        for (axis, verbs) in [[0, 1, 5, 7], [2, 3, 6, 8]].into_iter().enumerate() {
            let mut incoming = vec![0usize; ids.len()];
            let mut edges = vec![vec![]; ids.len()];
            let mut links = vec![[None; 4]; ids.len()];
            let mut queue = vec![];
            for (i, node) in nodes.iter().enumerate() {
                if node.gone {
                    continue;
                }
                if !node.fixed {
                    for (k, verb) in verbs.into_iter().enumerate() {
                        let mut target = node.rules[verb];
                        let mut seen = 0;
                        while let Some(&anchor) = anchors.get(&target) {
                            ensure!(anchor != i && seen < ids.len(), "相對版面規則形成循環");
                            if !nodes[anchor].gone {
                                links[i][k] = Some(anchor);
                                edges[anchor].push(i);
                                incoming[i] += 1;
                                break;
                            }
                            // GONE 不占空間，沿該項規則尋找下一個可見錨點。
                            seen += 1;
                            target = nodes[anchor].rules[verb];
                        }
                    }
                }
                if incoming[i] == 0 {
                    queue.push(i)
                }
            }
            let origin = bounds[axis] as i32 as i64;
            let outer = i64::from(bounds[axis + 2]);
            while let Some(i) = queue.pop() {
                let n = &nodes[i];
                if !n.fixed {
                    let (near, far) = (n.margin[axis], n.margin[axis + 2]);
                    let first = origin + padding[axis] as i32 as i64 + near;
                    let last = origin + outer - padding[axis + 2] as i32 as i64 - far;
                    let mut start = None;
                    let mut end = None;
                    for (k, anchor) in links[i].iter().enumerate() {
                        let Some(other) = anchor.map(|idx| &nodes[idx]) else {
                            // 僅在指定了錨點且整條 GONE 鏈都沒有可用位置時，才改靠父層。
                            if n.align_parent && n.rules[verbs[k]] != 0 {
                                if matches!(k, 0 | 3) {
                                    end = Some(last);
                                } else {
                                    start = Some(first);
                                }
                            }
                            continue;
                        };
                        let a = other.rect[axis] as i32 as i64;
                        let b = a + i64::from(other.rect[axis + 2]);
                        match k {
                            0 => end = Some(a - other.margin[axis] - far),
                            1 => start = Some(b + other.margin[axis + 2] + near),
                            2 => start = Some(a + near),
                            _ => end = Some(b - far),
                        }
                    }
                    if n.rules[9 + axis] != 0 {
                        start = Some(first)
                    }
                    if n.rules[11 + axis] != 0 {
                        end = Some(last)
                    }
                    if n.fill[axis] {
                        start.get_or_insert(first);
                        end.get_or_insert(last);
                    }
                    let mut size = i64::from(n.rect[axis + 2]);
                    if let (Some(l), Some(r)) = (start, end) {
                        size = (r - l).max(0);
                    }
                    let pos = if let Some(l) = start {
                        l
                    } else if let Some(r) = end {
                        r - size
                    } else if n.rules[13] != 0 || n.rules[14 + axis] != 0 {
                        origin + (outer - size) / 2
                    } else if axis == 0 && rtl {
                        last - size
                    } else {
                        first
                    };
                    ensure!(
                        (pos - origin).abs() <= 16384 && size <= 16384,
                        "相對版面尺寸或位置超限"
                    );
                    nodes[i].rect[axis] = pos as u32;
                    nodes[i].rect[axis + 2] = size as u32;
                }
                for &next in &edges[i] {
                    incoming[next] -= 1;
                    if incoming[next] == 0 {
                        queue.push(next);
                    }
                }
            }
            ensure!(incoming.iter().all(|&n| n == 0), "相對版面規則形成循環");
        }
        ensure!(
            nodes
                .iter()
                .all(|n| n.rect[2].saturating_mul(n.rect[3]) <= 4194304),
            "相對版面子檢視畫布過大"
        );
        Ok(ids
            .into_iter()
            .zip(nodes.into_iter().map(|n| n.rect))
            .collect())
    }
}
