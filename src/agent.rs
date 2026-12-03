use crate::{
    apps, fault,
    responses::Model,
    store::{Desktop, Observation, Store},
    wire::Wire,
};
use anyhow::{Result, bail, ensure};
use chrono::Local;
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, BTreeSet};
use uuid::Uuid;
#[path = "cli.rs"]
mod cli;
#[path = "tool_retrieval.rs"]
mod retrieval;

pub(crate) const DESIGN: &str = "Design a declarative AgenticOS app. Pass manifest as a JSON string. It has format=1, a positive integer revision (default 1, increase it when updating an app), a lowercase ASCII id, name={en,zh-TW,ja,ko}, fields and actions (up to 12 each; use empty lists for graphical apps). A view can be {type:web,html,script} or {type:vulkan,vertices}. Link the local script with <script src=/app.js></script>. Web views inherit AgenticOS controls. Group related settings or content in an article with class aos-card and a localized heading. For additional information, place details as the last child with a localized summary (Details or 詳細內容) as its first child. For navigation, use a descriptive link in the card footer. Use the aos-primary class for the main button and a labelled progress element without a value while searching or loading. Use the system --aos-accent and --aos-selection colors for custom states. Each vertex is [x,y,z,r,g,b], XY from -1 to 1, depth/RGB from 0 to 1, in groups of three. Fields have id, kind (number/text/list), label={en,zh-TW,ja,ko}. Actions have id, label={en,zh-TW,ja,ko}, target (field id), op, and a string value. Number supports add/set/clear, text set/clear, list append/pop/clear. Use $input or a literal, and an empty string for clear/pop. Design adds the package to the library. Install it if requested.";
#[derive(Clone)]
pub struct Tool {
    name: String,
    namespace: &'static str,
    description: String,
    params: BTreeMap<String, Vec<String>>,
}
impl Tool {
    pub(crate) fn name(&self) -> &str {
        &self.name
    }
    fn new(ns: &'static str, name: &str, description: &str, keys: &[&str]) -> Self {
        Self {
            name: name.into(),
            namespace: ns,
            description: description.into(),
            params: keys.iter().map(|k| (k.to_string(), vec![])).collect(),
        }
    }
    fn schema(&self) -> Value {
        let properties: BTreeMap<_, _> = self
            .params
            .iter()
            .map(|(k, options)| {
                let mut spec = json!({"type":"string"});
                if !options.is_empty() {
                    spec["enum"] = json!(options);
                }
                (k, spec)
            })
            .collect();
        json!({
            "type": "function", "name": self.name, "description": self.description, "strict": true,
            "parameters": {
                "type": "object",
                "properties": properties,
                "required": self.params.keys().collect::<Vec<_>>(),
                "additionalProperties": false
            }
        })
    }
    fn accepts(&self, args: &BTreeMap<String, String>) -> bool {
        self.params.len() == args.len()
            && self.params.iter().all(|(k, options)| {
                args.get(k)
                    .is_some_and(|v| options.is_empty() || options.contains(v))
            })
    }
}
pub fn kernel_tools(manifest: &str) -> Result<Vec<Tool>> {
    let mut seen = BTreeSet::new();
    let mut tools = vec![];
    for line in manifest.lines() {
        let parts: Vec<_> = line.split('\t').collect();
        ensure!(
            parts.len() == 3
                && apps::valid_id(parts[0])
                && seen.insert(parts[0])
                && !parts[2].is_empty(),
            "invalid_kernel_catalog"
        );
        let params: Vec<_> = parts[1].split_whitespace().collect();
        ensure!(
            params.iter().all(|p| matches!(*p, "path" | "content")),
            "invalid_kernel_parameter"
        );
        tools.push(Tool::new("system", parts[0], parts[2], &params));
    }
    ensure!(!tools.is_empty(), "invalid_kernel_catalog");
    Ok(tools)
}
fn desktop_tools() -> Vec<Tool> {
    let make = |name, description, keys: &[&str]| Tool::new("desktop", name, description, keys);
    let mut lang = make(
        "set_language",
        "Change the system interface language only when the user asks to change that setting. A request for a particular reply or translation language applies to the answer alone.",
        &["language"],
    );
    lang.params.insert(
        "language".into(),
        crate::LANGUAGES.into_iter().map(str::to_owned).collect(),
    );
    vec![
        lang,
        make(
            "find_tools",
            "Search the complete tool catalog by task, keyword, or CLI name. Matching tools and their argument schemas become available on the next round.",
            &["query"],
        ),
        make(
            "system_info",
            "Read running guest kernel and framebuffer information.",
            &[],
        ),
        make("local_time", "Read the local date and UTC offset.", &[]),
        make(
            "get_weather",
            "Look up live weather conditions and a seven-day forecast for the requested city. Use its conventional English spelling or romanization in location and an ISO two-letter country_code if known (otherwise empty). Ask for the city when missing. If candidates are returned, use id:<number> for the matching candidate, asking the user if ambiguous. Report the resolved place, local time and source Open-Meteo. Interpret weather_code as WMO codes.",
            &["location", "country_code"],
        ),
        make(
            "list_apps",
            "List app IDs and their installation status.",
            &[],
        ),
        make(
            "create_plan",
            "Create a durable multi-step plan when the user asks to plan or start a long task. The user can review and run it in Plans.",
            &["goal"],
        ),
        make("design_app", DESIGN, &["manifest"]),
        make("install_app", "Install a package when requested.", &["id"]),
        make(
            "uninstall_app",
            "Uninstall a package when requested, retaining its saved app data.",
            &["id"],
        ),
    ]
}
fn change_desktop(name: &str, args: &BTreeMap<String, String>, d: &mut Desktop) -> Result<Value> {
    let result = match name {
        "create_plan" => {
            let p = crate::plans::Plan::new(&args["goal"], &d.current, &d.language, false)?;
            let result = json!({"plan":p.id,"state":"drafting"});
            d.plans.push(p);
            result
        }
        "set_language" => {
            d.language = args["language"].clone();
            json!({"language": d.language})
        }
        "build_native_app" => crate::native_apps::build(
            d,
            &args["id"],
            &args["language"],
            &args["name_en"],
            &args["name_zh"],
            &args["source"],
        )?,
        "design_app" => {
            let manifest = apps::parse(&args["manifest"])?;
            json!({"package": d.design(manifest)?})
        }
        "install_app" | "uninstall_app" => {
            let installed = name == "install_app";
            d.install(&args["id"], installed)?;
            json!({"id": args["id"], "installed": installed})
        }
        _ => bail!("unsupported_tool_or_arguments"),
    };
    Ok(result)
}
#[derive(Deserialize, PartialEq, Eq)]
struct Call {
    name: String,
    #[serde(default)]
    namespace: String,
    call_id: String,
    #[serde(deserialize_with = "call_arguments")]
    arguments: BTreeMap<String, String>,
}

