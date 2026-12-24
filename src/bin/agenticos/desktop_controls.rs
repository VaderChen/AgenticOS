//! 共用桌面通道，狀態變更只送一次，後續以唯讀查詢確認結果。
use super::open::desktop_channel;
use agenticos::desktop::desktop_controls::{Placement, keyboard, layout, widget_ids};
use anyhow::{Context, Result, bail, ensure};
use std::{
    io::Read,
    time::{Duration, Instant},
};

fn request(message: &str, report_rejection: bool) -> Result<String> {
    let mut channel =
        desktop_channel(b'h', message.as_bytes()).map_err(|(_, s)| anyhow::Error::msg(s))?;
    let mut status = [0];
    channel.read_exact(&mut status).context("桌面未回應")?;
    if status == [4] && report_rejection {
        println!(
            "{}",
            serde_json::json!({"error":"desktop_control_rejected","dispatched":true})
        );
    }
    ensure!(
        status == [0],
        "桌面無法執行要求，請確認已解鎖且未在調整版面"
    );
    let mut body = String::new();
    channel.take(8193).read_to_string(&mut body)?;
    ensure!(body.len() <= 8192, "桌面回覆過長");
    let (error, detail) = match body.as_str() {
        "full\n" => ("widget_no_room", "桌面沒有足夠空間放置這個 Widget"),
        "conflict\n" => (
            "widget_slot_conflict",
            "指定格位與其他卡片重疊、超出格線或小於最小尺寸",
        ),
        "storage\n" => ("widget_save_failed", "無法儲存 Widget，已還原原有配置"),
        _ => return Ok(body),
    };
    if report_rejection {
        println!("{}", serde_json::json!({"error":error,"dispatched":true}));
    }
    bail!(detail)
}
pub(super) fn run(widgets: bool, args: &[String]) -> Result<()> {
    let help = if widgets {
        "用法  agenticos --widgets [list | show ID | hide ID | place ID COL ROW COLS ROWS] [--json]"
    } else {
        "用法  agenticos --on-screen-keyboard [status | show | hide] [--json]"
    };
    if args == ["--help"] || args == ["-h"] {
        println!("{help}");
        return Ok(());
    }
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    if !widgets {
        let action = match args {
            [] => "status",
            [s] if matches!(s.as_str(), "status" | "show" | "hide") => s,
            _ => bail!(help),
        };
        let response = request(&format!("keys-ui\t{action}"), json && action != "status")?;
        let result = keyboard(&response)?;
        ensure!(
            action == "status" || result.shown == (action == "show"),
            "螢幕鍵盤狀態未更新"
        );
        if json {
            println!("{}", serde_json::to_string(&result)?);
        } else {
            println!(
                "螢幕鍵盤{}　輸入法 {}",
                if result.shown {
                    "已顯示"
                } else {
                    "已隱藏"
                },
                result.input_method
            );
        }
        return Ok(());
    }
    let mut placement = None;
    let change = match args {
        [action, id, col, row, cols, rows]
            if action == "place" && widget_ids().any(|v| v == id) =>
        {
            placement = Some(Placement::parse([col, row, cols, rows])?);
            Some((action, id))
        }
        [] => None,
        [s] if s == "list" => None,
        [action, id]
            if matches!(action.as_str(), "show" | "hide") && widget_ids().any(|v| v == id) =>
        {
            Some((action, id))
        }
        _ => bail!(help),
    };
    let mut message = change.map_or_else(
        || "widgets\tlist".to_owned(),
        |(action, id)| format!("widgets\t{action}\t{id}"),
    );
    if let Some(p) = placement {
        message.push('\t');
        message.push_str(&p.args().join("\t"));
    }
    let deadline = Instant::now() + Duration::from_secs(8);
    loop {
        let response = request(&message, json && message != "widgets\tlist")?;
        let result = layout(&response)?;
        if let Some((action, id)) = change {
            let item = result
                .widgets
                .iter()
                .find(|w| w.id == id)
                .context("找不到指定的 Widget")?;
            if placement.is_some() {
                ensure!(placement == item.placement, "桌面回報的格位不符");
            }
            if item.pending {
                ensure!(
                    Instant::now() < deadline,
                    "未能確認 Widget 儲存結果，請重新查詢"
                );
                std::thread::sleep(Duration::from_millis(80));
                message = "widgets\tlist".into();
                continue;
            }
            ensure!(item.enabled == (action != "hide"), "Widget 設定未儲存");
            ensure!(
                !item.enabled || item.slot.is_some(),
                "已啟用，但目前桌面放不下這個 Widget"
            );
        }
        if json {
            println!("{}", serde_json::to_string(&result)?);
        } else {
            if !result.desktop_mode {
                println!("目前未使用桌面模式，以下為桌面配置");
            }
            if let Some(g) = result.grid {
                println!(
                    "格線 {}×{}，每格 {} px，左上角為第 0 欄第 0 列",
                    g.cols, g.rows, result.cell_px
                );
            }
            println!("ID\t名稱\t狀態\t位置與大小（像素）\t欄 列 寬 高（格）");
            for item in result.widgets {
                let state = if item.pending {
                    "儲存中"
                } else if !item.enabled {
                    "已隱藏"
                } else if item.slot.is_some() {
                    "已排入"
                } else {
                    "空間不足"
                };
                let slot = item.slot.map_or_else(
                    || "—".to_owned(),
                    |r| format!("{},{}  {}×{}", r.x, r.y, r.width, r.height),
                );
                let grid = item
                    .placement
                    .map_or_else(|| "—".to_owned(), |p| p.args().join(" "));
                println!("{}\t{}\t{state}\t{slot}\t{grid}", item.id, item.title);
            }
        }
        return Ok(());
    }
}

