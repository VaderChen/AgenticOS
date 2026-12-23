//! 下載的 APK 只提供資產資料。JNI 測試函式由 tests/android_native/assets.c 建置。
use super::*;
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;

fn check_file(
    app: &mut App,
    manager: u32,
    buf: u32,
    name: &str,
    size: usize,
    crc: u32,
) -> Result<()> {
    let key = app.string(name)?;
    let stream = app.asset_api(
        "open",
        "(Ljava/lang/String;)Ljava/io/InputStream;",
        &[manager, key],
    )?;
    app.asset_stream("mark", "(I)V", &[stream, i32::MAX as u32])?;
    let mut hasher = crc32fast::Hasher::new();
    let mut total = 0;
    let mut last = None;
    let read = Member::new(archive::ASSET_STREAM, "read", "([B)I");
    loop {
        let count = app.platform_call(&read, &[stream, buf])? as u32;
        if count == u32::MAX {
            break;
        }
        total += count as usize;
        ensure!(count > 0 && total <= size, "讀取範圍不符");
        let bytes = &app.obj(buf)?.bytes[..count as usize];
        hasher.update(bytes);
        last = bytes.last().copied();
    }
    ensure!(
        (total, hasher.finalize()) == (size, crc),
        "Java 資產長度或 CRC 不符"
    );
    app.asset_stream("reset", "()V", &[stream])?;
    if let Some(last) = last {
        let n = (size - 1) as u32;
        ensure!(
            app.asset_stream("skip", "(J)J", &[stream, n, 0])? == u64::from(n)
                && app.asset_stream("available", "()I", &[stream])? == 1
                && app.asset_stream("read", "()I", &[stream])? == u64::from(last),
            "重新定位失敗"
        );
    }
    app.asset_stream("close", "()V", &[stream])?;

    let path = app.array("[B", name.len())?;
    app.obj_mut(path)?.bytes.copy_from_slice(name.as_bytes());
    let call = Member::new(
        "Lorg/example/Direct;",
        "assetCrc",
        "(Landroid/content/res/AssetManager;[B)J",
    );
    let result = app.native_call(&call, 0, &[manager, path])?;
    ensure!(
        result == ((size as u64) << 32) | u64::from(crc),
        "NDK 資產長度或 CRC 不符，得到 {result:#x}"
    );
    Ok(())
}

#[test]
#[ignore = "需下載固定版本 APK，建置 assets.apk 與同架構原生助手"]
fn downloaded_assets() -> Result<()> {
    let samples = std::env::var_os("AOS_ANDROID_SAMPLES")
        .unwrap_or_else(|| "build/android-direct/samples".into());
    let fixtures = std::env::var_os("AOS_ANDROID_FIXTURES")
        .unwrap_or_else(|| "build/android-direct/fixtures".into());
    let mut files = 0;
    let mut packages = 0;
    let mut bytes = 0u64;
    for line in include_str!("../../../../tests/android_samples.tsv").lines() {
        let mut fields = line.split('\t');
        let name = fields.next().unwrap();
        let path = Path::new(&samples).join(name);
        let mut file = std::fs::File::open(&path).with_context(|| path.display().to_string())?;
        let mut hash = Sha256::new();
        std::io::copy(&mut file, &mut hash)?;
        ensure!(
            format!("{:x}", hash.finalize()) == fields.next().unwrap(),
            "APK 雜湊不同 {name}"
        );
        let mut package = package::Package::open(&path).with_context(|| name)?;
        let mut assets = BTreeMap::new();
        for z in
            std::iter::once(&mut package.archive).chain(package.splits.iter_mut().map(|(_, z)| z))
        {
            for i in 0..z.len() {
                let item = z.by_index_raw(i)?;
                if let Some(path) = item.name().strip_prefix("assets/")
                    && !item.is_dir()
                {
                    assets.insert(path.to_owned(), (item.size() as usize, item.crc32()));
                }
            }
        }
        if assets.is_empty() {
            continue;
        }
        let mut app = App::load(&Path::new(&fixtures).join("assets.apk"))?;
        let owner = "Lorg/example/Direct;";
        app.class(owner)?;
        app.load_library("pixel")?;
        app.package = package;
        let ctx = app.named("Landroid/app/Activity;", "")?;
        let manager = app.api(
            &Member::new(
                "Landroid/app/Activity;",
                "getAssets",
                "()Landroid/content/res/AssetManager;",
            ),
            &[ctx],
        )?;
        let buf = app.array("[B", 65536)?;
        for (key, &(len, crc)) in &assets {
            app.started = std::time::Instant::now();
            check_file(&mut app, manager, buf, key, len, crc)
                .with_context(|| format!("{name} 的 {key}"))?;
            bytes += len as u64;
        }
        eprintln!("{name} 通過 {} 個檔案", assets.len());
        files += assets.len();
        packages += 1;
    }
    ensure!(files > 0, "找不到資產");
    eprintln!("Java 與 NDK 均通過 {packages} 份套件，{files} 個檔案，{bytes} 位元組");
    Ok(())
}
