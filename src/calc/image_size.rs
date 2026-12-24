//! 圖片版面試算。以整數像素保留邊界，半像素向上取整。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

pub(crate) const ID: &str = "utilities.image-size";
fn dimensions(input: &str) -> Result<(u64, u64)> {
    let Some((w, h)) = input.trim().split_once(['x', 'X', '×']) else {
        bail!("請用寬x高表示像素尺寸，例如 1920x1080")
    };
    let parse = |s: &str| -> Result<u64> {
        let s = s.trim();
        ensure!(s.bytes().all(|c| c.is_ascii_digit()), "像素尺寸必須為整數");
        let n = s.parse::<u64>().unwrap_or_default();
        ensure!((1..=100000).contains(&n), "每邊必須介於 1 和 100000 像素");
        Ok(n)
    };
    Ok((parse(w)?, parse(h)?))
}
fn size(w: u64, h: u64) -> Value {
    let (mut a, mut b) = (w, h);
    while b != 0 {
        (a, b) = (b, a % b);
    }
    json!({"width":w,"height":h,"ratio":format!("{}:{}",w/a,h/a),"pixels":w*h})
}
pub(crate) const ANCHORS: [&str; 9] = [
    "top-left", "top", "top-right", "left", "center", "right", "bottom-left", "bottom", "bottom-right",
];

pub fn calculate(source: &str, target: &str, anchor: &str) -> Result<Value> {
    let (w, h) = dimensions(source)?;
    let (tw, th) = dimensions(target)?;
    let i = ANCHORS.iter().position(|&a| a == anchor)
        .ok_or_else(|| anyhow::anyhow!("請指定九宮格對齊位置，例如 center 或 top-left"))? as u64;
    let rect = |outer_w: u64, outer_h: u64, rw: u64, rh: u64| {
        let x = (outer_w - rw) * (i % 3) / 2;
        let y = (outer_h - rh) * (i / 3) / 2;
        json!({"x":x,"y":y,"width":rw,"height":rh,
            "right":outer_w-rw-x,"bottom":outer_h-rh-y})
    };
    let round = |a: u64, b: u64| ((a + b / 2) / b).max(1);
    let (fit, crop) = if w * th >= tw * h {
        (
            rect(tw, th, tw, round(h * tw, w)),
            rect(w, h, round(h * tw, th), h),
        )
    } else {
        (
            rect(tw, th, round(w * th, h), th),
            rect(w, h, w, round(w * th, tw)),
        )
    };
    Ok(
        json!({"source":size(w,h),"target":size(tw,th),"anchor":anchor,
        "fit_in_target":fit,"crop_in_source":crop}),
    )
}
/// 紙張以整數毫米輸入。25.4 mm 等於一英吋，最低像素向上取整。
pub fn print_size(source: &str, paper: &str, ppi: &str) -> Result<Value> {
    let (w, h) = dimensions(source)?;
    let (a, b) = dimensions(paper).map_err(|_| anyhow::anyhow!("紙張寬高請用整數毫米，例如 210x297"))?;
    ensure!(a <= 5000 && b <= 5000, "紙張每邊限 1 至 5000 毫米");
    let ppi = ppi.trim();
    ensure!(ppi.bytes().all(|c| c.is_ascii_digit()), "請輸入整數 PPI");
    let density = ppi.parse::<u64>().unwrap_or_default();
    ensure!((1..=9600).contains(&density), "請輸入 1 至 9600 PPI");
    let pixels = |mm: u64| (mm * density * 10).div_ceil(254);
    let mm = |px: u64| ((px * 254 + density / 2) / density) as f64 / 10.0;
    let horizontal = w * 254 / (a * 10);
    let vertical = h * 254 / (b * 10);
    let mode = |actual: u64| json!({"ppi":actual,"meets_target":actual >= density});
    Ok(json!({
        "source":size(w,h), "paper_mm":{"width":a,"height":b}, "target_ppi":density,
        "print_mm":{"width":mm(w),"height":mm(h)},
        "required_px":{"width":pixels(a),"height":pixels(b)},
        "fit":mode(horizontal.max(vertical)), "fill":mode(horizontal.min(vertical))
    }))
}

pub(crate) const FRAME_ID: &str = "development.frame-memory";

