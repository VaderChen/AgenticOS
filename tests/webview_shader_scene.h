/* 只用於封裝時預熱。畫面包含一般桌面卡片、文字與可點擊的按鈕。 */
static const char shader_style[] =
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
    "</style>";
static const char shader_card[] =
    "<main><h1>顯示設定</h1><p>Appearance<br>選擇介面色彩</p></main>"
    "<button type='button'>切換色彩</button><script src='/app.js'></script></html>";
static const char shader_script[] =
    "const button=document.querySelector('button');"
    "button.addEventListener('click',()=>button.setAttribute('aria-pressed','true'));"
    "button.setAttribute('aria-pressed','false');";

/* 第二次載入加入瀏覽器原生控制項、向量和畫布，使用不同的按鈕顏色驗證切頁。 */
static const char shader_controls[] =
    "<style>button[aria-pressed=false]{background:#657e3a}"
    "button[aria-pressed=true]{background:#895d3b}</style>"
    "<aside style='position:absolute;left:1px;top:1px;z-index:2'>"
    "<progress></progress><input type=range><input type=checkbox checked>"
    "<svg width=48 height=22><circle cx=20 cy=10 r=9 fill=purple></circle></svg>"
    "<canvas width=60 height=24></canvas></aside>";
static const char shader_paint[] =
    "const ctx=document.querySelector('canvas').getContext('2d');"
    "ctx.fillStyle='teal';ctx.fillRect(2,1,50,18);"
    "ctx.fillStyle='white';ctx.fillText('Text',2,16);";

/* 大面積純色表面測試局部圓角與填色，內容和封裝後的驗證頁各自獨立。 */
static const char shader_surface[] =
    "<!doctype html><meta charset=utf-8><style>html,body,button{margin:0;padding:0;"
    "border:0;width:100%;height:100%}button{background:#676767}</style>"
    "<button id=surface aria-label='切換底色'></button><script src='/app.js'></script>";
static const char shader_surface_script[] =
    "const surface=document.getElementById('surface');"
    "surface.addEventListener('click',()=>{surface.style.background='#174ca2'});"
    "surface.style.background='#339966';";

/* 多欄選項和數字摘要。選取後顯示用量分段，同時重繪被選項目和摘要文字。 */
static const char shader_choices[] =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>*{box-sizing:border-box}body{margin:0;background:var(--aos-canvas);color:var(--aos-text);"
    "font:600 18px system-ui,sans-serif}output{font-size:36px;text-align:right;display:block;"
    "font-variant-numeric:tabular-nums}section{display:grid;grid-template-columns:repeat(4,1fr);"
    "gap:6px;padding:6px}button{font:inherit;border-radius:8px;border:1px solid var(--aos-border);"
    "min-height:44px;color:inherit;background:white}button:active{background:var(--aos-selection)}"
    "button[aria-pressed=true]{color:white;background:var(--aos-accent)}"
    ".detail{max-width:510px;margin:0 auto;padding:12px}.detail output{padding:8px 12px;font-size:38px}"
    ".usage{display:none;height:3px;background:linear-gradient(to right,#087f8c 0 32%,"
    "#f7b538 32% 64%,#c4cbd7 64%)}.detail .usage{display:block}"
    "#state{position:fixed;left:0;top:0;width:4px;height:4px;pointer-events:none}</style>"
    "<main><div class=usage role=img aria-label='用量'></div><output>01</output><section></section></main>"
    "<aside id=state></aside><script src='/app.js'></script>";
static const char shader_choices_script[] =
    "const list=document.querySelector('section'),summary=document.querySelector('output'),"
    "state=document.getElementById('state');"
    "for(const text of ['A','B','C','D','1','2','3','4','E','F','G','H','①','②','③','④']){"
    "const b=document.createElement('button');b.textContent=text;list.append(b)}"
    "list.addEventListener('click',e=>{if(e.target.tagName!=='BUTTON')return;"
    "e.target.setAttribute('aria-pressed','true');list.parentNode.classList.add('detail');"
    "summary.textContent='02';state.style.background='#95643e'});state.style.background='#598462';";
