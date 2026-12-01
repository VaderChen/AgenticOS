//! Vosk 使用獨立子行程處理一段 16 kHz、單聲道、16 位元 PCM。
use anyhow::{Context, Result, ensure};
use libloading::Library;
use std::{
    env,
    ffi::{CStr, CString, c_char, c_int, c_void},
    io::{self, Read, Write},
    os::unix::ffi::OsStrExt,
};

type Handle = *mut c_void;
type Report = unsafe extern "C" fn(Handle) -> *const c_char;
fn report(out: &mut impl Write, recognizer: Handle, get: Report) -> Result<()> {
    // Vosk 傳回的字串只借用到下一次辨識呼叫。
    let ptr = unsafe { get(recognizer) };
    ensure!(!ptr.is_null(), "語音引擎未提供結果");
    out.write_all(unsafe { CStr::from_ptr(ptr) }.to_bytes())?;
    out.write_all(b"\n")?;
    Ok(())
}
fn main() -> Result<()> {
    let mut args = env::args_os().skip(1);
    let library = args.next().context("缺少 Vosk 函式庫路徑")?;
    let model_path = CString::new(args.next().context("缺少模型路徑")?.as_bytes())?;
    ensure!(args.next().is_none(), "參數過多");
    // 函式簽名對應 Vosk C API。函式庫的生命週期包含所有模型與辨識器操作。
    unsafe {
        let lib = Library::new(library)?;
        let log = lib.get::<unsafe extern "C" fn(c_int)>(b"vosk_set_log_level")?;
        let new_model =
            lib.get::<unsafe extern "C" fn(*const c_char) -> Handle>(b"vosk_model_new")?;
        let free_model = lib.get::<unsafe extern "C" fn(Handle)>(b"vosk_model_free")?;
        let new_rec =
            lib.get::<unsafe extern "C" fn(Handle, f32) -> Handle>(b"vosk_recognizer_new")?;
        let free_rec = lib.get::<unsafe extern "C" fn(Handle)>(b"vosk_recognizer_free")?;
        let accept = lib.get::<unsafe extern "C" fn(Handle, *const c_char, c_int) -> c_int>(
            b"vosk_recognizer_accept_waveform",
        )?;
        let partial = lib.get::<Report>(b"vosk_recognizer_result")?;
        let complete = lib.get::<Report>(b"vosk_recognizer_final_result")?;
        log(-1);
        let model = new_model(model_path.as_ptr());
        ensure!(!model.is_null(), "無法載入語音模型");
        let rec = new_rec(model, 16000.0);
        if rec.is_null() {
            free_model(model);
            anyhow::bail!("無法建立語音辨識器");
        }
        let result = (|| -> Result<()> {
            let mut input = io::stdin().lock();
            let mut out = io::stdout().lock();
            let mut buf = [0u8; 8000];
            loop {
                let n = input.read(&mut buf)?;
                if n == 0 {
                    break;
                }
                let status = accept(rec, buf.as_ptr().cast(), n as c_int);
                ensure!(status >= 0, "語音解碼失敗");
                if status > 0 {
                    report(&mut out, rec, *partial)?;
                }
            }
            report(&mut out, rec, *complete)
        })();
        free_rec(rec);
        free_model(model);
        result
    }
}
