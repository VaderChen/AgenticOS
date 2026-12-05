"use strict";

const locale = (navigator.language || "en").split("-")[0];
const translations = {
  en: ["New","Open","Save","Save As","Preview","File format","Plain text","Source code","Document text","Working","Untitled","Unsaved changes","Cancel","Discard","Saved","The file changed on disk. Use Save As.","Text exceeds 512 KiB.","Choose a UTF-8 text file.","A file with that name exists.","Unable to open or save the file.","This action requires a newer WebView.","Saved. Disk sync was not confirmed.","Access denied.","Invalid JSON","Document preview"],
  zh: ["新增","開啟","儲存","另存新檔","預覽","檔案格式","純文字","程式碼","文件內容","處理中","未命名","有未儲存的變更","取消","捨棄","已儲存","磁碟上的檔案已變更，請另存新檔。","文件超過 512 KiB。","請選擇 UTF-8 文字檔案。","已有同名檔案。","無法開啟或儲存檔案。","此功能需要新版 WebView。","已儲存，磁碟同步待確認。","無法存取。","JSON 格式有誤","文件預覽"],
  ja: ["新規","開く","保存","別名で保存","プレビュー","ファイル形式","プレーンテキスト","ソースコード","文書のテキスト","処理中","名称未設定","未保存の変更","キャンセル","破棄","保存済み","ファイルが変更されました。別名で保存してください。","文書が 512 KiB を超えています。","UTF-8 テキストファイルを選択してください。","同じ名前のファイルがあります。","ファイルを開くか保存できません。","新しい WebView が必要です。","保存しました。ディスク同期は未確認です。","アクセスできません。","JSON が無効です","文書のプレビュー"],
  ko: ["새 문서","열기","저장","다른 이름으로 저장","미리보기","파일 형식","일반 텍스트","소스 코드","문서 내용","처리 중","제목 없음","저장하지 않은 변경 사항","취소","버리기","저장됨","파일이 변경되었습니다. 다른 이름으로 저장하세요.","문서가 512 KiB를 넘었습니다.","UTF-8 텍스트 파일을 선택하세요.","같은 이름의 파일이 있습니다.","파일을 열거나 저장할 수 없습니다.","새 WebView가 필요합니다.","저장했습니다. 디스크 동기화는 확인되지 않았습니다.","접근할 수 없습니다.","잘못된 JSON","문서 미리보기"],
};
const t = translations[locale] || translations.en;
const $ = id => document.getElementById(id);
const ids = ["new","open","save","copy","render","mode-label","mode-text","mode-code","editor-label",null,null,"changes-title","cancel","discard"];
ids.forEach((id,i) => { if (id) $(id).textContent = t[i]; });
document.documentElement.lang = locale === "zh" ? "zh-TW" : (locale in translations ? locale : "en");
$("working").setAttribute("aria-label", t[9]);
$("page").title = t[24];
const editor = $("editor"), mode = $("mode"), dialog = $("changes");
const host = window.webkit?.messageHandlers?.documentEditor;
const buttons = ["new","open","save","copy"].map($);
const errors = {changed:15, preview_limits:16, unsupported:17, invalid:17, exists:18, permission:22, unavailable:20};
let name = "", saved = "", busy = false, preview = false, renderTask = 0, generation = 0;
let channel = Promise.resolve();
const call = request => {
  const response = channel.then(() => host.postMessage(request));
  channel = response.catch(() => {});
  return response;
};
const status = text => { $("status").textContent = text; };
const dirty = () => editor.value !== saved;

function refresh() {
  $("file").textContent = (name || t[10]) + (dirty() ? " •" : "");
  const before = editor.value.slice(0, editor.selectionStart);
  const line = 1 + (before.match(/\n/g)?.length || 0);
  $("position").textContent = line + ":" + (before.length - before.lastIndexOf("\n"));
}

