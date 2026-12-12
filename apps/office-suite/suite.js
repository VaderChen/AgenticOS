"use strict";
const $ = id => document.getElementById(id);
const locales = {
  en:["Open file…","New blank file","Document","Workbook","Presentation","Install the document and presentation engine","Copy command","Check again","Office could not complete the request.","Command copied."],
  zh:["開啟檔案…","新增空白檔案","文件","活頁簿","簡報","安裝文件與簡報引擎","複製指令","重新檢查","無法完成 Office 操作。","已複製指令。"],
  ja:["ファイルを開く…","空白ファイルを作成","文書","ワークブック","プレゼンテーション","文書とプレゼンのエンジンをインストール","コマンドをコピー","再確認","Office の操作を完了できません。","コマンドをコピーしました。"],
  ko:["파일 열기…","빈 파일 만들기","문서","통합 문서","프레젠테이션","문서 및 프레젠테이션 엔진 설치","명령 복사","다시 확인","Office 작업을 완료할 수 없습니다.","명령을 복사했습니다."]
};
const locale = navigator.language.split("-")[0];
const labels = locales[locale] || locales.en;
document.documentElement.lang = locale === "zh" ? "zh-TW" : locale in locales ? locale : "en";
["open","new-heading","word","sheet","slides","setup-heading","copy","check"].forEach((id,index) => { $(id).textContent = labels[index]; });

const host = window.webkit?.messageHandlers?.documentEditor;
const actions = ["open","new-docx","new-xlsx","new-pptx","copy","check"];
let busy = false, runtime = {};
function enable() {
  for (const id of actions) $(id).disabled = !host || busy ||
    (id === "new-docx" && !runtime.docx) || (id === "new-pptx" && !runtime.pptx) ||
    (id === "copy" && !runtime.install);
}
async function request(command) {
  if (!host || busy) return;
  busy = true;
  enable();
  $("state").textContent = "";
  try {
    const response = await host.postMessage(command);
    if (command === "status") {
      runtime = JSON.parse(response);
      if (runtime.error) throw new Error(runtime.error);
      $("install").textContent = runtime.install || "";
      $("setup").hidden = !!(runtime.docx && runtime.pptx);
    } else {
      if (response !== "OK") throw new Error(labels[8]);
      if (command.startsWith("clip\n")) $("state").textContent = labels[9];
    }
  } catch { $("state").textContent = labels[8]; }
  finally { busy = false; enable(); }
}
for (const id of actions.slice(0,4)) $(id).onclick = () => request(id);
$("copy").onclick = () => request("clip\n" + runtime.install);
$("check").onclick = () => request("status");
window.addEventListener("keydown",event => {
  if (!(event.ctrlKey || event.metaKey) || event.altKey || event.isComposing || event.key.toLowerCase() !== "o") return;
  event.preventDefault();
  if (!$("open").disabled) request("open");
});
window.addEventListener("agenticos-editor-close",() => host?.postMessage("close").catch(() => {}));
enable();
request("status");
