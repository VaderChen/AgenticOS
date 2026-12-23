//! 選裝的 ART 執行器只透過各自的上游命令呼叫。檢查狀態不執行外部程式。
use super::*;
use std::path::PathBuf;

pub(super) const SHIRAZ_RUN: &str = "/usr/local/libexec/agenticos-shiraz";
pub(super) const SHIRAZ: &str = "/opt/shiraz/src/shiraz/__main__.py";
pub(super) const A4L_RUN: &str = "/usr/local/bin/a4l";
const A4L_RUNTIME: &str = "/usr/local/lib/a4l-runtime";
pub(super) const A4L: &str = "/opt/a4l/tools/run-apk.sh";
#[cfg(target_os = "linux")]
const ART_HOME: &str = "/opt/aosp/out/host/linux-x86";
const PYTHON: &str = "/usr/bin/python3";

fn config() -> Option<PathBuf> {
    let home = PathBuf::from(env::var_os("HOME")?);
    home.is_absolute()
        .then(|| home.join(".config/agenticos/android-engine"))
}
pub(super) fn preference() -> &'static str {
    let Some(path) = config() else { return "auto" };
    let Ok(file) = File::open(path) else {
        return "auto";
    };
    let mut data = String::new();
    if file.take(32).read_to_string(&mut data).is_err() {
        return "invalid";
    }
    match data.trim() {
        "atl" => "atl",
        "auto" => "auto",
        "direct" => "direct",
        "adapter" => "adapter",
        "shiraz" => "shiraz",
        "a4l" => "a4l",
        _ => "invalid",
    }
}

fn shared_shiraz() -> bool {
    executable(&SHIRAZ_RUN)
        && executable(&"/usr/local/lib/shiraz-runtime/usr/bin/shiraz-app")
        && executable(&"/usr/local/lib/shiraz-runtime/usr/art/bin/dalvikvm")
        && executable(&if cfg!(target_arch = "aarch64") {
            "/usr/local/lib/shiraz-runtime/usr/lib/ld-linux-aarch64.so.1"
        } else {
            "/usr/local/lib/shiraz-runtime/usr/lib/ld-linux-x86-64.so.2"
        })
        && [
            "/usr/local/lib/shiraz-runtime/usr/share/shiraz/shiraz-framework.jar",
            "/usr/local/lib/shiraz-runtime/usr/share/shiraz/framework-res.apk",
        ]
        .iter()
        .all(|p| Path::new(p).is_file())
}

// 對應上游 runtime_dir_plan 的 layout 3。只讀中繼資料，不執行 APK。
fn staged_a4l() -> bool {
    Path::new(A4L_RUN).exists() || Path::new(A4L_RUNTIME).exists()
}

fn staged_missing() -> Vec<&'static str> {
    let mut absent = Vec::new();
    if !executable(&A4L_RUN) {
        absent.push(A4L_RUN);
    }
    let root = Path::new(A4L_RUNTIME);
    let mut data = String::new();
    if File::open(root.join("MANIFEST"))
        .and_then(|f| f.take(65537).read_to_string(&mut data))
        .is_err()
        || data.len() > 65536
    {
        absent.push("MANIFEST");
    } else {
        let field = |key: &str| {
            data.split('\n')
                .take(256)
                .filter(|line| line.len() <= 4096)
                .filter_map(|line| line.split_once('='))
                .find(|(name, _)| *name == key)
                .map(|(_, v)| v)
        };
        if field("layout") != Some("3") {
            absent.push("layout=3");
        }
        if field("arch") != Some(std::env::consts::ARCH) {
            absent.push(std::env::consts::ARCH);
        }
    }
    for file in [
        "art/lib64/libart.so",
        "fw/bcp/framework-minus-apex.jar",
        "fw/aclshims.jar",
        "fw/hostboot.jar",
        "fw/framework-res.apk",
        "art/lib64/libacl_graphics_jni.so",
        "art/lib64/libandroid_runtime.so",
        "art/apex/com.android.art/javalib/core-oj.jar",
    ] {
        if !root.join(file).is_file() {
            absent.push(file);
        }
    }
    absent
}

