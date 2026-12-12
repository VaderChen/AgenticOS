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
  const [title, label, hint, error, cancel] = ({
    zh:["匯出指定頁面","頁碼","輸入單頁或連續頁碼，例如 2 或 2-5。","請輸入 1 至 99999 的頁碼，結束頁不可小於起始頁。","取消"],
    ja:["ページを指定して出力","ページ番号","例：2 または 2-5","1～99999 の範囲で開始ページから順に入力してください。","キャンセル"],
    ko:["선택한 페이지 내보내기","페이지 번호","예시 2 또는 2-5","1~99999 사이의 페이지 번호를 오름차순으로 입력하세요.","취소"]
  })[locale] || ["Export selected pages","Pages","Enter a page or range, such as 2 or 2-5.","Use page numbers from 1 to 99999 in ascending order.","Cancel"];
  const range = document.createElement("button");
  range.id = "pdf-range";
  range.textContent = "▾";
  range.title = title;
  range.setAttribute("aria-label",title);
  range.setAttribute("aria-haspopup","dialog");
  const group = document.createElement("span");
  group.style.display = "inline-flex";
  button.style.borderRadius = "6px 0 0 6px";
  range.style.cssText = "border-radius:0 6px 6px 0;border-left:0;min-width:30px";
  group.append(button,range);
  $("save").after(group);

  const modal = document.createElement("dialog");
  modal.setAttribute("aria-labelledby","pdf-heading");
  modal.innerHTML = `<form style="display:grid;gap:10px;width:min(300px,72vw)">
    <strong id="pdf-heading" style="font-size:1.15em">${title}</strong>
    <label for="pdf-pages">${label}</label>
    <input id="pdf-pages" aria-describedby="pdf-hint" placeholder="2-5" autocomplete="off" autofocus style="min-width:0;padding:8px;font:inherit">
    <small id="pdf-hint" aria-live="polite">${hint}</small>
    <div class="actions" style="justify-content:flex-end;margin-top:6px">
      <button type="button">${cancel}</button><button type="submit" class="primary">${button.textContent}</button>
    </div></form>`;
  document.body.append(modal);
  const field = $("pdf-pages"), help = $("pdf-hint");
  range.onclick = () => {
    field.value = "";
    field.removeAttribute("aria-invalid");
    help.textContent = hint;
    modal.showModal();
  };
  modal.querySelector("button").onclick = () => modal.close();
  modal.onsubmit = event => {
    event.preventDefault();
    const pages = field.value.trim();
    const match = /^([1-9][0-9]{0,4})(?:-([1-9][0-9]{0,4}))?$/.exec(pages);
    if (!match || (match[2] && Number(match[2]) < Number(match[1]))) {
      field.setAttribute("aria-invalid","true");
      help.textContent = error;
      field.select();
      return;
    }
    modal.close();
    if (!button.disabled) operation("pdf",{pdf_pages:pages});
  };
}