fn call_arguments<'de, D: serde::Deserializer<'de>>(
    deserializer: D,
) -> std::result::Result<BTreeMap<String, String>, D::Error> {
    let text = <&str>::deserialize(deserializer)?;
    serde_json::from_str(text).map_err(serde::de::Error::custom)
}

const MAX_TOOL_ROUNDS: usize = 6;
const MAX_CALLS_PER_ROUND: usize = 8;
const MAX_PROTOCOL_REPAIRS: usize = 2;

fn tool_batch(items: Vec<Value>) -> std::result::Result<(Vec<Value>, Vec<Call>), &'static str> {
    let mut items_for_history = Vec::with_capacity(items.len());
    let mut calls: Vec<Call> = Vec::new();
    let mut received_calls = 0;
    for item in items {
        if item["type"] == "function_call" {
            received_calls += 1;
            if received_calls > MAX_CALLS_PER_ROUND {
                return Err("A batch may contain at most eight tool calls.");
            }
            let call = Call::deserialize(&item)
                .map_err(|_| "A tool call had invalid fields or arguments. Supply a JSON object with string values matching the tool schema.")?;
            if call.call_id.trim().is_empty() {
                return Err("Each tool call needs a nonempty call ID.");
            }
            if let Some(previous) = calls.iter().find(|prev| prev.call_id == call.call_id) {
                if previous != &call {
                    return Err("Each different tool invocation needs a distinct call ID.");
                }
                continue;
            }
            calls.push(call);
        }
        items_for_history.push(item);
    }
    Ok((items_for_history, calls))
}

