//! Mac App 內嵌的本機運算入口，沿用 OS 的 CLI、MCP 與參數檢查。
#[path = "agenticos/device_zone.rs"]
mod device_zone;

fn main() -> anyhow::Result<()> {
    let mut args = std::env::args().skip(1);
    let mode = args.next().unwrap_or_default();
    if mode == "--app-info" {
        let (Some(path), None) = (args.next(), args.next()) else {
            anyhow::bail!("用法為 --app-info 套件.aosapp");
        };
        let package = agenticos::apps::inspection::inspect(std::path::Path::new(&path))?;
        println!("{}", serde_json::to_string_pretty(&package.summary)?);
        return Ok(());
    }
    if mode == "--time-zone" {
        let query = args.collect::<Vec<_>>();
        anyhow::ensure!(query != ["refresh"], "僅 Linux 校時服務可更新時區暫存");
        device_zone::initialize();
        return device_zone::report(&query);
    }
    if mode == "--matter-ui" {
        return agenticos::device::matter::apple_page();
    }
    if mode == "--matter" {
        return agenticos::device::matter::cli(&args.collect::<Vec<_>>());
    }
    if mode == "--usage-report" {
        return agenticos::data::usage_report::cli(&args.collect::<Vec<_>>());
    }
    if mode == "--table" {
        return agenticos::data::table_tools::cli(&args.collect::<Vec<_>>());
    }
    if mode == "--meal-plan" {
        return agenticos::workspace::meal_plan::cli(&args.collect::<Vec<_>>());
    }
    if mode == "--tool-profile" {
        return agenticos::tool_profile::cli(&args.collect::<Vec<_>>());
    }
    // 讀取本機檔案只由明確的本機命令或資料夾選擇器啟動，MCP 維持純計算。
    if matches!(
        mode.as_str(),
        "--storage-report"
            | "--env-compare"
            | "--junit-report"
            | "--test-stability"
            | "--table-stack"
            | "--table-profile"
            | "--trace-report"
            | "--har-report"
            | "--coverage-report"
            | "--decision-matrix"
            | "--team-plan"
    ) {
        return agenticos::data::reports::cli(&mode, &args.collect::<Vec<_>>());
    }
    agenticos::agent::local_tools::calculation_cli(&mode, &args.collect::<Vec<_>>())
}