fn missing(name: &str) -> Vec<&'static str> {
    let mut absent = Vec::new();
    let (programs, files): (&[&'static str], &[&'static str]) = match name {
        "shiraz" if shared_shiraz() => return absent,
        "shiraz" => (
            &[PYTHON],
            &[
                SHIRAZ,
                "/opt/shiraz/build/shiraz-framework.jar",
                "/opt/shiraz/build/framework-res/framework-res.apk",
                "/opt/shiraz/build/libshiraz-host.so",
            ],
        ),
        "a4l" if staged_a4l() => return staged_missing(),
        "a4l" => (
            &[
                A4L,
                "/opt/a4l/build/src/shell/a4l",
                "/opt/aosp/out/host/linux-x86/bin/d8",
            ],
            &[
                "/opt/aosp/out/host/linux-x86/lib64/libart.so",
                "/opt/aosp/out/target/common/obj/JAVA_LIBRARIES/framework-minus-apex_intermediates/classes.jar",
            ],
        ),
        _ => return absent,
    };
    absent.extend(programs.iter().copied().filter(|p| !executable(p)));
    absent.extend(files.iter().copied().filter(|p| !Path::new(p).is_file()));
    if name == "shiraz"
        && ![
            "/opt/shiraz/context/art_standalone/out/host/linux-x86/bin/dalvikvm",
            "/opt/shiraz/context/art_standalone/out/host/linux-x86/bin/dalvikvm64",
        ]
        .iter()
        .any(executable)
    {
        absent.push("dalvikvm");
    }
    if name == "a4l"
        && ![
            "/opt/aosp/prebuilts/jdk/jdk11/linux-x86/bin/javac",
            "/opt/aosp/prebuilts/jdk/jdk17/linux-x86/bin/javac",
        ]
        .iter()
        .any(executable)
    {
        absent.push("AOSP javac");
    }
    absent
}
pub(super) fn inventory() -> Value {
    let mut report = json!({});
    for (name, entry) in [
        ("shiraz", if shared_shiraz() { SHIRAZ_RUN } else { SHIRAZ }),
        ("a4l", if staged_a4l() { A4L_RUN } else { A4L }),
    ] {
        let absent = missing(name);
        report[name] = json!({"entry_present":Path::new(entry).is_file(),"missing":absent,
            "components_present":absent.is_empty()});
    }
    let root = Path::new(A4L_RUNTIME);
    report["a4l"]["mode"] = json!(if staged_a4l() { "staged" } else { "source" });
    if staged_a4l() {
        report["a4l"]["runtime_dir"] = json!(A4L_RUNTIME);
        report["a4l"]["gles_jni"] = json!(root.join("art/lib64/libacl_gles_jni.so").is_file());
        report["a4l"]["webview"] = json!(root.join("webview/webview.apk").is_file());
        report["a4l"]["bionic"] = json!(root.join("bionic/linker64").is_file());
    }
    report
}

pub(super) fn select(name: &str) -> Result<()> {
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請使用一般桌面帳號設定執行器"
    );
    ensure!(
        matches!(
            name,
            "auto" | "direct" | "adapter" | "atl" | "shiraz" | "a4l"
        ),
        "未知的 Android 執行器"
    );
    let absent = missing(name);
    ensure!(absent.is_empty(), "缺少 {name} 元件 {}", absent.join("、"));
    ensure!(
        name == "auto" || super::runtime_for(name).is_some(),
        "未安裝 {name}"
    );
    let path = config().context("缺少家目錄")?;
    let dir = path.parent().context("無效的設定目錄")?;
    std::fs::create_dir_all(dir)?;
    let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
    use std::io::Write;
    writeln!(tmp, "{name}")?;
    tmp.persist(path)?;
    Ok(())
}
pub(super) fn available(name: &str) -> Option<&'static str> {
    if !missing(name).is_empty() {
        return None;
    }
    match name {
        "shiraz" if shared_shiraz() => Some(SHIRAZ_RUN),
        "shiraz" => Some(SHIRAZ),
        "a4l" if staged_a4l() => Some(A4L_RUN),
        "a4l" => Some(A4L),
        _ => None,
    }
}
pub(super) fn shiraz(action: &str, apk: &Path) -> Command {
    let mut cmd = Command::new(PYTHON);
    cmd.current_dir("/opt/shiraz")
        .env("PYTHONPATH", "/opt/shiraz/src")
        .env("PYTHONNOUSERSITE", "1")
        .env("PYTHONDONTWRITEBYTECODE", "1")
        .args(["-m", "shiraz", action])
        .arg(apk);
    cmd
}
#[cfg(target_os = "linux")]
pub(super) fn launch(engine: &str, apk: &Path, private: bool) -> Command {
    match engine {
        SHIRAZ | SHIRAZ_RUN => {
            let mut cmd = if engine == SHIRAZ_RUN {
                let mut cmd = Command::new(engine);
                cmd.arg(apk);
                if private {
                    cmd.args(["--width", "960", "--height", "540"]);
                }
                cmd
            } else {
                shiraz("run", apk)
            };
            if private {
                cmd.env("SDL_VIDEODRIVER", "wayland")
                    .env("SDL_RENDER_DRIVER", "software");
            }
            cmd
        }
        A4L | A4L_RUN => {
            let mut cmd = Command::new(engine);
            cmd.env_remove("ACL_RUNTIME_REEXEC")
                .env_remove("ACL_RUNTIME");
            if engine == A4L_RUN {
                // 避免繼承開發環境的 ART 路徑，混用不同版本的執行庫。
                for (key, _) in env::vars_os() {
                    let name = key.as_encoded_bytes();
                    if name.starts_with(b"ACL_ART_")
                        || name.starts_with(b"ACL_BIONIC_")
                        || matches!(
                            name,
                            b"ACL_SHARED_LIBS" | b"ACL_WEBVIEW_APK" | b"ACL_GRAPHICS_FONT"
                        )
                    {
                        cmd.env_remove(key);
                    }
                }
                cmd.arg("run")
                    .arg(apk)
                    .arg(format!("--runtime={A4L_RUNTIME}"));
            } else {
                cmd.current_dir("/opt/a4l")
                    .env("ACL_ART_HOME", ART_HOME)
                    .env("ACL_BIN", "/opt/a4l/build/src/shell/a4l")
                    .env("ACL_RUN_TIMEOUT", "0")
                    .arg(apk);
            }
            // a4l 以非空字串判定啟用，移除變數又會被上游補成 1。
            cmd.env("ACL_PRESENT_GPU", if private { "" } else { "1" })
                .arg("--present-frames=0");
            cmd
        }
        _ => {
            let mut cmd = Command::new(engine);
            cmd.arg(apk);
            cmd
        }
    }
}