function format(filename) {
  if (/\.(html?|xhtml)$/i.test(filename)) return "html";
  if (/\.(md|markdown|mkd)$/i.test(filename)) return "md";
  if (/\.json(c|l)?$/i.test(filename)) return /\.json$/i.test(filename) ? "json" : "code";
  if (/\.(c|h|cc|cpp|hpp|cs|m|mm|rs|go|js|mjs|cjs|ts|tsx|jsx|css|scss|less|py|rb|sh|bash|zsh|fish|java|kt|swift|lua|php|sql|xml|toml|ya?ml|ini|conf|vue|svelte|zig|nim|dart|r|pl|exs?|erl|scala|groovy|ps1|bat|cmd|asm|s)$/i.test(filename)
    || /^(Makefile|Dockerfile|Containerfile|CMakeLists\.txt)$/i.test(filename)) return "code";
  return "text";
}

function setDocument(filename, content) {
  name = filename;
  saved = content;
  editor.value = content;
  mode.value = format(name);
  editor.setSelectionRange(0,0);
  refresh();
  schedulePreview();
}

function decision() {
  if (!dirty()) return Promise.resolve(true);
  if (dialog.open) return Promise.resolve(false);
  return new Promise(resolve => {
    dialog.addEventListener("close", () => {
      resolve(dialog.returnValue === "discard");
      dialog.returnValue = "";
    }, {once:true});
    dialog.showModal();
  });
}
$("cancel").onclick = () => dialog.close("cancel");
$("discard").onclick = () => dialog.close("discard");

function result(reply) {
  const separator = reply.indexOf("\n"), header = separator < 0 ? reply : reply.slice(0,separator);
  const [kind, value] = header.split("\t");
  return {kind, value:value || "", body:separator < 0 ? "" : reply.slice(separator+1)};
}

async function operation(command) {
  if (!host) { status(t[20]); return; }
  if (busy || dialog.open || (["open","new","selected"].includes(command) && !(await decision()))) {
    if (command === "selected") await call("skip-selected").catch(() => {});
    return;
  }
  busy = true;
  editor.readOnly = true;
  buttons.forEach(b => { b.disabled = true; });
  $("working").hidden = false;
  status("");
  try {
    const text = editor.value;
    if ((command === "save" || command === "copy") && text.includes("\0")) {
      status(t[17]);
      return;
    }
    const request = command === "copy" || (command === "save" && !name)
      ? "copy\n" + mode.value + "\n" + text
      : command === "save" ? "save\n" + text : command;
    const reply = result(await call(request));
    if (reply.kind === "D") setDocument(reply.value,reply.body);
    else if (reply.kind === "S" || reply.kind === "U") {
      if (reply.value !== name) { name = reply.value; mode.value = format(name); }
      saved = text;
      refresh();
      schedulePreview();
      status(t[reply.kind === "U" ? 21 : 14]);
    } else if (reply.kind === "E") status(t[errors[reply.value] || 19]);
  } catch { status(t[19]); }
  finally {
    busy = false;
    editor.readOnly = false;
    buttons.forEach(b => { b.disabled = false; });
    $("working").hidden = true;
    editor.focus();
  }
}
buttons.forEach(b => b.onclick = () => operation(b.id));
window.addEventListener("agenticos-editor-open",() => operation("selected"));

