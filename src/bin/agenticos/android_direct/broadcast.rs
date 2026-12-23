//! 工作階段內的動態廣播。登記與派送時各自複製篩選條件與 Intent。
use super::*;
pub(super) const FILTER: &str = "Landroid/content/IntentFilter;";
pub(super) const AUTHORITY: &str = "Landroid/content/IntentFilter$AuthorityEntry;";
pub(super) const PATTERN: &str = "Landroid/os/PatternMatcher;";
const RECEIVER: &str = "Landroid/content/BroadcastReceiver;";

#[derive(Clone, Default)]
struct Filter {
    priority: i32,
    actions: Vec<u32>,
    categories: Vec<u32>,
    schemes: Vec<u32>,
    authorities: Vec<u32>,
    paths: Vec<u32>,
    parts: Vec<u32>,
    types: Vec<u32>,
}
impl Filter {
    fn bytes(&self) -> usize {
        (self.actions.len()
            + self.categories.len()
            + self.schemes.len()
            + self.authorities.len()
            + self.paths.len()
            + self.parts.len()
            + self.types.len())
            * 4
            + 128
    }
}
struct Registration {
    context: u32,
    receiver: u32,
    handler: u32,
    permission: u32,
    token: u32,
    filter: Filter,
}
#[derive(Clone, Copy, Default)]
struct BroadcastResult {
    code: u32,
    data: u32,
    extras: u32,
    aborted: bool,
}
struct Delivery {
    targets: Vec<(u32, u32)>,
    intent: u32,
    context: u32,
    receiver: u32,
    handler: u32,
    result: BroadcastResult,
}
#[derive(Default)]
pub(super) struct State {
    ordered: HashMap<u32, Delivery>,
    active: HashMap<u32, BroadcastResult>,
    filters: HashMap<u32, Filter>,
    registrations: Vec<Registration>,
    token: u32,
}
impl App {
    fn filter_get(&self, id: u32) -> Result<&Filter> {
        self.services
            .broadcast
            .filters
            .get(&id)
            .context("未初始化的 IntentFilter")
    }
    fn unmatched_category(&self, f: &Filter, set: u32) -> Result<u32> {
        if set == 0 {
            return Ok(0);
        }
        Ok(self
            .obj(set)?
            .items
            .iter()
            .copied()
            .find(|&category| !f.categories.iter().any(|&c| self.equal(category, c)))
            .unwrap_or(0))
    }
    fn filter_pattern(&self, id: u32) -> Result<uri::PathSpec> {
        let item = self.obj(id)?;
        uri::PathSpec::from_pattern(item.text.clone(), item.scalar as u32)
    }
    fn filter_data(&self, f: &Filter, q: &uri::QueryData) -> Result<i32> {
        let mut data = uri::DataFilter::default();
        for &id in &f.schemes {
            data.scheme(self.text(id)?)
        }
        for &id in &f.types {
            data.mime(self.text(id)?)
        }
        for &id in &f.authorities {
            let item = self.obj(id)?;
            data.authority(&item.text, item.scalar as i32)
        }
        for (list, specific) in [(&f.paths, false), (&f.parts, true)] {
            for &id in list {
                data.add_pattern(self.filter_pattern(id)?, specific);
            }
        }
        Ok(data.score(q))
    }
    pub(super) fn intent_filter(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, a) = args.split_first().context("缺少 IntentFilter")?;
        let name = m.name.as_str();
        if matches!(m.owner.as_str(), AUTHORITY | PATTERN) {
            let item = self.obj(id)?;
            return match name {
                "getHost" | "getPath" => self.string(&item.text.clone()),
                "match" if m.owner == PATTERN && a.len() == 1 => {
                    Ok((a[0] != 0 && self.filter_pattern(id)?.matches(&self.text(a[0])?)).into())
                }
                "getPort" | "getType" => Ok(item.scalar as u32),
                _ => bail!("未支援的廣播資料條件方法"),
            };
        }
        match (name, m.sig.as_str(), a) {
            ("<init>", "()V", [])
            | ("<init>", "(Ljava/lang/String;)V", [_])
            | ("<init>", "(Landroid/content/IntentFilter;)V", [_]) => {
                let f = match a {
                    [other] if m.sig == "(Landroid/content/IntentFilter;)V" => {
                        self.filter_get(*other)?.clone()
                    }
                    [action] => Filter {
                        actions: vec![*action],
                        ..Default::default()
                    },
                    _ => Filter::default(),
                };
                self.charge(f.bytes())?;
                self.services.broadcast.filters.insert(id, f);
                return Ok(0);
            }
            ("getPriority", "()I", []) => return Ok(self.filter_get(id)?.priority as u32),
            ("setPriority", "(I)V", [priority]) => {
                self.services
                    .broadcast
                    .filters
                    .get_mut(&id)
                    .context("未初始化篩選器")?
                    .priority = *priority as i32;
                return Ok(0);
            }
            ("addDataAuthority", "(Ljava/lang/String;Ljava/lang/String;)V", [key, value])
            | (
                "addDataPath" | "addDataSchemeSpecificPart",
                "(Ljava/lang/String;I)V",
                [key, value],
            ) => {
                if *key == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少篩選內容");
                }
                let authority = name == "addDataAuthority";
                let val = if !authority {
                    ensure!(*value <= 2, "未支援此路徑樣式");
                    *value
                } else if *value == 0 {
                    u32::MAX
                } else {
                    let Ok(port) = self.text(*value)?.parse::<i32>() else {
                        return self.exception("Ljava/lang/NumberFormatException;", "連接埠無效");
                    };
                    port as u32
                };
                let entry = self.named(
                    if authority { AUTHORITY } else { PATTERN },
                    &self.text(*key)?,
                )?;
                self.obj_mut(entry)?.scalar = val as u64;
                self.charge(4)?;
                let f = self
                    .services
                    .broadcast
                    .filters
                    .get_mut(&id)
                    .context("未建立篩選器")?;
                let items = match name {
                    "addDataAuthority" => &mut f.authorities,
                    "addDataSchemeSpecificPart" => &mut f.parts,
                    _ => &mut f.paths,
                };
                ensure!(items.len() < 1024, "廣播篩選條件過多");
                items.push(entry);
                return Ok(0);
            }
            (
                "matchData",
                "(Ljava/lang/String;Ljava/lang/String;Landroid/net/Uri;)I",
                [mime, scheme, uri],
            ) => {
                let value = |i: u32| -> Result<Option<&str>> {
                    Ok(if i == 0 {
                        None
                    } else {
                        Some(&self.obj(i)?.text)
                    })
                };
                let mut q = uri::QueryData::new(value(*uri)?, value(*mime)?);
                q.scheme = value(*scheme)?.unwrap_or_default().into();
                return Ok(self.filter_data(self.filter_get(id)?, &q)? as u32);
            }
            ("matchCategories", "(Ljava/util/Set;)Ljava/lang/String;", [set]) => {
                return self.unmatched_category(self.filter_get(id)?, *set);
            }
            _ => (),
        }
        let f = self.filter_get(id)?;
        let list = match name {
            "actionsIterator" | "addAction" | "countActions" | "hasAction" | "matchAction"
            | "getAction" => &f.actions,
            "categoriesIterator" | "addCategory" | "countCategories" | "hasCategory"
            | "getCategory" => &f.categories,
            "schemesIterator" | "addDataScheme" | "countDataSchemes" | "hasDataScheme"
            | "getDataScheme" => &f.schemes,
            "authoritiesIterator" | "countDataAuthorities" | "getDataAuthority" => &f.authorities,
            "pathsIterator" | "countDataPaths" | "getDataPath" | "hasDataPath" => &f.paths,
            "schemeSpecificPartsIterator"
            | "countDataSchemeSpecificParts"
            | "getDataSchemeSpecificPart"
            | "hasDataSchemeSpecificPart" => &f.parts,
            "typesIterator" | "countDataTypes" | "getDataType" | "addDataType" => &f.types,
            _ => bail!("尚未支援此廣播篩選操作"),
        };
        match (m.sig.as_str(), a) {
            ("()I", []) => Ok(list.len() as u32),
            ("()Ljava/util/Iterator;", []) => {
                if list.is_empty() && name != "actionsIterator" {
                    return Ok(0);
                }
                let items = list.clone();
                self.charge(items.len() * 4)?;
                let copy = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(copy)?.items = items;
                self.new_list_iterator(copy, 0)
            }
            (
                "(I)Ljava/lang/String;"
                | "(I)Landroid/content/IntentFilter$AuthorityEntry;"
                | "(I)Landroid/os/PatternMatcher;",
                [i],
            ) => {
                if let Some(&value) = list.get(*i as usize) {
                    Ok(value)
                } else {
                    self.exception("Ljava/lang/IndexOutOfBoundsException;", "篩選索引超出範圍")
                }
            }
            ("(Ljava/lang/String;)Z", [s])
                if matches!(name, "hasDataPath" | "hasDataSchemeSpecificPart") =>
            {
                if *s != 0 {
                    let value = self.text(*s)?;
                    for &entry in list {
                        if self.filter_pattern(entry)?.matches(&value) {
                            return Ok(1);
                        }
                    }
                }
                Ok(0)
            }
            ("(Ljava/lang/String;)Z", [s]) => Ok(list.iter().any(|&x| self.equal(*s, x)).into()),
            ("(Ljava/lang/String;)V", [s]) => {
                if *s == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "篩選內容為空");
                }
                if !list.iter().any(|&x| self.equal(*s, x)) {
                    ensure!(list.len() < 1024, "廣播篩選條件過多");
                    self.charge(4)?;
                    let f = self.services.broadcast.filters.get_mut(&id).unwrap();
                    match name {
                        "addAction" => f.actions.push(*s),
                        "addCategory" => f.categories.push(*s),
                        "addDataScheme" => f.schemes.push(*s),
                        "addDataType" => f.types.push(*s),
                        _ => bail!("篩選操作無效"),
                    }
                }
                Ok(0)
            }
            _ => bail!("未支援的篩選參數"),
        }
    }
    pub(super) fn broadcast_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&context, a) = args.split_first().context("缺少環境")?;
        match (m.name.as_str(), a) {
            ("registerReceiver", [receiver, filter, rest @ ..]) => {
                let (permission, handler) = match rest {
                    [] | [_] => (0, 0),
                    [p, h] | [p, h, _] => (*p, *h),
                    _ => bail!("廣播登記參數錯誤"),
                };
                if *receiver == 0 {
                    return Ok(0);
                }
                if permission != 0 {
                    ensure!(
                        self.obj(permission)?.ty == "Ljava/lang/String;",
                        "廣播權限應為字串"
                    );
                }
                let filter = self.filter_get(*filter)?.clone();
                self.charge(filter.bytes() + 24)?;
                let state = &mut self.services.broadcast;
                ensure!(state.registrations.len() < 1024, "接收器過多");
                state.token = state.token.checked_add(1).context("接收器編號耗盡")?;
                state.registrations.push(Registration {
                    context,
                    receiver: *receiver,
                    permission,
                    filter,
                    handler,
                    token: state.token,
                });
                // 本地沒有保留的系統廣播。
                Ok(0)
            }
            ("unregisterReceiver", [receiver]) => {
                let entries = &mut self.services.broadcast.registrations;
                let n = entries.len();
                entries.retain(|e| e.context != context || e.receiver != *receiver);
                if n == entries.len() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "接收器未登記");
                }
                Ok(0)
            }
            ("sendOrderedBroadcast", [intent, _, rest @ ..]) => {
                let (receiver, handler, code, data, extras) = match rest {
                    [] => (0, 0, 0, 0, 0),
                    [r, h, c, d, e] => (*r, *h, *c, *d, *e),
                    _ => bail!("有序廣播參數無效"),
                };
                let mut targets = self.broadcast_targets(intent, a.get(1), true)?;
                targets.reverse();
                self.charge(64 + targets.len() * 8)?;
                let intent = self.copy_intent(*intent)?;
                self.queue_ordered(Delivery {
                    targets,
                    intent,
                    context,
                    receiver,
                    handler,
                    result: BroadcastResult {
                        code,
                        data,
                        extras,
                        aborted: false,
                    },
                })?;
                Ok(0)
            }
            ("sendBroadcast", [intent] | [intent, _] | [intent, _, _]) => {
                let targets = self.broadcast_targets(intent, a.get(1), false)?;
                for (handler, token) in targets {
                    let copy = self.copy_intent(*intent)?;
                    self.enqueue_main(concurrent::Task::Broadcast(handler, token, copy), 0, false)?;
                }
                Ok(0)
            }
            _ => bail!("尚未支援此廣播操作"),
        }
    }
    fn broadcast_targets(
        &self,
        intent: &u32,
        permission: Option<&u32>,
        ordered: bool,
    ) -> Result<Vec<(u32, u32)>> {
        // 只在本套件的動態登記中派送，發送方和接收方的要求分別比對已授予的權限。
        if let Some(&permission) = permission
            && permission != 0
            && !self.local_permission(&self.obj(permission)?.text)
        {
            return Ok(Vec::new());
        }
        let data = self.intent(*intent)?;
        if data.component != 0
            || data.package != 0
                && self.package.metadata["package"].as_str()
                    != Some(self.obj(data.package)?.text.as_str())
        {
            return Ok(Vec::new());
        }
        let query = uri::QueryData::new(
            if data.uri == 0 {
                None
            } else {
                Some(&self.obj(data.uri)?.text)
            },
            if data.mime == 0 {
                None
            } else {
                Some(&self.obj(data.mime)?.text)
            },
        );
        let mut targets = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for entry in &self.services.broadcast.registrations {
            if entry.permission != 0 && !self.local_permission(&self.obj(entry.permission)?.text) {
                continue;
            }
            let f = &entry.filter;
            if !f.actions.iter().any(|&s| self.equal(s, data.action))
                || self.unmatched_category(f, data.categories)? != 0
            {
                continue;
            }
            if self.filter_data(f, &query)? < 0 {
                continue;
            }
            if seen.insert((entry.context, entry.receiver)) {
                targets.push((entry.filter.priority, entry.handler, entry.token))
            }
        }
        if ordered {
            targets.sort_by_key(|t| std::cmp::Reverse(t.0));
        }
        Ok(targets
            .into_iter()
            .map(|(_, handler, token)| (handler, token))
            .collect())
    }
    fn queue_ordered(&mut self, mut job: Delivery) -> Result<()> {
        if job.result.aborted {
            job.targets.clear();
        }
        let handler = match job.targets.last() {
            Some((handler, _)) => *handler,
            None if job.receiver == 0 => return Ok(()),
            None => job.handler,
        };
        let state = &mut self.services.broadcast;
        ensure!(state.ordered.len() < 1024, "有序廣播過多");
        state.token = state.token.checked_add(1).context("廣播編號耗盡")?;
        let ticket = state.token;
        state.ordered.insert(ticket, job);
        self.enqueue_main(concurrent::Task::Ordered(handler, ticket), 0, false)?;
        Ok(())
    }
    pub(super) fn deliver_ordered(&mut self, ticket: u32) -> Result<()> {
        let Some(mut job) = self.services.broadcast.ordered.remove(&ticket) else {
            return Ok(());
        };
        let (receiver, context) = if let Some((_, token)) = job.targets.pop() {
            let Some(entry) = self
                .services
                .broadcast
                .registrations
                .iter()
                .find(|r| r.token == token)
            else {
                return self.queue_ordered(job);
            };
            (entry.receiver, entry.context)
        } else {
            (std::mem::take(&mut job.receiver), job.context)
        };
        let intent = self.copy_intent(job.intent)?;
        let previous = self.services.broadcast.active.insert(receiver, job.result);
        let r = self.invoke(
            &Member::new(
                RECEIVER,
                "onReceive",
                "(Landroid/content/Context;Landroid/content/Intent;)V",
            ),
            &[receiver, context, intent],
            0x6e,
        );
        job.result = self
            .services
            .broadcast
            .active
            .remove(&receiver)
            .context("廣播狀態遺失")?;
        if let Some(saved) = previous {
            self.services.broadcast.active.insert(receiver, saved);
        }
        r?;
        self.queue_ordered(job)
    }
    pub(super) fn receiver_result(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&receiver, args) = args.split_first().context("缺少廣播接收者")?;
        let mut result = self
            .services
            .broadcast
            .active
            .get(&receiver)
            .copied()
            .unwrap_or_default();
        let active = self.services.broadcast.active.contains_key(&receiver);
        match (m.name.as_str(), args) {
            ("isOrderedBroadcast", []) => return Ok(active.into()),
            ("isInitialStickyBroadcast", []) => return Ok(0),
            ("getAbortBroadcast", []) => return Ok(result.aborted.into()),
            ("getResultCode", []) => return Ok(result.code),
            ("getResultData", []) => return Ok(result.data),
            ("getResultExtras", [create]) => {
                if result.extras == 0 && *create != 0 {
                    result.extras = self.named(bundle::BUNDLE, "")?;
                }
                if active {
                    self.services.broadcast.active.insert(receiver, result);
                }
                return Ok(result.extras);
            }
            ("setResultCode", [n]) => result.code = *n,
            ("setResultData", [data]) => result.data = *data,
            ("setResultExtras", [extras]) => result.extras = *extras,
            ("setResult", [n, data, extras]) => {
                result.code = *n;
                result.data = *data;
                result.extras = *extras;
            }
            ("abortBroadcast", []) => result.aborted = true,
            ("clearAbortBroadcast", []) => result.aborted = false,
            _ => bail!("未支援的廣播結果操作"),
        }
        if active {
            self.services.broadcast.active.insert(receiver, result);
        } else if m.name != "clearAbortBroadcast" {
            return self.exception("Ljava/lang/IllegalStateException;", "不在有序廣播中");
        }
        Ok(0)
    }
    pub(super) fn receive_broadcast(&mut self, token: u32, intent: u32) -> Result<()> {
        if let Some(entry) = self
            .services
            .broadcast
            .registrations
            .iter()
            .find(|e| e.token == token)
        {
            self.invoke(
                &Member::new(
                    RECEIVER,
                    "onReceive",
                    "(Landroid/content/Context;Landroid/content/Intent;)V",
                ),
                &[entry.receiver, entry.context, intent],
                0x6e,
            )?;
        }
        Ok(())
    }
}
