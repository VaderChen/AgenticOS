use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    fs::File,
    io::{BufRead, BufReader, Read, Write},
    path::Path,
    process::{Child, ChildStdin},
    sync::mpsc::{self, Receiver},
    thread,
    time::Duration,
};

pub struct Qmp {
    input: ChildStdin,
    output: Receiver<Result<Value>>,
}
impl Qmp {
    pub fn attach(child: &mut Child) -> Result<Self> {
        let input = child.stdin.take().context("QMP 缺少輸入管線")?;
        let stdout = child.stdout.take().context("QMP 缺少輸出管線")?;
        let (tx, output) = mpsc::channel();
        thread::spawn(move || {
            let reader = BufReader::new(stdout);
            for value in serde_json::Deserializer::from_reader(reader).into_iter::<Value>() {
                if tx.send(value.map_err(Into::into)).is_err() {
                    break;
                }
            }
        });
        let mut q = Self { input, output };
        ensure!(q.read()?.get("QMP").is_some(), "QMP 握手失敗");
        q.call("qmp_capabilities", json!({}))?;
        Ok(q)
    }
    fn read(&self) -> Result<Value> {
        self.output
            .recv_timeout(Duration::from_secs(25))
            .context("等待 QMP 回覆失敗")?
    }
    fn call(&mut self, cmd: &str, args: Value) -> Result<()> {
        serde_json::to_writer(&mut self.input, &json!({"execute":cmd,"arguments":args}))?;
        self.input.write_all(b"\n")?;
        loop {
            let msg = self.read()?;
            ensure!(
                msg.get("error").is_none(),
                "QMP {cmd} 失敗：{}",
                msg["error"]
            );
            if msg.get("return").is_some() {
                return Ok(());
            }
        }
    }
    pub fn key(&mut self, name: &str) -> Result<()> {
        self.call(
            "human-monitor-command",
            json!({"command-line":format!("sendkey {name} 50")}),
        )?;
        pause(100);
        Ok(())
    }
    pub fn line(&mut self, text: &str) -> Result<()> {
        for c in text.chars() {
            self.key(&match c {
                ' ' => "spc".into(),
                '/' => "slash".into(),
                '.' => "dot".into(),
                '_' => "shift-minus".into(),
                _ => c.to_string(),
            })?;
        }
        self.key("ret")
    }
    pub fn language_button(&mut self) -> Result<()> {
        for _ in 0..4 {
            self.call("input-send-event",json!({"events":[{"type":"rel","data":{"axis":"x","value":-100}},{"type":"rel","data":{"axis":"y","value":57}}]}))?;
            pause(85);
        }
        for down in [true, false] {
            self.call(
                "input-send-event",
                json!({"events":[{"type":"btn","data":{"button":"left","down":down}}]}),
            )?;
            pause(85);
        }
        Ok(())
    }
    pub fn click_at(&mut self, x: i32, y: i32) -> Result<()> {
        let mut move_by = |dx: i32, dy: i32| -> Result<()> {
            self.call(
                "input-send-event",
                json!({"events":[
                    {"type":"rel","data":{"axis":"x","value":dx}},
                    {"type":"rel","data":{"axis":"y","value":dy}}
                ]}),
            )?;
            pause(50);
            Ok(())
        };
        // 兩個架構皆提供相對座標滑鼠，先將游標移到左上角再定位。
        for _ in 0..12 {
            move_by(-110, -110)?;
        }
        let (mut dx, mut dy) = (x, y);
        while dx > 0 || dy > 0 {
            let (sx, sy) = (dx.min(75), dy.min(75));
            move_by(sx, sy)?;
            dx -= sx;
            dy -= sy;
        }
        for down in [true, false] {
            self.call(
                "input-send-event",
                json!({"events":[{"type":"btn","data":{"button":"left","down":down}}]}),
            )?;
            pause(85);
        }
        Ok(())
    }
    pub fn screenshot(&mut self, path: &Path) -> Result<()> {
        let ppm = path.with_extension("ppm");
        self.call("screendump", json!({"filename":ppm}))?;
        let mut file = BufReader::new(File::open(ppm)?);
        let mut head = String::new();
        for _ in 0..3 {
            file.read_line(&mut head)?;
        }
        let tokens: Vec<_> = head.split_whitespace().collect();
        ensure!(
            tokens.len() == 4 && tokens[0] == "P6" && tokens[3] == "255",
            "未知的 QMP 圖像格式"
        );
        let w: u32 = tokens[1].parse()?;
        let h: u32 = tokens[2].parse()?;
        let mut rgb = Vec::new();
        file.read_to_end(&mut rgb)?;
        ensure!(rgb.len() == w as usize * h as usize * 3, "畫面長度不符");
        let mut png = png::Encoder::new(File::create(path.with_extension("png"))?, w, h);
        png.set_color(png::ColorType::Rgb);
        png.set_depth(png::BitDepth::Eight);
        png.write_header()?.write_image_data(&rgb)?;
        Ok(())
    }
}
pub fn pause(ms: u64) {
    thread::sleep(Duration::from_millis(ms))
}
