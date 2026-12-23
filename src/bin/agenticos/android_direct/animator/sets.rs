//! 在動畫縮放為零的工作階段，仍保留相依順序、整體時長及手動定位。
use super::*;
pub(super) const SET: &str = "Landroid/animation/AnimatorSet;";
pub(super) const BUILDER: &str = "Landroid/animation/AnimatorSet$Builder;";
#[derive(Default, Clone)]
pub(super) struct Group {
    nodes: Vec<u32>,
    // 先行動畫、後續動畫，及後續動畫是否與前者同時開始。
    edges: Vec<(u32, u32, bool)>,
    waits: HashMap<u32, u64>,
}

impl App {
    fn group_member(&mut self, set: u32, child: u32) -> Result<()> {
        if child == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "子動畫不可為空");
        }
        ensure!(
            self.animators.contains_key(&child) && self.is_type(child, BASE)?,
            "未建立的子動畫"
        );
        if self.animators[&set]
            .group
            .as_ref()
            .unwrap()
            .nodes
            .contains(&child)
        {
            return Ok(());
        }
        let mut stack = vec![child];
        let mut seen = std::collections::HashSet::new();
        while let Some(id) = stack.pop() {
            if id == set {
                return self.exception("Ljava/lang/IllegalArgumentException;", "動畫不可包含自己");
            }
            if seen.insert(id)
                && let Some(group) = &self.animators[&id].group
            {
                stack.extend_from_slice(&group.nodes);
            }
            ensure!(seen.len() <= 4096, "動畫集合過大");
        }
        self.charge(32)?;
        let group = self
            .animators
            .get_mut(&set)
            .unwrap()
            .group
            .as_mut()
            .unwrap();
        ensure!(group.nodes.len() < 1024, "子動畫過多");
        group.nodes.push(child);
        Ok(())
    }
    fn precedes(&mut self, set: u32, first: u32, next: u32, together: bool) -> Result<()> {
        if first == next {
            return Ok(());
        }
        let group = self
            .animators
            .get_mut(&set)
            .unwrap()
            .group
            .as_mut()
            .unwrap();
        if !group.edges.contains(&(first, next, together)) {
            ensure!(group.edges.len() < 4096, "動畫相依關係過多");
            group.edges.push((first, next, together));
            self.charge(16)?;
        }
        Ok(())
    }
    pub(super) fn group_builder(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少動畫建構器")?;
        let (set, anchor) = (self.obj(id)?.listener, self.obj(id)?.id);
        ensure!(
            self.animators.get(&set).is_some_and(|s| s.group.is_some()),
            "無效的動畫建構器"
        );
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("after", "(J)Landroid/animation/AnimatorSet$Builder;", [_, _]) => {
                let wait = api::pair(tail, 0)? as i64;
                if wait < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "負的動畫等待時間");
                }
                let group = self
                    .animators
                    .get_mut(&set)
                    .unwrap()
                    .group
                    .as_mut()
                    .unwrap();
                let current = group.waits.entry(anchor).or_default();
                *current = (*current).max(wait as u64);
            }
            (
                op @ ("before" | "after" | "with"),
                "(Landroid/animation/Animator;)Landroid/animation/AnimatorSet$Builder;",
                [child],
            ) => {
                self.group_member(set, *child)?;
                if op == "after" {
                    self.precedes(set, *child, anchor, false)?;
                } else {
                    self.precedes(set, anchor, *child, op == "with")?;
                }
            }
            _ => bail!("未支援此動畫建構操作"),
        }
        Ok(u64::from(id))
    }
    // 避免在回呼中持有可變參照。計畫以子動畫的最早開始時間排序。
    fn group_plan(
        &mut self,
        id: u32,
        depth: usize,
        budget: &mut usize,
    ) -> Result<(Vec<(u32, u64, u64)>, u64)> {
        ensure!(depth < 32, "動畫集合巢狀過深");
        let state = &self.animators[&id];
        let group = state.group.as_ref().unwrap().clone();
        let duration = state.duration;
        let interpolator = state.interpolator;
        *budget = budget
            .checked_sub(group.nodes.len())
            .context("動畫組合過多")?;
        let mut end = HashMap::<u32, (u64, u64)>::new();
        let mut plan = Vec::new();
        let mut total = 0;
        for &child in &group.nodes {
            let s = self.animators.get_mut(&child).unwrap();
            if duration >= 0 {
                s.duration = duration
            }
            if interpolator != 0 {
                s.interpolator = interpolator
            }
        }
        let mut deps: HashMap<u32, Vec<(u32, bool)>> = HashMap::new();
        for (a, b, same) in group.edges {
            deps.entry(b).or_default().push((a, same));
        }
        while plan.len() < group.nodes.len() {
            let before = plan.len();
            for &child in &group.nodes {
                if end.contains_key(&child) {
                    continue;
                }
                let mut start = group.waits.get(&child).copied().unwrap_or(0);
                let mut ready = true;
                if let Some(list) = deps.get(&child) {
                    for &(parent, same) in list {
                        let Some(&(a, b)) = end.get(&parent) else {
                            ready = false;
                            break;
                        };
                        start = start.max(if same { a } else { b });
                    }
                }
                if !ready {
                    continue;
                }
                let s = &self.animators[&child];
                let delay = s.delay as u64;
                let len = if s.group.is_some() {
                    self.group_plan(child, depth + 1, budget)?.1
                } else if s.repeats < 0 {
                    u64::MAX
                } else {
                    s.duration.saturating_mul(i64::from(s.repeats) + 1) as u64
                };
                let stop = start.saturating_add(delay).saturating_add(len);
                total = total.max(stop);
                end.insert(child, (start, stop));
                plan.push((child, start, stop));
            }
            if before == plan.len() {
                return Ok((plan, u64::MAX));
            }
        }
        plan.sort_by_key(|&(_, start, _)| start);
        Ok((plan, total))
    }
    pub(super) fn group_command(
        &mut self,
        m: &Member,
        id: u32,
        rest: &[u32],
    ) -> Result<Option<u64>> {
        let result = match (m.name.as_str(), m.sig.as_str(), rest) {
            ("getChildAnimations", "()Ljava/util/ArrayList;", []) => {
                let list = self.named("Ljava/util/ArrayList;", "")?;
                let nodes = self.animators[&id].group.as_ref().unwrap().nodes.clone();
                self.charge(nodes.len() * 4)?;
                self.obj_mut(list)?.items = nodes;
                u64::from(list)
            }
            (
                "play",
                "(Landroid/animation/Animator;)Landroid/animation/AnimatorSet$Builder;",
                [child],
            ) => {
                if *child == 0 {
                    return Ok(Some(0));
                }
                self.group_member(id, *child)?;
                let handle = self.named(BUILDER, "")?;
                self.obj_mut(handle)?.listener = id;
                self.obj_mut(handle)?.id = *child;
                u64::from(handle)
            }
            (
                op @ ("playTogether" | "playSequentially"),
                "([Landroid/animation/Animator;)V"
                | "(Ljava/util/List;)V"
                | "(Ljava/util/Collection;)V",
                [source],
            ) => {
                if *source == 0 {
                    return Ok(Some(0));
                }
                let array = if m.sig.starts_with("([") {
                    *source
                } else {
                    self.invoke(
                        &Member::new("Ljava/util/Collection;", "toArray", "()[Ljava/lang/Object;"),
                        &[*source],
                        0x72,
                    )? as u32
                };
                let children = self.obj(array)?.items.clone();
                ensure!(children.len() <= 1024, "子動畫過多");
                for &child in &children {
                    self.group_member(id, child)?;
                }
                for pair in children.windows(2) {
                    if op == "playTogether" {
                        self.precedes(id, children[0], pair[1], true)?;
                    } else {
                        self.precedes(id, pair[0], pair[1], false)?;
                    }
                }
                0
            }
            ("getTotalDuration", "()J", []) => {
                let (_, total) = self.group_plan(id, 0, &mut 4096)?;
                total.saturating_add(self.animators[&id].delay as u64)
            }
            ("setCurrentPlayTime", "(J)V", [_, _]) => {
                let time = api::pair(rest, 0)?;
                let (plan, total) = self.group_plan(id, 0, &mut 4096)?;
                if time > total || time > i64::MAX as u64 {
                    return self.exception(
                        "Ljava/lang/UnsupportedOperationException;",
                        "動畫定位超出範圍",
                    );
                }
                self.animators.get_mut(&id).unwrap().elapsed = time;
                // 往回定位時，先還原尚未開始的屬性，再讓已開始的屬性覆寫。
                for &(child, start, end) in plan
                    .iter()
                    .rev()
                    .filter(|x| x.1 > time)
                    .chain(plan.iter().filter(|x| x.1 <= time))
                {
                    let local = time
                        .min(end)
                        .saturating_sub(start)
                        .saturating_sub(self.animators[&child].delay as u64);
                    self.animator_api(
                        &Member::new(BASE, "setCurrentPlayTime", "(J)V"),
                        &[child, local as u32, (local >> 32) as u32],
                    )?;
                }
                0
            }
            ("setTarget", "(Ljava/lang/Object;)V", [target]) => {
                self.group_plan(id, 0, &mut 4096)?;
                let children = self.animators[&id].group.as_ref().unwrap().nodes.clone();
                for child in children {
                    let ty = self.obj(child)?.ty.clone();
                    if matches!(ty.as_str(), SET | OBJECT) {
                        self.animator_api(
                            &Member::new(&ty, "setTarget", "(Ljava/lang/Object;)V"),
                            &[child, *target],
                        )?;
                    }
                }
                0
            }
            _ => return Ok(None),
        };
        Ok(Some(result))
    }

    pub(super) fn group_frame(&mut self, id: u32, finish: bool, cancel: bool) -> Result<()> {
        let (mut plan, total) = self.group_plan(id, 0, &mut 4096)?;
        let token = self.animators[&id].generation;
        let reverse = self.animators[&id].backwards;
        if reverse {
            plan.reverse();
        }
        for (child, start, end) in plan {
            if self.animators[&id].generation != token {
                break;
            }
            if !finish && (if reverse { end != total } else { start != 0 }) {
                continue;
            }
            if !cancel && !self.animators[&child].started {
                let state = self.animators.get_mut(&child).unwrap();
                state.started = true;
                state.paused = false;
                state.generation += 1;
                state.backwards = reverse;
                state.elapsed = 0;
                let stamp = state.generation;
                self.animator_event(child, "onAnimationStart")?;
                if self.animators[&child].generation != stamp
                    || self.animators[&id].generation != token
                {
                    continue;
                }
                if self.animators[&child].group.is_some() {
                    self.group_frame(child, false, false)?;
                } else {
                    self.animate_value(child, if reverse { 1. } else { 0. })?;
                }
            }
            if finish && self.animators[&id].generation == token {
                self.finish_animator(child, self.animators[&child].generation, cancel)?;
            }
        }
        if finish && !cancel && self.animators[&id].generation == token {
            self.animators.get_mut(&id).unwrap().elapsed = total;
        }
        Ok(())
    }
}
