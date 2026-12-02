/* 只用於封裝時預熱。畫面包含一般桌面卡片、文字與可點擊的按鈕。 */
static const char shader_scene[] =
    "<!doctype html><html lang='zh-Hant'><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<style>*{box-sizing:border-box}body{margin:0;font:16px sans-serif;color:#222c39;"
    "background:linear-gradient(125deg,#e2edf2,#f6e4d7)}"
    "main{position:absolute;inset:20px 25px;border-radius:20px;background:#ffffffed;"
    "border:1px solid #d4dce3;box-shadow:0 6px 18px #29344835;padding:24px}"
    "h1{margin:0 0 9px;font-size:23px}p{margin:0;color:#556171;line-height:1.5}"
    "button{position:absolute;left:48px;top:156px;width:384px;height:64px;"
    "border:0;border-radius:14px;background:#9ba5a9;color:white;text-align:left;"
    "padding-left:65px;font:600 17px sans-serif;box-shadow:0 2px 5px #13233728}"
    "button[aria-pressed=false]{background:#21736a}button[aria-pressed=true]{background:#6536c1}"
    "</style><main><h1>顯示設定</h1><p>Appearance<br>選擇介面色彩</p></main>"
    "<button type='button'>切換色彩</button><script src='/app.js'></script></html>";
static const char shader_script[] =
    "const button=document.querySelector('button');"
    "button.addEventListener('click',()=>button.setAttribute('aria-pressed','true'));"
    "button.setAttribute('aria-pressed','false');";