pub(super) fn focus(args: &[String]) -> Result<()> {
    let help = "用法  agenticos --focus-timer [status | start | pause | resume | reset | set-5 | set-15 | set-25 | set-45 | set-60 | cycle | single | skip-break] [--json]\n  cycle 開啟四輪循環，每輪後自動休息 5 分鐘，末輪後休息 15 分鐘即完成。single 回到單次。切換後用 start 開始。\n  skip-break 跳過目前的休息，保留暫停狀態。reset 回到第一輪待命。";
    if args == ["--help"] || args == ["-h"] {
        println!("{help}");
        return Ok(());
    }
    let json = args.last().is_some_and(|s| s == "--json");
    let action = match &args[..args.len() - usize::from(json)] {
        [] => "status",
        [s] if s == "status"
            || agenticos::desktop::desktop_controls::FOCUS_ACTIONS.contains(&s.as_str()) =>
        {
            s.as_str()
        }
        _ => bail!(help),
    };
    let body = request(
        &format!("widgets\tfocus\t{action}"),
        json && action != "status",
    )?;
    let value = agenticos::desktop::desktop_controls::decode_focus(&body, action)?;
    if json {
        println!("{value}");
    } else {
        let state = value["state"].as_str().unwrap();
        let phase = value["phase"].as_str();
        let label = match state {
            "idle" => "待命",
            "running" if matches!(phase, Some("short_break" | "long_break")) => "休息中",
            "running" => "專注中",
            "paused" => "已暫停",
            _ => "已完成",
        };
        if let Some(phase) = phase {
            let stage = match phase {
                "short_break" => "短休息",
                "long_break" => "長休息",
                "complete" => "循環結束",
                _ => "專注",
            };
            println!("第 {} / {} 輪　{stage}　每輪專注 {} 分鐘", value["round"], value["rounds"],
                value["focus_ms"].as_u64().unwrap()/60_000);
        }
        let seconds = value["remaining_ms"].as_u64().unwrap().div_ceil(1000);
        println!(
            "番茄鐘　{label}　剩餘 {:02}:{:02}",
            seconds / 60,
            seconds % 60
        );
    }
    Ok(())
}