const tokens = /(\/\*[\s\S]*?\*\/|\/\/[^\n]*|#[^\n]*|<!--[^]*?-->|--[^\n]*)|("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|`(?:\\.|[^`\\])*`)|(\b(?:as|async|await|bool|break|case|catch|char|class|const|continue|def|delete|do|double|else|enum|export|false|fn|for|func|function|if|impl|import|int|interface|let|long|match|mod|namespace|new|nil|null|package|private|public|return|select|sizeof|static|struct|switch|throw|trait|true|try|type|use|using|var|void|while|yield)\b)|(\b(?:0[xob][\da-fA-F]+|\d+(?:\.\d+)?)\b)/g;
function showCode(text, colored) {
  const node = $("source");
  if (!colored || text.length > 150000) { node.textContent = text; return; }
  const fragment = document.createDocumentFragment();
  let offset = 0;
  for (const match of text.matchAll(tokens)) {
    const span = document.createElement("span");
    span.className = match[1] ? "comment" : match[2] ? "literal" : match[3] ? "keyword" : "number";
    span.textContent = match[0];
    fragment.append(text.slice(offset,match.index), span);
    offset = match.index + match[0].length;
  }
  fragment.append(text.slice(offset));
  node.replaceChildren(fragment);
}

function showPage(text, markdown) {
  const parsed = new DOMParser().parseFromString(text,"text/html");
  parsed.querySelectorAll("base,meta,script,iframe,frame,object,embed,link,portal,template,svg,math").forEach(n => n.remove());
  for (const node of parsed.querySelectorAll("*")) {
    for (const {name,value} of Array.from(node.attributes)) {
      if (/^on|^(srcdoc|srcset|action|formaction|target|ping|poster|background)$/i.test(name)
        || (name === "href" && !value.startsWith("#"))
        || (name === "src" && !/^data:image\/(png|jpeg|gif|webp|avif);base64,/i.test(value))) node.removeAttribute(name);
    }
  }
  const css = markdown ? "<style>body{margin:16px;font:16px/1.55 sans-serif;overflow-wrap:anywhere}pre,code{background:#eef0f4}pre{padding:10px;overflow:auto}table{border-collapse:collapse}td,th{border:1px solid #acb4c0;padding:4px 8px}img{max-width:100%}</style>" : "";
  parsed.head.insertAdjacentHTML("afterbegin","<meta charset=utf-8><meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none';style-src 'unsafe-inline';img-src data:;form-action 'none';base-uri 'none'\">"+css);
  $("page").srcdoc = "<!doctype html>" + parsed.documentElement.outerHTML;
}

function schedulePreview() {
  clearTimeout(renderTask);
  const current = ++generation;
  if (!preview) return;
  renderTask = setTimeout(async () => {
    const type = mode.value, text = editor.value;
    let markup = type === "html" ? text : null, source = text;
    if (type === "md" && host) {
      try {
        const reply = result(await call("markdown\n" + text));
        if (reply.kind === "M") markup = reply.body;
        else if (reply.kind === "E" && current === generation) status(t[errors[reply.value] || 19]);
      } catch {}
    }
    if (current !== generation) return;
    if (type === "json") {
      try { source = JSON.stringify(JSON.parse(text),null,2); if ($("status").textContent === t[23]) status(""); }
      catch { if (text.trim()) status(t[23]); }
    }
    $("page").hidden = markup === null;
    $("source").hidden = markup !== null;
    if (markup === null) showCode(source,type === "code" || type === "json");
    else showPage(markup,type === "md");
  },240);
}

$("render").onclick = () => {
  preview = !preview;
  $("render").setAttribute("aria-pressed",String(preview));
  $("preview").hidden = !preview;
  $("panes").classList.toggle("split",preview);
  schedulePreview();
};
mode.onchange = schedulePreview;
editor.addEventListener("input",() => {refresh(); schedulePreview();});
editor.addEventListener("select",refresh);
editor.addEventListener("keyup",refresh);
editor.addEventListener("click",refresh);

window.addEventListener("agenticos-editor-close",async () => {
  if (!host) return;
  const close = !busy && await decision();
  await call(close ? "close" : "stay").catch(() => {});
});
document.addEventListener("keydown",async event => {
  if ((!event.ctrlKey && !event.metaKey) || event.altKey || event.isComposing || dialog.open) return;
  const key = event.key.toLowerCase();
  if (key === "s" || key === "o" || key === "n") {
    event.preventDefault();
    operation(key === "s" ? (event.shiftKey ? "copy" : "save") : key === "o" ? "open" : "new");
  } else if (host && event.target === editor && !busy && ["c","x","v"].includes(key)) {
    event.preventDefault();
    const start = editor.selectionStart, end = editor.selectionEnd, before = editor.value;
    try {
      const reply = result(await call(key === "v" ? "paste" : "clip\n" + before.slice(start,end)));
      if (!busy && editor.value === before && editor.selectionStart === start && editor.selectionEnd === end) {
        if (key === "v" && reply.kind === "P") editor.setRangeText(reply.body,start,end,"end");
        if (key === "x" && reply.kind === "OK") editor.setRangeText("",start,end,"end");
        refresh();
        schedulePreview();
      }
    } catch {}
  }
});
refresh();
if (!host) status(t[20]);
