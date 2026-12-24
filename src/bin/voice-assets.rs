use agenticos::device::voice::library_name;
use anyhow::{Context, Result, bail, ensure};
use reqwest::blocking::Client;
use sha2::{Digest, Sha256};
use std::{
    env,
    fs::{self, File},
    io::{self, Read, Seek, Write},
    path::{Component, Path, PathBuf},
    time::Duration,
};
use tempfile::tempdir_in;
use zip::ZipArchive;
struct Asset {
    name: &'static str,
    url: &'static str,
    sha: &'static str,
    archive: &'static str,
    library: bool,
}
impl Asset {
    fn install(&self, dir: &Path, cache: Option<&Path>, client: &Client) -> Result<()> {
        let dest = dir.join(self.name);
        let marker = if self.library {
            dest.clone()
        } else {
            dest.join("am/final.mdl")
        };
        if marker.is_file() {
            return Ok(());
        }
        let temp = tempdir_in(dir)?;
        let mut source: Box<dyn Read> = if let Some(cache) = cache {
            Box::new(File::open(cache.join(self.archive))?)
        } else {
            Box::new(client.get(self.url).send()?.error_for_status()?)
        };
        let mut archive = tempfile::tempfile_in(temp.path())?;
        let mut hash = Sha256::new();
        let mut buf = [0; 65536];
        loop {
            let n = source.read(&mut buf)?;
            if n == 0 {
                break;
            }
            hash.update(&buf[..n]);
            archive.write_all(&buf[..n])?;
        }
        ensure!(
            format!("{:x}", hash.finalize()) == self.sha,
            "{} SHA-256 不符",
            self.name
        );
        archive.rewind()?;
        let mut zip = ZipArchive::new(archive)?;
        let target = temp.path().join("asset");
        for i in 0..zip.len() {
            let mut entry = zip.by_index(i)?;
            let name = entry.enclosed_name().context("封裝路徑無效")?;
            if entry.is_dir() {
                continue;
            }
            let mut components = name.components();
            ensure!(
                matches!(components.next(), Some(Component::Normal(_))),
                "封裝路徑無效"
            );
            let rel = components.as_path();
            if rel.as_os_str().is_empty() {
                continue;
            }
            ensure!(
                rel.components().all(|c| matches!(c, Component::Normal(_))),
                "封裝路徑無效"
            );
            let out = if self.library {
                if rel != Path::new(self.name) {
                    continue;
                }
                target.clone()
            } else {
                target.join(rel)
            };
            fs::create_dir_all(out.parent().context("資源缺少目錄")?)?;
            io::copy(&mut entry, &mut File::create(out)?)?;
        }
        let extracted = if self.library {
            target.clone()
        } else {
            target.join("am/final.mdl")
        };
        ensure!(extracted.is_file(), "封裝缺少預期的資源");
        if let Err(e) = fs::rename(target, &dest)
            && !marker.is_file()
        {
            return Err(e.into());
        }
        Ok(())
    }
}
fn main() -> Result<()> {
    let mut args = env::args_os().skip(1);
    let mut cache = None;
    let mut models_only = false;
    while let Some(arg) = args.next() {
        if arg == "--models-only" {
            models_only = true;
        } else if arg == "--cache" || arg == "-cache" {
            cache = Some(PathBuf::from(args.next().context("缺少快取目錄")?));
        } else if arg == "--help" || arg == "-h" {
            println!("voice-assets [--cache ZIP目錄] [--models-only]");
            return Ok(());
        } else {
            bail!("未知的語音資源參數");
        }
    }
    let lib = match (env::consts::OS, env::consts::ARCH) {
        ("macos", "aarch64" | "x86_64") => (
            "https://github.com/alphacep/vosk-api/releases/download/v0.3.42/vosk-osx-0.3.42.zip",
            "65395f196c9d0583d79949142b25560acaf9c295f36284e18433097f3adb0ea1",
            "vosk-native-mac.zip",
        ),
        ("linux", "x86_64") => (
            "https://github.com/alphacep/vosk-api/releases/download/v0.3.45/vosk-linux-x86_64-0.3.45.zip",
            "bbdc8ed85c43979f6443142889770ea95cbfbc56cffb5c5dcd73afa875c5fbb2",
            "vosk-native-linux-X64.zip",
        ),
        ("linux", "aarch64") => (
            "https://github.com/alphacep/vosk-api/releases/download/v0.3.45/vosk-linux-aarch64-0.3.45.zip",
            "45e95d37755deb07568e79497d7feba8c03aee5a9e071df29961aa023fd94541",
            "vosk-native-linux-ARM64.zip",
        ),
        _ => bail!("不支援的主機"),
    };
    let assets = [
        Asset {
            name: "en",
            url: "https://alphacephei.com/vosk/models/vosk-model-small-en-us-0.15.zip",
            sha: "30f26242c4eb449f948e42cb302dd7a686cb29a3423a8367f99ff41780942498",
            archive: "model-en.zip",
            library: false,
        },
        Asset {
            name: "zh-TW",
            url: "https://alphacephei.com/vosk/models/vosk-model-small-cn-0.22.zip",
            sha: "3af8b0e7e0f835ae9d414ce5df580237a3cfb08d586c9fbbb0f7ff29ad5b14ba",
            archive: "model.zip",
            library: false,
        },
        Asset {
            name: "ja",
            url: "https://alphacephei.com/vosk/models/vosk-model-small-ja-0.22.zip",
            sha: "efa092d280153a77615e9e0c7d7283e93e600de3d19d3bec686c57ef19d52eac",
            archive: "model-ja.zip",
            library: false,
        },
        Asset {
            name: "ko",
            url: "https://alphacephei.com/vosk/models/vosk-model-small-ko-0.22.zip",
            sha: "eea36124087fed26c59996a4761519458e3bd185e8ea9d9865ad8760c4a1d989",
            archive: "model-ko.zip",
            library: false,
        },
        Asset {
            name: library_name(),
            url: lib.0,
            sha: lib.1,
            archive: lib.2,
            library: true,
        },
    ];
    let dir = Path::new("build/voice");
    fs::create_dir_all(dir)?;
    let client = Client::builder()
        .timeout(Duration::from_secs(240))
        .build()?;
    for asset in assets {
        if models_only && asset.library {
            continue;
        }
        asset.install(dir, cache.as_deref(), &client)?
    }
    println!("本機語音引擎與四語模型已就緒");
    Ok(())
}
