(() => {
  const sheet=!!$("grid");
  const [insert,formulas,clipboard,font,paragraph,editing,fill,commands,collapse,zoom,date,time,number,occupied]=({
    zh:"插入|公式|剪貼簿|字型|段落|編輯|填滿|搜尋指令|收合功能區|縮放|日期|時間|投影片編號|請選取資料，並在下方或右方保留空白儲存格。",
    ja:"挿入|数式|クリップボード|フォント|段落|編集|フィル|コマンドの検索|リボンを折りたたむ|ズーム|日付|時刻|スライド番号|データを選択し、下か右のセルを空にしてください。",
    ko:"삽입|수식|클립보드|글꼴|단락|편집|채우기|명령 검색|리본 접기|확대/축소|날짜|시간|슬라이드 번호|데이터를 선택하고 아래나 오른쪽 셀을 비워 두세요."
  }[locale] || "Insert|Formulas|Clipboard|Font|Paragraph|Editing|Fill|Search commands|Collapse ribbon|Zoom|Date|Time|Slide number|Select data and leave an empty cell below or to the right.").split("|");
  const ribbon=document.querySelector(".office-ribbon"), heading=ribbon.querySelector("h1");
  const make=(tag,id,text)=>{
    const el=document.createElement(tag);
    el.id=id;
    if(text) el.textContent=text;
    return el;
  };
  const type=sheet?"formulas":"insert";
  const tab=make("button",type+"-tab",sheet?formulas:insert), panel=make("div",type+"-tools");
  tab.className="office-tab";
  tab.role="tab";
  panel.className="office-tools";
  panel.role="tabpanel";
  tab.setAttribute("aria-controls",panel.id);
  panel.setAttribute("aria-labelledby",tab.id);
  $("view-tab").before(tab);
  $("view-tools").before(panel);
  const actions=[];
  for(const name of sheet?["SUM","AVERAGE","COUNT","MAX","MIN"]:["date","time","number"]){
    const b=make("button","insert-"+name.toLowerCase(),({date,time,number})[name]||name);
    b.onclick=()=>officeInsert(name,occupied);
    panel.append(b);
    actions.push(b);
  }
  if(!sheet){
    const box=make("button","insert-box",boxLabels[0]);
    box.onclick=()=>beginBox();
    panel.prepend(box);
    actions.push(box);
    const gallery=make("fieldset","shape-gallery");
    gallery.setAttribute("aria-label",shapeLabels[0]);
    const color=make("input","shape-fill");
    color.type="color";
    color.value="#4472c4";
    color.title=shapeLabels[1];
    color.setAttribute("aria-label",color.title);
    color.oninput=()=>gallery.style.setProperty("--shape-color",color.value);
    for(const [i,preset] of ["rect","roundRect","ellipse","triangle","diamond","rightArrow","star5"].entries()){
      const b=make("button","shape-"+preset);
      b.title=shapeLabels[i+3];
      b.setAttribute("aria-label",b.title);
      b.onclick=()=>beginBox({insert_shape:preset,fill:color.value});
      gallery.append(b);
    }
    gallery.append(color);
    box.before(gallery);
    actions.push(gallery);
  }
  const mark=make("span","office-mark");
  mark.setAttribute("aria-hidden","true");
  ribbon.querySelector(".office-title-row").prepend(mark);
  function sync(){
    const kind=sheet?"xlsx":view?.format || document.body.dataset.officeFormat || "docx";
    ribbon.dataset.kind=kind;
    if(!sheet){
      const format=$("object-tab");
      format.hidden=kind!=="pptx";
      if(format.hidden && format.getAttribute("aria-selected")==="true") $("home-tab").click();
    }
    mark.textContent=({xlsx:"X",docx:"W",pptx:"P"})[kind];
    for(const b of actions){
      b.hidden=(b.id==="insert-number" || b.id==="insert-box" || b.id==="shape-gallery") && kind!=="pptx";
      b.disabled=(b.id==="insert-box" || b.id==="shape-gallery")?$("append-slide").disabled:$("paste").disabled;
    }
  }
  new MutationObserver(sync).observe($("paste"),{attributes:true,attributeFilter:["disabled"]});
  sync();
  function group(caption,ids){
    const row=make("div","group-"+ids[0]);
    row.className="ribbon-group";
    row.setAttribute("role","group");
    row.setAttribute("aria-label",caption);
    for(const id of ids) row.append($(id));
    row.dataset.caption=caption;
    $("home-tools").append(row);
  }
  group(clipboard,["paste","cut","copy",...(sheet?["values","transpose"]:["format-painter"])]);
  if(sheet){
    group(formulas,["manage-names","insert-name"]);
    group(fill,["fill-mode","fill-down","fill-right","fill-up","fill-left"]);
    group(editing,["text-transform","sheet-rename","find"]);
  }else{
    group(insert,["append-slide","append-paragraph"]);
    group(font,["font-size","reset-font-size","change-case","halfwidth","fullwidth","clear-effects","bold","italic","underline","strike","subscript","superscript","font-color","highlight"]);
    group(paragraph,["align-left","align-center","align-right","align-justify","align-inherit","line-spacing","space-before","space-after","indent-left","indent-right","indent-first","outline-level","paragraph-pages"]);
    group(editing,["find"]);
  }
  const fold=make("button","office-collapse","⌃");
  fold.title=collapse+" (Ctrl+F1)";
  fold.setAttribute("aria-label",collapse);
  heading.parentNode.append(fold);
  function compact(value){
    ribbon.classList.toggle("compact",value);
    fold.setAttribute("aria-expanded",!value);
    fold.textContent=value?"⌄":"⌃";
  }
  fold.onclick=()=>compact(!ribbon.classList.contains("compact"));
  compact(false);
  document.addEventListener("keydown",event=>{
    if(event.ctrlKey && event.key==="F1" && !document.querySelector("dialog[open]")){
      event.preventDefault();
      fold.click();
    }
  });
  const search=make("button","office-search","⌕  "+commands);
  heading.after(search);
  const dialog=make("dialog","office-commands"), query=make("input","command-query"), results=make("div","command-results");
  query.placeholder=commands;
  query.type="search";
  query.setAttribute("aria-label",commands);
  dialog.setAttribute("aria-label",commands);
  dialog.append(query,results);
  document.body.append(dialog);
  function matches(){
    results.replaceChildren();
    for(const b of ribbon.querySelectorAll(".office-tools button:not([hidden]):enabled")){
      if(b.closest("fieldset[hidden]")) continue;
      const label=b.getAttribute("aria-label") || b.textContent.trim();
      const section=$(b.closest(".office-tools").getAttribute("aria-labelledby")).textContent;
      if(!label || !(section+" "+label).toLowerCase().includes(query.value.trim().toLowerCase())) continue;
      const item=make("button","",section+"  ›  "+label);
      item.onclick=()=>{dialog.close();if(!b.disabled && !b.hidden) b.click();};
      results.append(item);
    }
  }
  query.oninput=matches;
  dialog.onkeydown=e=>{
    if(e.isComposing) return;
    if(e.key==="Escape"){e.preventDefault();dialog.close();return;}
    if(e.target===query && e.key==="Enter") results.firstElementChild?.click();
    if(e.key==="ArrowDown" || e.key==="ArrowUp"){
      e.preventDefault();
      (e.key==="ArrowUp"?e.target.previousElementSibling||query:e.target===query?results.firstElementChild:e.target.nextElementSibling)?.focus();
    }
  };
  search.onclick=()=>{query.value="";matches();dialog.showModal();query.focus();};
  dialog.onclick=e=>{if(e.target===dialog) dialog.close();};
  const bar=make("div","office-zoom"), slider=make("input","zoom-slider"), reset=make("button","zoom-reset");
  slider.type="range";slider.min=50;slider.max=200;slider.step=10;slider.value=100;
  slider.setAttribute("aria-label",zoom);
  slider.oninput=()=>{
    reset.textContent=slider.value+"%";
    const target=sheet?$("grid"):$("paper");
    if(sheet) target.style.zoom=slider.value/100;
    else $("preview-panel").style.setProperty("--scale",slider.value/100);
  };
  reset.onclick=()=>{slider.value=100;slider.oninput();};
  bar.append(slider,reset);
  document.querySelector("footer").append(bar);
  slider.oninput();
  const tabs = [...document.querySelectorAll(".office-tab")];
  function select(index,focus) {
    compact(false);
    tabs.forEach((tab,position) => {
      const selected = position === index;
      tab.setAttribute("aria-selected",selected);
      tab.tabIndex = selected ? 0 : -1;
      document.getElementById(tab.getAttribute("aria-controls")).hidden = !selected;
    });
    if (focus) tabs[index].focus();
  }
  select(0,false);
  tabs.forEach((tab,index) => {
    tab.ondblclick=()=>compact(true);
    tab.addEventListener("click",() => select(index,false));
    tab.addEventListener("keydown",event => {
      const visible=tabs.filter(item=>!item.hidden);
      const current=visible.indexOf(tab),count=visible.length;
      const next = {ArrowLeft:(current+count-1)%count,ArrowRight:(current+1)%count,Home:0,End:count-1}[event.key];
      if (next === undefined) return;
      event.preventDefault();
      select(tabs.indexOf(visible[next]),true);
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

function bindOfficeInstaller(sheet) {
const [installLabel,installStarted,installFailed] = ({
  zh:["在終端機安裝 Office 與 Python 3","請在終端機完成驗證，安裝後按「重新檢查」。","無法開啟安裝分頁，請檢查終端機分頁數量後重試。"],
  ja:["端末で Office と Python 3 をインストール","端末で認証し、インストール後に再確認してください。","端末のタブ数を確認して再試行してください。"],
  ko:["터미널에서 Office 및 Python 3 설치","터미널에서 인증하고 설치 후 다시 확인하세요.","터미널 탭 수를 확인하고 다시 시도하세요."]
})[locale] || ["Install Office and Python 3 in Terminal","Authenticate in Terminal, then check again after installation.","Could not open Terminal. Check the tab limit and try again."];
$("install-office").textContent = installLabel;
  const button = $("install-office");
  button.onclick = async () => {
    if (!host || busy) return;
    busy = true;
    enable();
    try {
      if (await host.postMessage("install-office") !== "OK") throw Error(installFailed);
      status(sheet ? ({zh:"請在終端機完成安裝後再匯出 PDF。",ja:"端末でインストール後に PDF を出力してください。",ko:"터미널에서 설치 후 PDF로 내보내세요."})[locale] || "Finish installation in Terminal before exporting PDF." : installStarted);
    } catch { status(installFailed); }
    finally { busy = false; enable(); }
  };
}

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
