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
  const [title, label, hint, error, cancel, total] = ({
    zh:["匯出指定頁面","頁碼","以逗號分隔頁碼或範圍，例如 1, 3-5, 8。","請輸入 1 至 99999 的頁碼，依序排列且不可重複。","取消","選取頁數"],
    ja:["ページを指定して出力","ページ番号","カンマで区切って入力します。例 1, 3-5, 8","1～99999 の範囲で重複せずに昇順で入力してください。","キャンセル","選択ページ数"],
    ko:["선택한 페이지 내보내기","페이지 번호","쉼표로 구분하세요. 예시 1, 3-5, 8","1~99999 사이의 페이지 번호를 중복 없이 오름차순으로 입력하세요.","취소","선택한 페이지 수"]
  })[locale] || ["Export selected pages","Pages","Separate pages or ranges with commas, e.g. 1, 3-5, 8.","Use pages 1 to 99999 in ascending order without overlaps.","Cancel","Selected pages"];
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
    <div style="display:flex;align-items:center;justify-content:space-between">
      <label for="pdf-pages">${label}</label>
      <output id="pdf-count" for="pdf-pages" style="font-variant-numeric:tabular-nums"></output>
    </div>
    <input id="pdf-pages" aria-describedby="pdf-hint" placeholder="1, 3-5, 8" autocomplete="off" autofocus style="min-width:0;padding:8px;font:inherit;color:inherit;background:var(--surface,var(--paper));border:1px solid var(--line);border-radius:6px">
    <small id="pdf-hint" aria-live="polite">${hint}</small>
    <div class="actions" style="justify-content:flex-end;margin-top:6px">
      <button type="button">${cancel}</button><button type="submit" class="primary">${button.textContent}</button>
    </div></form>`;
  document.body.append(modal);
  const field = $("pdf-pages"), help = $("pdf-hint");
  const count = $("pdf-count");
  function selection() {
    let previous = 0, pages = 0;
    const ranges = [];
    for (const item of field.value.split(/[,，、]/)) {
      const match = /^([1-9]\d{0,4})(?:\s*-\s*([1-9]\d{0,4}))?$/.exec(item.trim());
      if (!match) return;
      const start = Number(match[1]), end = Number(match[2] || match[1]);
      if (start <= previous || end < start) return;
      pages += end - start + 1;
      previous = end;
      ranges.push(start === end ? start : start + "-" + end);
    }
    count.textContent = total + " · " + pages;
    return ranges.join(",");
  }
  field.oninput = () => {
    field.removeAttribute("aria-invalid");
    help.textContent = hint;
    count.textContent = "";
    selection();
  };
  range.onclick = () => {
    field.value = "";
    field.oninput();
    modal.showModal();
  };
  modal.querySelector("button").onclick = () => modal.close();
  modal.onsubmit = event => {
    event.preventDefault();
    const pages = selection();
    if (!pages) {
      field.setAttribute("aria-invalid","true");
      help.textContent = error;
      field.select();
      return;
    }
    modal.close();
    if (!button.disabled) operation("pdf",{pdf_pages:pages});
  };
}
