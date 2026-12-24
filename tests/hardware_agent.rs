use agenticos::{
    agent::{Agent, kernel_tools},
    models::responses::{Model, Round},
    store::Store,
    wire::Wire,
};
use anyhow::{Context, Result};
use serde_json::{Value, json};
use std::os::unix::net::UnixStream;

enum Step {
    Discover,
    Query,
    Filtered,
    FirstPage,
    NextPage,
}

struct HardwareQuery {
    linux: bool,
    step: Step,
    calls: usize,
}

impl HardwareQuery {
    fn call(&mut self, step: Step, name: &str, arguments: Value) -> Round {
        self.step = step;
        self.calls += 1;
        Round {
            text: String::new(),
            items: vec![
                json!({"type":"function_call","call_id":self.calls.to_string(),
                "namespace":"desktop","name":name,"arguments":arguments.to_string()}),
            ],
        }
    }
}

impl Model for HardwareQuery {
    fn round(
        &mut self,
        history: &[Value],
        tools: &[Value],
        _: &str,
        _: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        let exposed = tools
            .iter()
            .filter(|t| t["name"] == "desktop")
            .filter_map(|t| t["tools"].as_array())
            .flatten()
            .any(|t| t["name"] == "list_hardware");
        let finished = Round {
            text: "完成".into(),
            items: vec![],
        };
        if matches!(self.step, Step::Discover) {
            assert!(!exposed);
            return Ok(self.call(
                Step::Query,
                "find_tools",
                json!({"query":"列出硬體裝置與韌體版本"}),
            ));
        }
        let raw = history
            .last()
            .and_then(|v| v["output"].as_str())
            .context("缺少工具傳回值")?;
        let result: Value = serde_json::from_str(raw)?;
        match self.step {
            Step::Query => {
                let matches = result["matches"].as_array().context("缺少工具搜尋結果")?;
                let found = matches
                    .iter()
                    .any(|m| m["namespace"] == "desktop" && m["tool"]["name"] == "list_hardware");
                assert_eq!(found, self.linux);
                assert_eq!(exposed, self.linux);
                // 即使沒有公佈這個工具，也嘗試直接呼叫，以確認執行端會拒絕。
                Ok(self.call(
                    Step::Filtered,
                    "list_hardware",
                    json!({"filter":"CpU","page":"1"}),
                ))
            }
            Step::Filtered if !self.linux => {
                assert_eq!(result["error"], "unsupported_tool_or_arguments");
                assert!(result.get("devices").is_none() && !exposed);
                Ok(finished)
            }
            Step::Filtered => {
                let devices = result["devices"].as_array().context("缺少 CPU 篩選結果")?;
                assert_eq!(result["page"], 1);
                assert!(!devices.is_empty());
                for d in devices {
                    let fields = d.as_object().context("裝置格式無效")?;
                    assert_eq!(fields.len(), 7);
                    for key in [
                        "bus",
                        "id",
                        "name",
                        "hardware_version",
                        "firmware_version",
                        "driver",
                        "driver_version",
                    ] {
                        assert!(d[key].is_string());
                    }
                    assert!(
                        fields
                            .values()
                            .any(|v| v.as_str().unwrap().to_lowercase().contains("cpu"))
                    );
                }
                Ok(self.call(
                    Step::FirstPage,
                    "list_hardware",
                    json!({"filter":"","page":"1"}),
                ))
            }
            Step::FirstPage => {
                assert_eq!(result["page"], 1);
                let total = result["total"].as_u64().context("缺少裝置總數")? as usize;
                assert!(total > 0);
                assert_eq!(result["devices"].as_array().unwrap().len(), total.min(24));
                if total <= 24 {
                    assert!(result["next_page"].is_null());
                    return Ok(finished);
                }
                assert_eq!(result["next_page"], 2);
                Ok(self.call(
                    Step::NextPage,
                    "list_hardware",
                    json!({"filter":"","page":"2"}),
                ))
            }
            Step::NextPage => {
                assert_eq!(result["page"], 2);
                let total = result["total"].as_u64().context("缺少裝置總數")? as usize;
                assert_eq!(
                    result["devices"].as_array().unwrap().len(),
                    total.saturating_sub(24).min(24)
                );
                Ok(finished)
            }
            Step::Discover => unreachable!(),
        }
    }
}

fn run_query(kernel: &str, linux: bool) -> Result<()> {
    let tmp = tempfile::tempdir()?;
    let mut store = Store::open(tmp.path())?;
    let (host, _ui) = UnixStream::pair()?;
    let mut wire = Wire::new(host)?;
    let handshake = json!({"kernel":kernel});
    let tools = kernel_tools("ls\tpath\tList guest files")?;
    let mut agent = Agent::new(&mut store, &mut wire, &handshake, &tools);
    let mut query = HardwareQuery {
        linux,
        step: Step::Discover,
        calls: 0,
    };
    let answer = agent.answer(
        &mut query,
        vec![json!({"role":"user","content":"幫我一下"})],
    )?;
    assert_eq!(answer, "完成");
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn linux_agent_discovers_and_reads_live_hardware() -> Result<()> {
    run_query("Linux", true)
}

#[test]
fn uefi_guest_cannot_query_host_hardware() -> Result<()> {
    run_query("AgenticOS", false)
}
