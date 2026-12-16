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
const [installLabel,installStarted,installFailed] = ({
  zh:["在終端機安裝 Office 與 Python 3","請在終端機完成驗證，安裝後按「重新檢查」。","無法開啟安裝分頁，請檢查終端機分頁數量後重試。"],
  ja:["端末で Office と Python 3 をインストール","端末で認証し、インストール後に再確認してください。","端末のタブ数を確認して再試行してください。"],
  ko:["터미널에서 Office 및 Python 3 설치","터미널에서 인증하고 설치 후 다시 확인하세요.","터미널 탭 수를 확인하고 다시 시도하세요."]
})[locale] || ["Install Office and Python 3 in Terminal","Authenticate in Terminal, then check again after installation.","Could not open Terminal. Check the tab limit and try again."];
$("install-office").textContent = installLabel;
const actions = ["open","new-docx","new-xlsx","new-pptx","copy","check","install-office"];
let busy = false, runtime = {};
function enable() {
  for (const id of actions) $(id).disabled = !host || busy ||
    (id === "new-docx" && !runtime.docx) || (id === "new-pptx" && !runtime.pptx) ||
    ((id === "copy" || id === "install-office") && !runtime.install);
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
      $("setup").hidden = !!(["docx","pptx","python3","calc","pdf"].every(key => runtime[key] !== false) && runtime.docx && runtime.pptx);
    } else {
      if (response !== "OK") throw new Error(labels[8]);
      if (command === "install-office") $("state").textContent = installStarted;
      if (command.startsWith("clip\n")) $("state").textContent = labels[9];
    }
  } catch { $("state").textContent = command === "install-office" ? installFailed : labels[8]; }
  finally { busy = false; enable(); }
}
for (const id of actions.slice(0,4)) $(id).onclick = () => request(id);
$("install-office").onclick = () => request("install-office");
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
