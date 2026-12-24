use super::{read_preference, system_preference_dir, write_preference};
use anyhow::{Result, ensure};
use std::path::Path;

const CONFIG: &str = "/etc/alsa/conf.d/99-agenticos-spatial.conf";
const LEGACY: &str = "/etc/agenticos/audio-spatial";
const PLUGIN: &str = "/opt/agenticos/audio/hrtf.so";
const OUTPUT_MODULE: &str = "/opt/agenticos/audio/output.so";
const MARKER: &str = "# AgenticOS HRTF ";
const TEMPLATE: &str = include_str!("../../../linux/voice/spatial-alsa.conf");

pub(super) fn setting() -> Result<&'static str> {
    read_preference(Path::new(CONFIG), 4096)?
        .as_deref()
        .map_or(Ok("off"), profile)
}

fn profile(config: &str) -> Result<&'static str> {
    match config
        .lines()
        .next()
        .and_then(|line| line.strip_prefix(MARKER))
    {
        Some("off") => Ok("off"),
        Some("standard") => Ok("standard"),
        Some("large") => Ok("large"),
        _ => anyhow::bail!("無法辨識系統空間音訊設定"),
    }
}

pub(super) fn apply(mode: &str) -> Result<()> {
    ensure!(
        matches!(mode, "off" | "standard" | "large"),
        "未知的空間音訊設定"
    );
    let path = Path::new(CONFIG);
    // 若已有同名檔案，先確認是系統產生的設定。
    setting()?;
    let mut config = format!("{MARKER}{mode}\n");
    if mode != "off" {
        ensure!(
            Path::new(PLUGIN).is_file() && Path::new(OUTPUT_MODULE).is_file(),
            "系統 HRTF 元件尚未安裝"
        );
        config.push_str(&TEMPLATE.replace("@PROFILE@", mode));
    }
    write_preference(path, system_preference_dir(path)?, &config)
}

pub(super) fn migrate() -> Result<()> {
    let current = read_preference(Path::new(CONFIG), 4096)?;
    if let Some(config) = current {
        let mode = profile(&config)?;
        if mode != "off"
            && !config
                .lines()
                .any(|line| line == "pcm_type.agenticos_output {")
        {
            apply(mode)?;
        }
    } else {
        match read_preference(Path::new(LEGACY), 9)?.as_deref() {
            Some("standard\n") => apply("standard")?,
            Some("large\n") => apply("large")?,
            _ => (),
        }
    }
    Ok(())
}