// 線性平面逐列對齊。4:2:0 的色度平面向上取整，包含奇數邊界的末端樣本。
pub fn frame_memory(size: &str, format: &str, alignment: &str, buffers: &str, fps: &str) -> Result<Value> {
    let (width, height) = dimensions(size)?;
    let number = |s: &str, limit: u64| -> Result<u64> {
        let s = s.trim();
        let n = s.parse::<u64>().unwrap_or_default();
        ensure!(s.bytes().all(|c| c.is_ascii_digit()) && (1..=limit).contains(&n),
                "請輸入 1 至 {limit} 的整數");
        Ok(n)
    };
    let alignment = number(alignment, 4096)?;
    ensure!(alignment.is_power_of_two(), "列對齊須為 2 的冪次");
    let buffers = number(buffers, 16)?;
    let fps = number(fps, 1000)?;
    let format = format.trim().to_ascii_lowercase();
    let mut planes = Vec::with_capacity(2);
    let (mut frame, mut payload) = (0u64, 0u64);
    let mut plane = |name: &str, row: u64, rows: u64| {
        let stride = row.next_multiple_of(alignment);
        let bytes = stride * rows;
        frame += bytes;
        payload += row * rows;
        planes.push(json!({"name":name,"row_bytes":row,"stride":stride,"rows":rows,"bytes":bytes}));
    };
    match format.as_str() {
        "nv12" | "p010" => {
            let sample = if format == "nv12" { 1 } else { 2 };
            plane("Y", width * sample, height);
            plane("UV", width.div_ceil(2) * 2 * sample, height.div_ceil(2));
        }
        "rgb565" => plane("RGB", width * 2, height),
        "rgb8" => plane("RGB", width * 3, height),
        "rgba8" => plane("RGBA", width * 4, height),
        "rgba16f" => plane("RGBA", width * 8, height),
        _ => bail!("格式須為 rgb565、rgb8、rgba8、rgba16f、nv12 或 p010"),
    }
    Ok(json!({"width":width,"height":height,"format":format,"alignment":alignment,
        "buffers":buffers,"fps":fps,"planes":planes,"frame_bytes":frame,
        "padding_bytes":frame-payload,"total_bytes":frame*buffers,"write_bytes_per_second":frame*fps}))
}

pub fn frame_cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --frame-memory 寬x高 格式 列對齊位元組 緩衝數 每秒幀數\n例如 agenticos --frame-memory 1920x1080 rgba8 256 3 60\n格式支援 rgb565、rgb8、rgba8、rgba16f、nv12 和 p010。";
    match args {
        [flag] if flag == "-h" || flag == "--help" => println!("{HELP}"),
        [s, f, a, b, hz] => println!("{}", frame_memory(s, f, a, b, hz)?),
        _ => bail!("{HELP}"),
    }
    Ok(())
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --image-size 原始寬x高 目標寬x高 [對齊]\nagenticos --image-size print 原圖寬x高 紙張寬x高(毫米) PPI\n例如 agenticos --image-size 4032x3024 1920x1080 center\n對齊可用 top-left、top、top-right、left、center、right、bottom-left、bottom、bottom-right。";
    match args {
        [flag] if flag == "--help" || flag == "-h" => println!("{HELP}"),
        [mode, s, paper, ppi] if mode == "print" => println!("{}", print_size(s, paper, ppi)?),
        [s, t] => println!("{}", calculate(s, t, "center")?),
        [s, t, a] => println!("{}", calculate(s, t, a)?),
        _ => bail!("{HELP}"),
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn paper_density() -> Result<()> {
        let result = print_size("3000×2000", "297x210", "250")?;
        assert_eq!(result["print_mm"], json!({"width":304.8,"height":203.2}));
        assert_eq!(result["required_px"], json!({"width":2924,"height":2067}));
        assert_eq!(result["fit"], json!({"ppi":256,"meets_target":true}));
        assert_eq!(result["fill"], json!({"ppi":241,"meets_target":false}));
        assert_eq!(print_size("3000x3000","254x254","300")?["fill"]["meets_target"], true);
        for (paper, ppi) in [("0x3","300"),("1x5001","300"),("1x1","0"),("1x1","1.5"),("2x3","9601")] {
            assert!(print_size("10x20", paper, ppi).is_err());
        }
        Ok(())
    }

    #[test]
    fn layout() -> Result<()> {
        let p = calculate("4032×3024", "1920x1080", "center")?;
        assert_eq!(p["source"]["ratio"], "4:3");
        assert_eq!(
            p["fit_in_target"],
            json!({"x":240,"y":0,"width":1440,"height":1080,"right":240,"bottom":0})
        );
        assert_eq!(
            p["crop_in_source"],
            json!({"x":0,"y":378,"width":4032,"height":2268,"right":0,"bottom":378})
        );
        let p = calculate("1x100000", "100000x1", "bottom-right")?;
        assert_eq!(p["fit_in_target"]["x"], 99999);
        assert_eq!(p["crop_in_source"]["y"], 99999);
        for bad in ["1x0", "-1x4", "1.2x3", "123", "1x1x1", "100001x1"] {
            assert!(calculate(bad, "1x1", "center").is_err());
        }
        assert!(calculate("1x1", "1x1", "middle").is_err());
        Ok(())
    }
}
