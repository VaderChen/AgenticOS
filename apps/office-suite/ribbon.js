(() => {
  const tabs = [...document.querySelectorAll(".office-tab")];
  function select(index,focus) {
    tabs.forEach((tab,position) => {
      const selected = position === index;
      tab.setAttribute("aria-selected",selected);
      tab.tabIndex = selected ? 0 : -1;
      document.getElementById(tab.getAttribute("aria-controls")).hidden = !selected;
    });
    if (focus) tabs[index].focus();
  }
  tabs.forEach((tab,index) => {
    tab.addEventListener("click",() => select(index,false));
    tab.addEventListener("keydown",event => {
      const next = {ArrowLeft:(index+tabs.length-1)%tabs.length,ArrowRight:(index+1)%tabs.length,Home:0,End:tabs.length-1}[event.key];
      if (next === undefined) return;
      event.preventDefault();
      select(next,true);
    });
  });
})();

(() => {
  const words = {
    en: ["Quick Access Toolbar", "Undo", "Redo"],
    zh: ["快速存取工具列", "復原", "重做"],
    ja: ["クイック アクセス ツール バー", "元に戻す", "やり直し"],
    ko: ["빠른 실행 도구 모음", "실행 취소", "다시 실행"]
  };
  const [group, undo, redo] = words[document.documentElement.lang.split("-")[0]] || words.en;
  document.querySelector(".office-quick-actions").setAttribute("aria-label", group);
  const save = document.getElementById("update");
  document.getElementById("quick-save").onclick = () => save.click();
  for (const [id, label] of [["quick-save", save.textContent], ["undo", undo], ["redo", redo]]) {
    const button = document.getElementById(id);
    button.textContent = label;
    button.title = label;
  }
  document.addEventListener("keydown", event => {
    if (event.defaultPrevented || event.isComposing || event.altKey ||
        event.ctrlKey === event.metaKey || document.querySelector("dialog[open]")) return;
    const key = event.key.toLowerCase();
    if (key !== "z" && (key !== "y" || event.shiftKey)) return;
    // 數字欄等控制項沿用瀏覽器自己的輸入歷程。
    if (event.target.matches?.("input, [contenteditable=true]")) return;
    const button = document.getElementById(key === "z" && !event.shiftKey ? "undo" : "redo");
    event.preventDefault();
    if (!button.disabled) button.click();
  });
})();

function installPdf() {
  const button = document.createElement("button");
  button.id = "pdf";
  button.textContent = ({zh:"匯出 PDF",ja:"PDF に書き出す",ko:"PDF로 내보내기"})[locale] || "Export PDF";
  button.onclick = () => operation("pdf");
  $("save").after(button);
}