pub struct Agent<'a> {
    store: &'a mut Store,
    wire: &'a mut Wire,
    device: &'a Value,
    tools: BTreeMap<String, Tool>,
    available: cli::Availability,
    revealed: BTreeSet<String>,
    run: String,
    thread: String,
    temporary: Option<std::time::Instant>,
    private_calls: Vec<Observation>,
}
impl<'a> Agent<'a> {
    pub fn new(
        store: &'a mut Store,
        wire: &'a mut Wire,
        device: &'a Value,
        kernel: &[Tool],
    ) -> Self {
        let mut tools = BTreeMap::new();
        if cfg!(target_os = "linux") && device["kernel"].as_str() == Some("Linux") {
            let hardware = Tool::new(
                "desktop",
                "list_hardware",
                "List devices visible to this Linux system, including bus, hardware and firmware revisions, bound driver and its version when available. filter is a case-insensitive substring (empty for all). Page 1 refreshes the list. Follow next_page with the same filter to browse that snapshot.",
                &["filter", "page"],
            );
            tools.insert(hardware.name.clone(), hardware);
        }
        if crate::native_apps::available() {
            let build = Tool::new(
                "desktop",
                "build_native_app",
                "Build a native AgenticOS app on this device. language is c, cpp (C++20), or rust. Provide a single source file with a main entry. The app reads one line from stdin and returns display text on stdout when Run is tapped. A native app can present WebView or Vulkan content by printing AGENTICOS/VIEW/1 on the first line followed by the same view JSON accepted by design_app. C and C++ can include <agenticos.h>. Use install_app after building when requested.",
                &["id", "language", "name_en", "name_zh", "source"],
            );
            tools.insert(build.name.clone(), build);
        }
        for t in desktop_tools()
            .into_iter()
            .chain(kernel.iter().cloned())
            .chain(cli::tools())
        {
            tools.entry(t.name.clone()).or_insert(t);
        }
        let thread = store.desktop.current.clone();
        Self {
            store,
            wire,
            device,
            tools,
            available: cli::Availability::default(),
            revealed: BTreeSet::new(),
            run: Uuid::new_v4().to_string(),
            thread,
            temporary: None,
            private_calls: Vec::new(),
        }
    }
    pub fn temporary(mut self, until: std::time::Instant) -> Self {
        self.temporary = Some(until);
        self
    }
    fn reveal(&mut self, query: &str, limit: usize) -> Vec<&Tool> {
        let found = retrieval::search(&self.tools, query, limit, |tool| {
            self.available.includes(tool)
        });
        self.revealed.extend(found.iter().map(|t| t.name.clone()));
        found
    }
    fn schemas(&self) -> Vec<Value> {
        let mut groups = BTreeMap::<_, Vec<_>>::new();
        for tool in self.tools.values() {
            if self.tools.len() > 12
                && !retrieval::core(&tool.name)
                && !self.revealed.contains(&tool.name)
            {
                continue;
            }
            groups
                .entry(tool.namespace)
                .or_default()
                .push(tool.schema());
        }
        groups.into_iter().map(|(name, tools)| {
            let description = match name {
                "system" => "Tools executed by the running guest kernel. Guest paths are absolute and start at /.",
                "cli" => "System utilities. Text filters read the supplied text on standard input.",
                _ => "AgenticOS desktop and app operations",
            };
            json!({"type": "namespace", "name": name, "description": description, "tools": tools})
        }).collect()
    }
    fn execute(&mut self, call: &Call, hardware: &mut crate::hardware::Pages) -> Result<Value> {
        if call.call_id.is_empty() {
            return Err(fault("interrupted"));
        }
        let args = &call.arguments;
        let signature = format!("{} {}", call.namespace, serde_json::to_string(args)?);
        let log = if self.temporary.is_some() {
            &self.private_calls
        } else {
            &self.store.desktop.observations
        };
        let previous = log
            .iter()
            .find(|o| o.run == self.run && o.call == call.call_id);
        let result = if let Some(old) = previous {
            if old.name != call.name || old.arguments != signature {
                return Err(fault("interrupted"));
            }
            old.result.clone()
        } else {
            let tool = self.tools.get(&call.name).filter(|t| {
                t.namespace == call.namespace && t.accepts(args) && self.available.includes(t)
            });
            // 只有會修改桌面的操作才需要在 Store 的交易副本上執行。
            let read_result = match tool.map(|t| (t.namespace, t.name.as_str())) {
                None => Some(Err(anyhow::anyhow!("unsupported_tool_or_arguments"))),
                Some(("system", _)) => {
                    let arg = |k: &str| args.get(k).map(String::as_str).unwrap_or("");
                    Some(
                        self.wire
                            .kernel_call(&call.name, arg("path"), arg("content"))
                            .map(|out| json!({"command":call.name,"stdout":out})),
                    )
                }
                Some(("cli", name)) => Some(cli::run(name, args, self.temporary)),
                Some(("desktop", "system_info")) => Some(Ok(self.device.clone())),
                Some(("desktop", "local_time")) => Some(Ok(json!(
                    Local::now().to_rfc3339_opts(chrono::SecondsFormat::Secs, false)
                ))),
                Some(("desktop", "list_apps")) => {
                    let d = &self.store.desktop;
                    Some(Ok(Value::Array(d.apps.iter().map(|(id, app)| {
                        json!({"id": id, "name": apps::localized(&app.manifest.name, &d.language), "revision": app.manifest.revision, "installed": app.installed})
                    }).collect())))
                }
                Some(("desktop", "get_weather")) => Some(crate::weather::lookup(
                    &args["location"],
                    &args["country_code"],
                    &self.store.desktop.language,
                    self.temporary,
                )),
                Some(("desktop", "list_hardware")) => {
                    Some(hardware.query(&args["filter"], &args["page"], crate::hardware::collect))
                }
                Some(("desktop", "find_tools")) => {
                    let found = self.reveal(&args["query"], 6);
                    Some(Ok(if found.is_empty() {
                        let names: Vec<_> = self
                            .tools
                            .values()
                            .filter(|t| self.available.includes(t))
                            .map(|t| t.name.as_str())
                            .collect();
                        json!({"matches": [], "available_names": names })
                    } else {
                        json!({"matches": found.iter().map(|t| json!({"namespace":t.namespace, "tool":t.schema()})).collect::<Vec<_>>() })
                    }))
                }
                Some(_) => None,
            };
            let record = |answer: Result<Value>, log: &mut Vec<Observation>| {
                let result = answer
                    .unwrap_or_else(|e| json!({"error":e.to_string()}))
                    .to_string();
                log.push(Observation {
                    thread: self.thread.clone(),
                    run: self.run.clone(),
                    call: call.call_id.clone(),
                    name: call.name.clone(),
                    arguments: signature,
                    result: result.clone(),
                });
                result
            };
            if self.temporary.is_some() {
                let answer = match read_result {
                    Some(answer) => answer,
                    None => self
                        .store
                        .update(|d| Ok(change_desktop(&call.name, args, d)))?,
                };
                record(answer, &mut self.private_calls)
            } else {
                self.store.update(|d| {
                    let answer = read_result.unwrap_or_else(|| change_desktop(&call.name, args, d));
                    Ok(record(answer, &mut d.observations))
                })?
            }
        };
        if call.namespace == "desktop" && call.name == "set_language" {
            self.wire.send(b'G', &self.store.desktop.language)?;
        }
        Ok(json!({"type":"function_call_output","call_id":call.call_id,"output":result}))
    }
    pub fn answer(&mut self, model: &mut dyn Model, mut history: Vec<Value>) -> Result<String> {
        // 近期提問保留「再查一次」等追問的上下文，當前提問的命中優先。
        for (i, query) in history
            .iter()
            .rev()
            .filter(|v| v["role"] == "user")
            .filter_map(|v| v["content"].as_str())
            .take(3)
            .enumerate()
        {
            self.reveal(query, if i == 0 { 8 } else { 2 });
        }
        let mut hardware = crate::hardware::Pages::default();
        let mut tool_rounds = 0;
        let mut repairs = 0;
        let mut repair = None;
        loop {
            let final_only = tool_rounds == MAX_TOOL_ROUNDS;
            let directive = if final_only {
                Some("The tool budget for this turn is exhausted. Give the user a final answer based on the available results. Clearly state anything that remains incomplete.".to_owned())
            } else {
                repair.take().map(|reason| format!(
                    "{reason} No calls in the rejected batch were executed. Submit a corrected batch or answer using existing results. Preserve earlier completed actions without repeating them."
                ))
            };
            if let Some(text) = &directive {
                history.push(json!({"role":"developer","content":text}));
            }
            let schemas = if final_only {
                Vec::new()
            } else {
                self.schemas()
            };
            let until = self.temporary;
            let check = || {
                if until.is_some_and(|t| std::time::Instant::now() >= t) {
                    Err(fault("expired"))
                } else {
                    Ok(())
                }
            };
            check()?;
            let round = model.round(
                &history,
                &schemas,
                &self.store.desktop.language,
                &mut |chunk| {
                    check()?;
                    let kind = if until.is_some() { b')' } else { b'D' };
                    self.wire.send_text(kind, kind, chunk)
                },
            )?;
            if directive.is_some() {
                history.pop();
            }
            if !round
                .items
                .iter()
                .any(|item| item["type"] == "function_call")
            {
                if round.text.trim().is_empty() {
                    return Err(fault("interrupted"));
                }
                return Ok(round.text);
            }
            if final_only {
                return Err(fault("turn_limit"));
            }
            let (items, calls) = match tool_batch(round.items) {
                Ok(batch) => batch,
                Err(reason) if repairs < MAX_PROTOCOL_REPAIRS => {
                    repairs += 1;
                    repair = Some(reason);
                    continue;
                }
                Err(_) => return Err(fault("interrupted")),
            };
            history.extend(items);
            tool_rounds += 1;
            for call in calls {
                check()?;
                history.push(self.execute(&call, &mut hardware)?);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::responses::Round;
    use std::{
        fs,
        os::unix::{fs::MetadataExt, net::UnixStream},
        time::{Duration, Instant},
    };

    struct Script<F>(F);
    impl<F> Model for Script<F>
    where
        F: FnMut(&[Value], &[Value], &str) -> Round + Send,
    {
        fn round(
            &mut self,
            history: &[Value],
            tools: &[Value],
            language: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            Ok((self.0)(history, tools, language))
        }
    }

    fn language_call(id: &str, arguments: &str) -> Value {
        json!({"type":"function_call", "namespace":"desktop", "name":"set_language",
               "call_id":id, "arguments":arguments})
    }

    #[test]
    fn invalid_batches_are_repaired_before_any_calls_run() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let (socket, _peer) = UnixStream::pair()?;
        let mut wire = Wire::new(socket)?;
        let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
        let mut turn = 0;
        let mut model = Script(|history: &[Value], _: &[Value], language: &str| {
            turn += 1;
            let calls = match turn {
                1 => vec![language_call("first", r#"{"language":"ja"}"#)],
                2 => {
                    assert_eq!(language, "ja");
                    vec![
                        language_call("uncommitted", r#"{"language":"ko"}"#),
                        language_call("truncated", r#"{"language":"#),
                    ]
                }
                3 => {
                    assert_eq!(language, "ja");
                    assert_eq!(history.last().unwrap()["role"], "developer");
                    assert!(
                        history.last().unwrap()["content"]
                            .as_str()
                            .unwrap()
                            .contains("invalid fields")
                    );
                    assert!(history.iter().all(|item| item["call_id"] != "uncommitted"));
                    vec![
                        language_call("duplicate", r#"{"language":"en"}"#),
                        language_call("duplicate", r#"{"language":"ko"}"#),
                    ]
                }
                4 => {
                    assert_eq!(language, "ja");
                    assert!(
                        history.last().unwrap()["content"]
                            .as_str()
                            .unwrap()
                            .contains("distinct")
                    );
                    assert!(history.iter().all(|item| item["call_id"] != "duplicate"));
                    vec![language_call("corrected", r#"{"language":"zh-TW"}"#)]
                }
                5 => {
                    assert_eq!(language, "zh-TW");
                    assert_eq!(history.last().unwrap()["call_id"], "corrected");
                    assert!(history.iter().all(|item| item["role"] != "developer"));
                    return Round {
                        text: "已更新".into(),
                        items: Vec::new(),
                    };
                }
                _ => panic!("多出未預期的模型回合"),
            };
            Round {
                text: String::new(),
                items: calls,
            }
        });
        assert_eq!(agent.answer(&mut model, Vec::new())?, "已更新");
        assert_eq!(store.desktop.observations.len(), 2);
        assert_eq!(store.desktop.observations[0].call, "first");
        assert_eq!(store.desktop.observations[1].call, "corrected");
        Ok(())
    }

    #[test]
    fn tool_budget_keeps_a_final_answer_round() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let (socket, _peer) = UnixStream::pair()?;
        let mut wire = Wire::new(socket)?;
        let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
        let mut turn = 0;
        let mut model = Script(|history: &[Value], tools: &[Value], _: &str| {
            turn += 1;
            if turn <= MAX_TOOL_ROUNDS {
                assert!(!tools.is_empty());
                return Round {
                    text: String::new(),
                    items: vec![
                        json!({"type":"function_call", "namespace":"desktop", "name":"local_time",
                                       "call_id":turn.to_string(), "arguments":"{}"}),
                    ],
                };
            }
            assert_eq!(turn, MAX_TOOL_ROUNDS + 1);
            assert!(tools.is_empty());
            assert_eq!(history.last().unwrap()["role"], "developer");
            assert_eq!(
                history[history.len() - 2]["call_id"],
                MAX_TOOL_ROUNDS.to_string()
            );
            Round {
                text: "已整理結果".into(),
                items: Vec::new(),
            }
        });
        assert_eq!(agent.answer(&mut model, Vec::new())?, "已整理結果");
        assert_eq!(store.desktop.observations.len(), MAX_TOOL_ROUNDS);
        Ok(())
    }

    #[test]
    fn tool_calls_only_write_the_desktop_when_needed() -> Result<()> {
        for temporary in [false, true] {
            let dir = tempfile::tempdir()?;
            let path = dir.path().join("desktop.json");
            let mut store = Store::open(dir.path())?;
            // 保持原檔開啟，讓核心無法將其 inode 編號配給後續交易。
            let original = fs::File::open(&path)?;
            let original_inode = original.metadata()?.ino();
            let (socket, _peer) = UnixStream::pair()?;
            let mut wire = Wire::new(socket)?;
            let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
            if temporary {
                agent = agent.temporary(Instant::now() + Duration::from_secs(30));
            }
            let mut hardware = crate::hardware::Pages::default();
            let call = |id: &str, ns: &str, name: &str, args: Value| Call {
                call_id: id.into(),
                namespace: ns.into(),
                name: name.into(),
                arguments: serde_json::from_value(args).unwrap(),
            };
            let find = call("1", "desktop", "find_tools", json!({"query":"校驗碼"}));
            let found = agent.execute(&find, &mut hardware)?;
            assert!(found["output"].as_str().unwrap().contains("sha256sum"));
            let sum = call("2", "cli", "sha256sum", json!({"text":"abc"}));
            let result = agent.execute(&sum, &mut hardware)?;
            assert!(result["output"].as_str().unwrap().contains("ba7816bf"));
            assert_eq!(agent.execute(&sum, &mut hardware)?, result);
            assert!(
                agent
                    .execute(
                        &call("2", "desktop", "local_time", json!({})),
                        &mut hardware
                    )
                    .is_err()
            );
            assert_eq!(fs::metadata(&path)?.ino() == original_inode, temporary);

            let language = call("3", "desktop", "set_language", json!({"language":"zh-TW"}));
            agent.execute(&language, &mut hardware)?;
            assert_ne!(fs::metadata(&path)?.ino(), original_inode);
            drop(agent);
            drop(store);
            let loaded = Store::open(dir.path())?;
            assert_eq!(loaded.desktop.language, "zh-TW");
            assert_eq!(
                loaded.desktop.observations.len(),
                if temporary { 0 } else { 3 }
            );
        }
        Ok(())
    }
}
