//! 沒有共用模型池時，沿用啟動器記錄及 Strata 本機控制介面。
use crate::models::local_ai::{self, performance::Backend, status};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{fs, io::Read, time::Duration};

pub(super) struct Strata {
    model: &'static str,
    identity: (u32, u64, Backend),
}

impl Strata {
    fn current(allow_front: bool) -> Option<Self> {
        let model = local_ai::installed_alias()?;
        let identity @ (pid, _, Backend::Cuda | Backend::Hip) = status::backend_identity(model)?
        else {
            return None;
        };
        // 載入模型後啟動器會將記錄從 HTTP 前端切換至實際引擎。
        if fs::read_to_string(format!("/proc/{pid}/comm")).ok()?.trim() != "strata-host"
            && !(allow_front && status::strata_front(pid))
        {
            return None;
        }
        Some(Self { model, identity })
    }

    pub(super) fn loaded_cuda() -> Option<Self> {
        Self::current(false).filter(|s| s.identity.2 == Backend::Cuda)
    }

    // 固定站台端點。憑證只留在已有推論權限的呼叫者，不傳給桌面或生圖子程序。
    fn request(&self, release: bool) -> Result<Value> {
        let key = crate::models::local_ai_api::engine_key()?;
        let client = reqwest::blocking::Client::builder()
            .no_proxy()
            .redirect(reqwest::redirect::Policy::none())
            .timeout(Duration::from_secs(if release { 8 } else { 2 }))
            .build()?;
        let base = crate::models::provider::LOCAL_BASE;
        let request = if release {
            client
                .post(format!("{base}/unload?wait=0"))
                .json(&json!({}))
        } else {
            client.get(format!("{base}/status"))
        };
        ensure!(
            status::backend_identity(self.model) == Some(self.identity),
            "推論服務已切換，請重新查詢"
        );
        let response = request.bearer_auth(key.as_str()).send()?;
        if release && response.status() == reqwest::StatusCode::CONFLICT {
            return Ok(json!({"status":"busy"}));
        }
        ensure!(
            response.status().is_success(),
            "本地推論服務回報 {}",
            response.status()
        );
        let data: Value = serde_json::from_reader(response.take(65536))?;
        ensure!(
            data["service"] == "strata" && data["auto_load"] == true,
            "無法確認推論服務支援按需載入"
        );
        Ok(data)
    }

    pub(super) fn unload(&self) -> Result<Unload> {
        match self.request(true)?["status"].as_str() {
            Some("busy") => Ok(Unload::Busy),
            Some("unloaded") => Ok(Unload::Released),
            Some("not loaded") => Ok(Unload::Empty),
            _ => anyhow::bail!("推論服務未確認卸載"),
        }
    }
}

#[derive(Debug, PartialEq)]
pub(super) enum Unload {
    Busy,
    Empty,
    Released,
}

fn report(
    model: &str,
    idle: Option<u32>,
    state: &Value,
    release: bool,
    unload: impl FnOnce() -> Result<Unload>,
) -> Result<Value> {
    let mut busy = state["activity"]["in_flight"]
        .as_u64()
        .context("未知推論佇列狀態")?
        > 0;
    let mut loaded = state["loaded"].as_bool().context("未知模型狀態")?;
    let mut released = Vec::new();
    if release && !busy {
        match unload()? {
            Unload::Busy => busy = true,
            Unload::Empty => loaded = false,
            Unload::Released => {
                loaded = false;
                released.push("text");
            }
        }
    }
    Ok(json!({"available":true,"controller":"strata","busy":busy,
        "text":(!busy && loaded).then_some(model),"image":null,
        "release_targets":["all"],"released":released,"idle_unload_seconds":idle,
        "free_mib":null,"total_mib":null}))
}

pub(crate) fn control(action: &str) -> Result<Value> {
    let runtime = (action == "status").then(status::Runtime::current).flatten();
    let mut data = query(action)?;
    if let Some(runtime) = runtime {
        runtime.add_resources(&mut data)?;
    }
    Ok(data)
}

fn query(action: &str) -> Result<Value> {
    let launch = status::current_launch().unwrap_or_default();
    let idle = launch.idle_unload_seconds.filter(|s| *s > 0);
    let unavailable = |reason: &str| {
        json!({"available":false,"reason":reason,
        "busy":null,"text":null,"image":null,"free_mib":null,"total_mib":null,
        "release_targets":[],"idle_unload_seconds":idle})
    };
    let Some(service) = Strata::current(true) else {
        ensure!(
            action == "status",
            "本站無可用的手動卸載介面，請查詢 local_ai_pool_status"
        );
        return Ok(unavailable("socket_missing"));
    };
    ensure!(
        matches!(action, "status" | "all"),
        "Strata 只支援整體閒置卸載，無法分別指定 text 或 image"
    );
    let state = match service.request(false) {
        Ok(state) => state,
        Err(_) if action == "status" => return Ok(unavailable("control_unavailable")),
        Err(e) => return Err(e),
    };
    report(service.model, idle, &state, action == "all", || {
        service.unload()
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn standalone_idle_only_and_confirmed_releases() -> Result<()> {
        let mut state = json!({"activity":{"in_flight":1},"loaded":true,"secret":"private"});
        assert_eq!(report("m", None, &state, true, || panic!())?["busy"], true);
        state["activity"]["in_flight"] = json!(0);
        let status = report("m", Some(90), &state, false, || panic!())?;
        assert_eq!(status["text"], "m");
        assert_eq!(status["idle_unload_seconds"], 90);
        assert!(!status.to_string().contains("private"));
        for outcome in [Unload::Released, Unload::Empty, Unload::Busy] {
            let busy = outcome == Unload::Busy;
            let released = if outcome == Unload::Released {
                json!(["text"])
            } else {
                json!([])
            };
            let result = report("m", None, &state, true, || Ok(outcome))?;
            assert_eq!(result["busy"], busy);
            assert_eq!(result["released"], released);
            assert!(result["text"].is_null());
        }
        state["activity"]["in_flight"] = Value::Null;
        assert!(report("m", None, &state, true, || panic!()).is_err());
        Ok(())
    }
}
