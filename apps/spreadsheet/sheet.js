"use strict";
const createElement = tag => document.createElement(tag);
const $ = id => document.getElementById(id);
const aria = (element,name,value) => element.setAttribute("aria-"+name,value);
const dialogOpen = () => document.querySelector("dialog[open]");
const locale = navigator.language.split("-")[0];
installPdf();
const translations = JSON.parse($("office-translations").content.textContent);
const t = translations[locale] || translations.en;
// 補充的四語標籤依序為繁中、日、韓、英。只拆解當前語言。
const languageIndex = ({zh:0,ja:1,ko:2})[locale] ?? 3;
const labels = (...sets) => sets[languageIndex].split("|");
document.documentElement.lang = locale === "zh" ? "zh-TW" : locale in translations ? locale : "en";
const ids = ["new","open","save","sheet-label","input-label","apply","up","down","left","right","confirm-title","cancel","discard"];
ids.forEach((id, i) => { $(id).textContent = t[i]; });
["file-tab","home-tab","view-tab","office-home","cut","copy","paste","update","sheet-add","sheet-rename"].forEach((id,index) => { $(id).textContent = t[20+index]; });
$("sheet-name-title").textContent = t[29];
$("sheet-name-label").textContent = t[30];
$("sheet-name-ok").textContent = t[31];
$("sheet-name-cancel").textContent = t[11];
// 原生文件橋接一次處理一筆請求。輪到背景查詢時先排除過期的搜尋與選區。
const bridge = window.webkit?.messageHandlers?.documentEditor;
let pendingRead=Promise.resolve();
const host = bridge && {postMessage(message,current){
  const result=pendingRead.then(()=>!current || current() ? bridge.postMessage(message) : null);
  pendingRead=result.catch(()=>{});
  return result;
}};
const input = $("input"), dialog = $("confirm"), grid = $("grid"), sheetPicker = $("sheet");
const sheetTabs = $("sheet-tabs"), nameDialog = $("sheet-name-dialog"), sheetName = $("sheet-name");
let tabChange = null;
const fillLabels = labels(
  "向下填滿|向右填滿|向上填滿|向左填滿|無法填滿，請檢查範圍與來源。",
  "下方向へコピー|右方向へコピー|上方向へコピー|左方向へコピー|コピー元と範囲を確認してください。",
  "아래쪽 채우기|오른쪽 채우기|위쪽 채우기|왼쪽 채우기|원본과 범위를 확인하세요.",
  "Fill down|Fill right|Fill up|Fill left|Cannot fill. Check the source and range."
);
const fillMode = createElement("select");
const modes = labels(
  "一般填滿|等差數列|等比數列|只填空白|線性內插|線性趨勢|編號遞增|每天|週一至週五|每週|每月|每季|每年|月底|月底平日|循環長度",
  "通常のコピー|等差数列|等比数列|空白のみ|線形補間|線形トレンド|連番|毎日|平日|毎週|毎月|四半期|毎年|月末|月末の平日|周期",
  "일반 채우기|등차수열|등비수열|빈 셀만|선형 보간|선형 추세|일련번호|매일|평일|매주|매월|분기별|매년|월말|마지막 평일|반복 주기",
  "Normal fill|Linear series|Growth series|Fill blanks only|Linear interpolation|Linear trend|Serial IDs|Daily|Weekdays|Weekly|Monthly|Quarterly|Yearly|Month end|Last weekday|Cycle length"
);
fillMode.id = "fill-mode";
aria(fillMode,"label",modes.join(" / "));
const fillKeys = ["","series","growth","blanks_only","interpolate","trend","serial","day","weekday","week","month","quarter","year","month_end","last_weekday"];
fillKeys.forEach((key,i)=>fillMode.add(new Option(modes[i],key)));
for (let i=2;i<=31;i++) fillMode.add(new Option(modes[fillKeys.length]+" "+i,i));
$("sheet-rename").before(fillMode);
const fillIds = ["fill-down","fill-right","fill-up","fill-left"];
for (const [i,id] of fillIds.entries()) {
  const button = createElement("button");
  button.id = button.dataset.aosIcon = id;
  if (i < 2) aria(button,"keyshortcuts",i ? "Control+R Meta+R" : "Control+D Meta+D");
  $("sheet-rename").before(button);
  button.textContent = fillLabels[i];
  aria(button,"description","Shift · "+modes[1]+" · Alt/⌥ · "+modes[fillKeys.indexOf("blanks_only")]);
  button.onclick = event => fill(id.slice(5),event.shiftKey ? "series" : event.altKey ? "blanks_only" : fillMode.value);
}
const extraPaste=createElement("button");
extraPaste.id=extraPaste.dataset.aosIcon="transpose";
$("values").after(extraPaste);
const [valuesLabel,transposeLabel,skipLabel]=labels(
  "只貼上值|轉置貼上|略過空白",
  "値のみ貼り付け|行列を入れ替えて貼り付け|空白セルを無視",
  "값만 붙여넣기|행과 열을 바꿔 붙여넣기|빈 셀 건너뛰기",
  "Paste values|Paste transposed|Skip blanks"
);
$("values").textContent=valuesLabel;
extraPaste.textContent=transposeLabel;
for (const id of ["paste","values","transpose"]) {
  aria($(id),"description","Shift · "+skipLabel);
  $(id).onclick=e=>clipboard("v",false,id==="values",id==="transpose",e.shiftKey);
}
const textTools = createElement("select");
const textLabels = labels(
  "文字整理|去除首尾空白|合併多餘空白|轉為大寫|轉為小寫|無法整理文字，請檢查選區及內容長度。",
  "テキスト整形|前後の空白を削除|連続する空白をまとめる|大文字に変換|小文字に変換|選択範囲と文字数を確認してください。",
  "텍스트 정리|앞뒤 공백 제거|연속 공백 줄이기|대문자로 변환|소문자로 변환|선택 범위와 텍스트 길이를 확인하세요.",
  "Text cleanup|Trim outer whitespace|Collapse whitespace|Uppercase|Lowercase|Check the selection and text length."
);
textTools.id = "text-transform";
aria(textTools,"label",textLabels[0]);
["","trim","compact","upper","lower"].forEach((key,i)=>textTools.add(new Option(textLabels[i],key)));
textTools.options[0].disabled = true;
textTools.onchange = () => {
  const mode = textTools.value;
  textTools.selectedIndex = 0;
  if (!mode || busy || !view || anchor?.axis) return;
  const {sheet,row,column} = sheetLocation();
  const area = selection || {sheet,row,column,bottom:row,right:column};
  return operation("page",{text_transform:{...area,mode}});
};
$("sheet-rename").before(textTools);
const controls = ["text-transform","manage-names","values","transpose",...fillIds,"office-home","new","open","update","save","pdf","pdf-range","apply","up","down","left","right","sheet","cut","copy","paste","sheet-add","sheet-rename"].map($);
const rowLimit = 1048576, columnLimit = 16384, pageRows = 28, pageColumns = 12;
const editHistory = new OfficeEditHistory();
let savedFormats = new Map();
let sheetSteps = [];
const plainFormat = Object.freeze({});
let changes = new Map();
let view = null, active = [0,0], busy = false, lastInput = "", timer = 0;
let needsRecalc = false;
let undoneDraft = null;
function status(text) { $("file-state").textContent = text; }
function dirty() { return sheetSteps.length > 0 || changes.size > 0 || input.value !== lastInput; }
function canUndo() {
  const last = editHistory.peekUndo;
  return !!last && (!last.operation || sheetSteps.at(-1) === last);
}
function updateHistoryControls() {
  const draft = input.value !== lastInput;
  $("quick-save").disabled = busy || !view;
  $("undo").disabled = busy || !view || (!draft && !canUndo());
  $("redo").disabled = busy || !view || draft || (undoneDraft === null && !editHistory.canRedo);
}
function updateTitle() {
  $("file").textContent = (view?.name || t[13]) + (dirty() ? " •" : "");
  updateHistoryControls();
  updateInsertName();
}
function cellKey(sheet,row,column) { return [sheet,row,column].join(","); }
function pruneFormats() {
  const live = new Set(changes.keys());
  for (const entry of editHistory) if (!entry.operation) {
    for (const edit of entry.cells || [entry]) live.add(cellKey(edit.sheet,edit.row,edit.column));
  }
  for (const key of savedFormats.keys()) if (!live.has(key)) savedFormats.delete(key);
}
function columnName(n) {
  let name = "";
  for (; n > 0; n = Math.floor((n - 1)/26)) name = String.fromCharCode(65 + (n - 1)%26) + name;
  return name;
}
function position(r, c) { return columnName(view.column + c) + (view.row + r); }
let anchor = null, selection = null, dragging = null;
const address = $("address"), names = $("names");
const [namesTitle,nameHint,transposeHint]=labels(
  "命名範圍|輸入名稱以命名選取範圍|轉置貼上請用複製，勿剪下。",
  "名前付き範囲|選択範囲の名前を入力|転置にはコピーを使用してください。",
  "이름이 지정된 범위|선택 영역의 이름 입력|행과 열을 바꾸려면 복사하세요.",
  "Named ranges|Name the selection|Copy instead of cutting to transpose."
);
aria(names,"label",namesTitle);
names.onchange=()=>{
  const name=names.value;
  names.selectedIndex=0;
  if (name) jump(name);
};
const [goLabel,invalidAddress] = labels(
  "移至儲存格或範圍|請檢查工作表名稱與儲存格位址。",
  "セルまたは範囲に移動|シート名とセル参照を確認してください。",
  "셀 또는 범위로 이동|시트 이름과 셀 주소를 확인하세요.",
  "Go to cell or range|Check the sheet name and cell reference."
);
aria(address,"label",goLabel);
address.title=goLabel+" (Ctrl+G / F5) · A1:B5 · "+nameHint;
aria(address,"description",nameHint);
address.onfocus=()=>{ clearTimeout(timer); address.select(); };
address.onblur=()=>{
  address.value=address.defaultValue;
  address.removeAttribute("aria-invalid");
  if (needsRecalc && !busy) scheduleRecalc();
};
address.oninput=()=>address.removeAttribute("aria-invalid");
address.onkeydown=async event=>{
  if (event.isComposing || busy || !view) return;
  if (event.key==="Escape") {
    event.preventDefault();
    event.stopPropagation();
    gridRows[active[0]].cells[active[1]+1].focus();
    status(dirty() ? t[18] : "");
  } else if (event.key==="Enter") {
    event.preventDefault();
    await jump(address.value,true);
  }
};
async function jump(reference,suggest_name=false) {
    if (busy || !commit()) return;
    try {
      const page = await findSheetPage({go_to:reference,suggest_name,row:undefined,column:undefined});
      if (page.suggested_name) return manageNames(page.suggested_name);
      const {row,column,bottom,right}=page.selection;
      render(page,true,{row,column,anchor:{row:bottom,column:right}});
      status(dirty() ? t[18] : "");
    } catch (error) {
      aria(address,"invalid","true");
      address.focus();
      address.select();
      status(locale==="zh" ? error.message : invalidAddress);
    }
}
// 同一次拖曳只統計停留的選區。先清除舊數字，晚到的回應不覆蓋新位置。
const totals=createElement("output");
totals.id="range-summary";
totals.style.cssText="display:flex;flex-wrap:wrap;justify-content:flex-end;max-height:22vh;overflow:auto;gap:3px 6px;font-variant-numeric:tabular-nums;font-size:13px;overflow-wrap:anywhere";
$("file-state").before(totals);
const fieldStyle="font:inherit;min-width:0;width:100%;padding:6px;border:1px solid var(--line);border-radius:6px;background:var(--paper);color:inherit";
const summaryLabels=labels(
  "平均|計數|加總|數值筆數|最小值|最大值|無法取得統計",
  "平均|データの個数|合計|数値の個数|最小値|最大値|集計できません",
  "평균|개수|합계|숫자 개수|최솟값|최댓값|통계를 가져올 수 없습니다",
  "Average|Count|Sum|Numbers|Min|Max|Statistics unavailable"
);
const numberFormat=new Intl.NumberFormat(document.documentElement.lang,{maximumSignificantDigits:15});
let summaryTimer;
function updateSummary(){
  clearTimeout(summaryTimer);
  totals.replaceChildren();
  totals.style.display="none";
  const area=selection;
  if (!area || !host) return;
  const current=()=>selection===area;
  summaryTimer=setTimeout(async()=>{
    if (!current() || busy || needsRecalc || dialogOpen()) return;
    try {
      const raw=await host.postMessage("sheet-page\n"+request({summary_range:area,row:undefined,column:undefined}),current);
      if (!current()) return;
      const {metrics,formulas}=JSON.parse(raw);
      for (const [key,title,value] of metrics){
        const label=createElement("button");
        const caption=(summaryLabels[title]??title)+" "+numberFormat.format(value);
        label.textContent=caption;
        const formula=formulas[key];
        label.title=t[25]+" · Shift "+formula;
        aria(label,"label",caption+" "+label.title);
        let reset;
        label.style.cssText="min-height:24px;padding:2px 6px;max-width:100%";
        label.onmousedown=e=>e.preventDefault();
        label.onclick=async event=>{
          if (busy || !current()) return;
          try {
            if (await clipboardMessage("clip\n"+(event.shiftKey?formula:value))!=="OK") throw Error();
            if (current()) {
              if ($("file-state").textContent===t[37]) status(dirty()?t[18]:"");
              clearTimeout(reset);
              label.textContent="✓ "+caption;
              reset=setTimeout(()=>label.textContent=caption,1200);
            }
          } catch {
            label.textContent=caption;
            if (current()) status(t[37]);
          }
        };
        totals.append(label);
      }
    } catch {
      if (!current()) return;
      totals.textContent=summaryLabels[6];
    }
    totals.style.display="flex";
  },180);
}
const gridRows = $("rows").rows;
const selectCell = (cell, selected = true) => aria(cell,"selected",selected);
function choose(r, c, focus, extend = null) {
  undoneDraft = null;
  for (const cell of grid.querySelectorAll(".pasted,[aria-selected=true]")) {
    cell.classList.remove("pasted");
    selectCell(cell,false);
  }
  const old = gridRows[active[0]]?.cells[active[1]+1];
  if (old) { old.tabIndex = -1; selectCell(old,false); }
  active = [r,c];
  const cell = gridRows[r].cells[c+1];
  cell.tabIndex = 0;
  selectCell(cell);
  const end = sheetLocation();
  anchor = extend || end;
  selection = null;
  const {axis}=anchor;
  if (axis || anchor.row!==end.row || anchor.column!==end.column) {
    let row = Math.min(anchor.row,end.row), column = Math.min(anchor.column,end.column);
    let bottom = Math.max(anchor.row,end.row), right = Math.max(anchor.column,end.column);
    if (axis&1) { column=1; right=columnLimit; }
    if (axis&2) { row=1; bottom=rowLimit; }
    selection = {sheet:view.sheet,row,column,bottom,right};
    for (let i=Math.max(view.row,row);i<=Math.min(bottom,view.row+view.cells.length-1);i++)
      for (let j=Math.max(view.column,column);j<=Math.min(right,view.column+view.cells[0].length-1);j++)
        selectCell(gridRows[i-view.row].cells[j-view.column+1]);
    const rows=column===1 && right===columnLimit, cols=row===1 && bottom===rowLimit;
    if (rows || cols) anchor={...anchor,axis:(rows?1:0)+(cols?2:0)};
    if (rows || cols) for (const th of grid.querySelectorAll("th")) {
      const i=th.parentNode.sectionRowIndex+view.row, j=th.cellIndex+view.column-1;
      if (th.scope==="row" ? rows && i>=row && i<=bottom : cols && j>=column && j<=right)
        selectCell(th);
    }
    address.value = address.defaultValue = rows && !cols ? row+":"+bottom : cols && !rows ? columnName(column)+":"+columnName(right) : columnName(column)+row+":"+columnName(right)+bottom;
  } else address.value = address.defaultValue = position(r,c);
  updateSummary();
  const data = view.cells[r][c];
  const pending = changes.get(cellKey(view.sheet,view.row+r,view.column+c));
  // 引擎為保留文字型別使用的前綴不屬於儲存格內容。
  lastInput = input.value = pending?.input === "'"+data.input ? data.input : pending?.input ?? data.input;
  input.readOnly = busy || data.truncated;
  $("apply").disabled = busy || data.truncated;
  enableFill();
  updateHistoryControls();
  updateInsertName();
  if (focus) {
    cell.focus({preventScroll:true});
    cell.scrollIntoView({block:"nearest", inline:"nearest"});
  }
}
function writeCell(node, data) {
  node.textContent = data.display;
  node.title = data.display;
  node.dataset.formula = data.formula ?? data.input.startsWith("=");
}
function render(next, focus, selected) {
  const old = view;
  const same = old && old.sheet === next.sheet && old.row === next.row && old.column === next.column;
  view = next;
  const ranges=view.named_ranges || [];
  names.hidden=!ranges.length;
  if (!names.hidden) {
    names.replaceChildren(new Option(namesTitle+(view.more_names?"…":""),""),
      ...ranges.map(({name,selection:s})=>new Option(name+" · "+view.sheets[s.sheet].name+"!"+columnName(s.column)+s.row+
        (s.bottom===s.row && s.right===s.column ? "" : ":"+columnName(s.right)+s.bottom),name)));
  }
  needsRecalc = false;
  const sheets = view.sheets.filter((item) => item.state === "visible");
  if (!old || JSON.stringify(old.sheets) !== JSON.stringify(view.sheets)) {
    sheetPicker.replaceChildren(...view.sheets.flatMap((item, index) => {
      if (!sheets.includes(item)) return [];
      const option = new Option(item.name, index);
      return [option];
    }));
    sheetTabs.replaceChildren(...view.sheets.flatMap((item,index) => {
      if (!sheets.includes(item)) return [];
      const tab = createElement("button");
      tab.type = "button";
      tab.dataset.sheet = index;
      tab.textContent = item.name;
      tab.onclick = () => changeSheet(index);
      tab.ondblclick = async () => {
        await tabChange;
        if (view.sheet === index) renameDialog();
      };
      tab.onkeydown = event => {
        if (event.key === "F2" && !event.ctrlKey && !event.metaKey && !event.altKey && !event.shiftKey && !busy) {
          event.preventDefault();
          changeSheet(index).then(() => { if (view.sheet === index) renameDialog(); });
        }
      };
      return [tab];
    }));
  }
  sheetPicker.value = view.sheet;
  for (const tab of sheetTabs.children) {
    const selected = Number(tab.dataset.sheet) === view.sheet;
    aria(tab,"pressed",selected);
    if (selected && old?.sheet !== view.sheet) tab.scrollIntoView({block:"nearest",inline:"nearest"});
  }
  if (same) {
    view.cells.forEach((row,r) => row.forEach((data,c) => writeCell(gridRows[r].cells[c+1],data)));
  } else {
    const heading = createElement("tr");
    for (let c=-1;c<view.cells[0].length;c++) {
      const th = createElement("th");
      th.scope = "col";
      th.textContent = c < 0 ? "" : columnName(view.column+c);
      heading.append(th);
    }
    $("columns").replaceChildren(heading);
    const rows = document.createDocumentFragment();
    view.cells.forEach((row,r) => {
      const tr = createElement("tr"), th = createElement("th");
      th.scope = "row";
      th.textContent = view.row+r;
      tr.append(th);
      row.forEach((data,c) => {
        const cell = tr.insertCell();
        cell.dataset.row = r;
        cell.dataset.column = c;
        cell.tabIndex = -1;
        selectCell(cell,false);
        writeCell(cell, data);
      });
      rows.append(tr);
    });
    $("rows").replaceChildren(rows);
    active = [0,0];
    if (old) $("scroller").scrollTo(0,0);
  }
  if (selected) choose(selected.row-view.row,selected.column-view.column,focus,selected.anchor);
  else choose(active[0],active[1],focus,same ? anchor : null);
  updateTitle();
}
function enable() {
  updateHistoryControls();
  $("find").disabled = !officeCanFind();
  controls.forEach(button => { button.disabled = busy || (!view && !["office-home","new","open"].includes(button.id)); });
  names.disabled = address.readOnly = busy || !view;
  aria(sheetTabs,"busy",busy);
  if (!view) { input.readOnly = true; updateInsertName(); return; }
  $("up").disabled ||= view.row === 1;
  $("left").disabled ||= view.column === 1;
  $("down").disabled ||= view.row+pageRows > rowLimit;
  $("right").disabled ||= view.column+pageColumns > columnLimit;
  input.readOnly = busy || view.cells[active[0]][active[1]].truncated;
  for (const id of ["apply","cut","paste","values","transpose"]) $(id).disabled ||= input.readOnly;
  updateInsertName();
  enableFill();
}
function enableFill() {
  textTools.disabled = busy || !view || !!anchor?.axis;
  if (anchor?.axis) {
    for (const id of fillIds) $(id).disabled=true;
    return;
  }
  $("fill-up").disabled = busy || (selection?.row ?? view.row+active[0])===rowLimit;
  $("fill-left").disabled = busy || (selection?.column ?? view.column+active[1])===columnLimit;
  $("fill-down").disabled = busy || (selection?.bottom ?? view.row+active[0])===1;
  $("fill-right").disabled = busy || (selection?.right ?? view.column+active[1])===1;
}
function fill(direction,mode) {
  if (!view || busy || $("fill-"+direction).disabled) return;
  const {sheet,row,column} = sheetLocation();
  const area = selection || {sheet,row,column,bottom:row,right:column};
  const options = !mode ? {} : +mode ? {cycle:+mode} : fillKeys.indexOf(mode)>=fillKeys.indexOf("day") ? {date_step:mode} : {[mode]:true};
  return operation("page",{fill:{...area,direction,...options}});
}
function fitsRequest(page,pending,steps) {
  return steps.length <= 64 && steps.reduce((n,step) => n+step.priorChanges.size,pending.size) <= 2048 &&
    new TextEncoder().encode(request(page,pending,steps)).length <= 512*1024;
}
function wireEdits(pending) {
  return Array.from(pending.values(),({sheet,row,column,input,format}) => ({sheet,row,column,input,rich_runs:format.runs}));
}
function request(extra, pending = changes, steps = sheetSteps) {
  return JSON.stringify({revision:view.revision, sheet:view.sheet, row:view.row, column:view.column,
    capture_rich:true, ...extra,
    sheet_ops:steps.length ? steps.map(step => ({...step.operation,edits:wireEdits(step.priorChanges)})) : undefined,
    edits:wireEdits(pending)});
}
function changedCells(entry, backwards) {
  const pending = new Map(changes);
  for (const cell of entry.cells || [entry]) changeCell(pending,cell,backwards);
  if (!fitsRequest({},pending,sheetSteps)) {
    status(t[35]);
    return null;
  }
  return pending;
}
function changeCell(pending,entry,backwards) {
  const {sheet,row,column,before,after} = entry;
  const key = cellKey(sheet,row,column);
  const value = backwards ? before : after;
  const savedInput = changes.get(key)?.savedInput ?? (backwards ? after : before);
  const format = backwards ? entry.beforeFormat : entry.afterFormat;
  const savedFormat = savedFormats.get(key);
  if (value === savedInput && (format === savedFormat || (!format.runs && !savedFormat?.runs))) pending.delete(key);
  else pending.set(key,{sheet,row,column,input:value,savedInput,format});
}
function cellEdit(sheet,row,column,before,after) {
  const key = cellKey(sheet,row,column);
  const previous = changes.get(key);
  if (!savedFormats.has(key)) savedFormats.set(key,{});
  const savedFormat = savedFormats.get(key);
  return {sheet,row,column,before:previous?.input ?? before,after,
    beforeFormat:previous?.format ?? savedFormat,
    afterFormat:after === previous?.savedInput ? savedFormat : plainFormat};
}
function commit() {
  if (!view || input.readOnly || input.value === lastInput) return true;
  if (new TextEncoder().encode(input.value).length > 8192) { status(t[17]); return false; }
  const [r,c] = active;
  const entry = cellEdit(view.sheet,view.row+r,view.column+c,lastInput,input.value);
  const pending = changedCells(entry,false);
  if (!pending) { pruneFormats(); return false; }
  changes = pending;
  editHistory.record(entry);
  pruneFormats();
  needsRecalc = true;
  const data = view.cells[r][c];
  delete data.formula;
  data.input = data.display = lastInput = input.value;
  writeCell(gridRows[r].cells[c+1],data);
  status(dirty() ? t[18] : "");
  updateTitle();
  scheduleRecalc();
  return true;
}
function scheduleRecalc() {
  clearTimeout(timer);
  timer = setTimeout(() => {
    if (!busy && document.activeElement !== input) operation("page");
  },220);
}
function decision() {
  if (!dirty()) return Promise.resolve(true);
  if (dialog.open) return Promise.resolve(false);
  return new Promise(resolve => {
    dialog.addEventListener("close",() => {
      resolve(dialog.returnValue === "discard");
      dialog.returnValue = "";
    },{once:true});
    dialog.showModal();
  });
}
$("discard").onclick = () => dialog.close("discard");
$("cancel").onclick = () => dialog.close("cancel");
async function operation(action, extra = {}, replay = null) {
  if (!host) { status(t[16]); return; }
  const handoff = action === "selected";
  if (busy || manager.open || dialog.open || nameDialog.open) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  const replacing = action === "open" || action === "new" || handoff;
  if (replacing ? !(await decision()) : !replay && !commit()) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  if ((extra.paste || extra.fill || extra.text_transform) && !fitsRequest(extra,changes,sheetSteps)) { status(t[35]); return; }
  clearTimeout(timer);
  busy = true;
  enable();
  if (action === "pdf" || action === "save" || action === "update") status(t[14]);
  try {
    const payload = handoff ? "selected" : replacing ? "sheet-" + action : "sheet-" + action + "\n" + request(extra,replay?.changes,replay?.steps);
    const text = await host.postMessage(payload);
    if (text === "C") { status(dirty() ? t[18] : ""); return; }
    const reply = JSON.parse(text);
    if (reply.error) {
      status(locale==="zh" ? reply.error : extra.text_transform ? textLabels[5] : extra.fill ? fillLabels[4] : extra.paste ? t[36] : reply.error);
      sheetPicker.value = view?.sheet ?? "";
      return;
    }
    if (reply.exported) { status("PDF ✓ " + reply.name); return true; }
    if (reply.saved) {
      view.name = reply.name;
      view.revision = reply.revision;
      // 同一份原格式由該儲存格的所有歷程項目共用，直到成功寫檔才取得快照。
      for (const {sheet,row,column,rich_runs} of reply.previous_rich || []) {
        const original = savedFormats.get(cellKey(sheet,row,column));
        if (original && original !== plainFormat) original.runs = rich_runs;
      }
      for (const [key,edit] of changes) savedFormats.set(key,edit.format);
      // 儲存成功後，最近的結構操作成為歷程分界。其後的儲存格仍可復原。
      for (const step of sheetSteps) {
        step.priorChanges = step.priorFormats = step.nextFormats = null;
      }
      sheetSteps = [];
      changes.clear();
      pruneFormats();
      updateTitle();
      const saved = reply.directory_synced ? t[15] : t[19];
      status(saved);
      if (needsRecalc) {
        try {
          const page = JSON.parse(await host.postMessage("sheet-page\n"+request({})));
          if (page.error) status(saved+" "+page.error);
          else render(page, !!document.activeElement?.matches("td"));
        } catch { status(saved+" "+t[16]); }
      }
    } else {
      if (replacing) {
        closeOfficeFind(true);
        changes.clear();
        sheetSteps = [];
        editHistory.clear();
        savedFormats.clear();
      }
      if (extra.paste || extra.fill || extra.text_transform) {
        // 引擎完成整個矩形的檢查與重算後，才一次提交畫面、草稿及歷程。
        const {sheet,row,column,bottom,right,changes:items} = reply.filled || reply.pasted || reply.transformed;
        delete reply.pasted;
        delete reply.filled;
        delete reply.transformed;
        if (items.length) {
          const cells = items.map(item=>cellEdit(sheet,item.row,item.column,item.before,item.after));
          // 儲存後的整批復原也必須放得進同一條本機訊息。
          const undo = new Map(cells.map((cell,i)=>[i,{...cell,input:cell.before,format:cell.beforeFormat}]));
          if (!fitsRequest({},undo,[])) { pruneFormats(); status(t[35]); return; }
          // 填滿保留操作時的焦點及錨點，支援反向和跨頁選取。
          const entry = (extra.fill || extra.text_transform) ? {...sheetLocation(),anchor,cells} : {sheet,row,column,bottom,right,cells};
          const pending = changedCells(entry,false);
          if (!pending) { pruneFormats(); return; }
          replay = {entry,record:true,changes:pending};
        }
      }
      if (replay) {
        const accept = entry => entry === replay.entry;
        if (replay.record) editHistory.record(replay.entry);
        else if (replay.backwards) editHistory.undo(accept);
        else editHistory.redo(accept);
        if (replay.steps) {
          sheetSteps = replay.steps;
          savedFormats = replay.formats;
        }
        changes = replay.changes;
        if (replay.record && !replay.steps) pruneFormats();
      }
      render(reply, !!replay || !!document.activeElement?.matches("td"), replacing ? reply : replay?.selected ?? replay?.entry);
      const range = replay?.entry;
      if (range?.cells && !range.batchSize && !range.anchor && !replay.backwards) {
        for (let r=range.row;r<=Math.min(range.bottom,view.row+view.cells.length-1);r++)
          for (let c=range.column;c<=Math.min(range.right,view.column+view.cells[0].length-1);c++)
            gridRows[r-view.row].cells[c-view.column+1].classList.add("pasted");
        status((dirty() ? t[18]+" · " : "")+position(...active)+":"+columnName(range.right)+range.bottom);
      } else status(dirty() ? t[18] : "");
    }
    return true;
  } catch { status(t[16]); }
  finally { busy = false; enable(); }
}
function officeCanFind() {
  return !!view && !!host && !busy && !dialog.open && !nameDialog.open;
}
async function findSheetPage(extra, selected) {
  if (!officeCanFind()) throw Error(t[16]);
  if (!commit()) throw Error(t[17]);
  clearTimeout(timer);
  busy = true;
  enable();
  try {
    const result = JSON.parse(await host.postMessage("sheet-page\n" + request(extra)));
    if (result.error) throw Error(result.error);
    if (selected) render(result,true,selected);
    return result;
  } finally {
    busy = false;
    enable();
  }
}
function officeSearchPage(search) {
  return findSheetPage({search});
}
async function officeReplaceBatch(plan,value,hit) {
  const cells=plan.edits.map(({sheet,row,column,input},i)=>cellEdit(sheet,row,column,plan.originals[i],input));
  const undo=new Map(cells.map((cell,i)=>[i,{...cell,input:cell.before,format:cell.beforeFormat}]));
  const {sheet,row,column}=hit || sheetLocation();
  const entry={sheet,row,column,anchor:hit ? {sheet,row,column} : anchor,cells,
    batchSize:new TextEncoder().encode(JSON.stringify(cells)).length};
  const pending=changedCells(entry,false);
  if (!pending || entry.batchSize>4*1024*1024 || !fitsRequest({},undo,[])) {
    pruneFormats();
    throw Error(allLimit);
  }
  const page=hit ? {sheet,row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns} : {};
  closeOfficeFind();
  if (await operation("page",page,{entry,record:true,changes:pending})) status(allDone+plan.count);
  else pruneFormats();
}
function officeRevealMatch(hit) {
  return findSheetPage({
    sheet:hit.sheet,
    row:hit.row - (hit.row-1)%pageRows,
    column:hit.column - (hit.column-1)%pageColumns
  },hit);
}
function moveHistory(backwards) {
  if (!view || busy || dialog.open) return;
  if (!backwards && undoneDraft !== null) {
    input.value = undoneDraft;
    undoneDraft = null;
    updateTitle();
    status(t[18]);
    return;
  }
  if (input.value !== lastInput) {
    if (!backwards) return;
    if (!commit()) {
      // 超過儲存格或整批編輯上限的草稿僅在目前文字欄中復原。
      undoneDraft = input.value;
      input.value = lastInput;
      updateTitle();
      status(dirty() ? t[18] : "");
      return;
    }
  }
  const entry = backwards ? editHistory.peekUndo : editHistory.peekRedo;
  if (!entry || (backwards && !canUndo())) return;
  if (entry.operation) { moveSheetStep(entry,backwards,false); return; }
  const pending = changedCells(entry,backwards);
  if (!pending) return;
  const visible = view.sheet === entry.sheet && view.cells[entry.row-view.row]?.[entry.column-view.column];
  const row = visible ? view.row : entry.row - (entry.row-1)%pageRows;
  const column = visible ? view.column : entry.column - (entry.column-1)%pageColumns;
  operation("page",{sheet:entry.sheet,row,column},{entry,backwards,changes:pending});
}
$("undo").onclick = () => moveHistory(true);
$("redo").onclick = () => moveHistory(false);
["new","open","save"].forEach(id => { $(id).onclick = () => operation(id); });
$("update").onclick = () => operation(view?.revision ? "update" : "save");
$("office-home").onclick = () => host?.postMessage("office-home").catch(() => {});
async function changeSheet(sheet) {
  if (!view || busy || sheet === view.sheet) return;
  tabChange = operation("page",{sheet,row:1,column:1});
  await tabChange;
}
function sheetLocation() {
  return {sheet:view.sheet,row:view.row+active[0],column:view.column+active[1]};
}
async function moveSheetStep(entry,backwards,record) {
  if (!backwards) {
    entry.priorChanges = changes;
    entry.priorFormats = savedFormats;
    entry.nextFormats ||= new Map();
  }
  const steps = backwards ? sheetSteps.slice(0,-1) : [...sheetSteps,entry];
  const selected = backwards ? entry.from : entry.to;
  const newChanges = backwards ? entry.priorChanges : new Map();
  const formats = backwards ? entry.priorFormats : entry.nextFormats;
  const page = {sheet:selected.sheet,row:selected.row-(selected.row-1)%pageRows,
               column:selected.column-(selected.column-1)%pageColumns};
  if (!fitsRequest(page,newChanges,steps)) {
    status(t[35]); return false;
  }
  return operation("page",page,{entry,backwards,record,steps,changes:newChanges,formats,selected});
}
function makeSheetStep(op) {
  if (busy || !view || !commit()) return;
  const from = {...sheetLocation(),anchor};
  const to = op.op === "add" ? {sheet:view.sheets.length,row:1,column:1} : from;
  return moveSheetStep({operation:op,from,to},false,true);
}
function addSheet() {
  if (!view || busy) return;
  const names = new Set(view.sheets.map(s => s.name.toLowerCase()));
  let n = view.sheets.length+1;
  while (names.has((t[3]+n).toLowerCase())) n++;
  makeSheetStep({op:"add",name:t[3]+n});
}
// 名稱管理員只提交草稿，沿用工作表操作的儲存與復原歷程。
const manager = createElement("dialog");
manager.id="name-manager";
aria(manager,"labelledby","manager-title");
document.body.append(manager);
const nm=labels(
  "名稱管理員|新增名稱|名稱|範圍|活頁簿|參照到|新增|修改參照|刪除|刪除後，引用此名稱的公式可能失效。|確認刪除|請檢查名稱、作用域與參照。|使用選取範圍",
  "名前の管理|新しい名前|名前|範囲|ブック|参照範囲|追加|参照を変更|削除|この名前を参照する数式が無効になる可能性があります。|削除を確認|名前、範囲、参照を確認してください。|選択範囲を使用",
  "이름 관리자|새 이름|이름|범위|통합 문서|참조 대상|추가|참조 변경|삭제|이 이름을 참조하는 수식이 잘못될 수 있습니다.|삭제 확인|이름, 범위 및 참조를 확인하세요.|선택 영역 사용",
  "Name Manager|New name|Name|Scope|Workbook|Refers to|Add|Update reference|Delete|Deleting this name may break formulas that use it.|Confirm deletion|Check the name, scope and reference.|Use selection"
);
$("manage-names").textContent=nm[0];
$("manage-names").onclick=()=>manageNames();
function rangeReference(area) {
  const {sheet,row,column,bottom=row,right=column}=area;
  return "'"+view.sheets[sheet].name.replaceAll("'","''")+"'!"+columnName(column)+row+
    (bottom===row && right===column ? "" : ":"+columnName(right)+bottom);
}
// 插入名稱只編輯公式草稿。確認儲存格時才套用變更與重算。
const [insertTitle,filterTitle,insertLabel]=labels(
  "插入名稱|搜尋名稱|插入",
  "名前の貼り付け|名前を検索|挿入",
  "이름 붙여넣기|이름 검색|삽입",
  "Paste Name|Search names|Insert"
);
const insertButton=createElement("button");
insertButton.id="insert-name";
insertButton.textContent=insertTitle;
insertButton.title=insertTitle+" (F3)";
aria(insertButton,"keyshortcuts","F3");
insertButton.onclick=insertName;
$("manage-names").after(insertButton);
function updateInsertName(){
  insertButton.disabled=busy || input.readOnly || !view?.named_ranges?.length ||
    (input.value!=="" && !input.value.startsWith("=")) ||
    (input.value===lastInput && view.cells[active[0]][active[1]].formula===false);
}
// 大型清單才向本機查詢。保留目前公式草稿，避免翻頁時提交輸入。
function namePages(modal,filter,list,show){
  const sheet=view, stack=[];
  const nav=createElement("div");
  nav.className="actions";
  const [back,forward]=labels(
  "上一頁|下一頁",
  "前のページ|次のページ",
  "이전 페이지|다음 페이지",
  "Previous|Next"
);
  const button=(text,id)=>{
    const el=createElement("button");
    el.id=filter.id+"-"+id;
    el.textContent=text;
    el.type="button";
    nav.append(el);
    return el;
  };
  const prev=button(back,"prev"), next=button(forward,"next");
  const note=createElement("span");
  note.setAttribute("role","status");
  nav.append(note);
  list.after(nav);
  let timeout,serial=0,cursor;
  function display(page){
    cursor=page.next_name;
    prev.disabled=!stack.length;
    next.disabled=!cursor;
    note.textContent=page.named_ranges.length ? String(stack.length+1) : "—";
    list.disabled=false;
    show(page.named_ranges);
  }
  function load(delay=0){
    clearTimeout(timeout);
    const id=++serial, query=filter.value.trim();
    if (!query && !stack.length) return display(sheet);
    list.disabled=prev.disabled=next.disabled=true;
    show([]);
    note.textContent="…";
    timeout=setTimeout(async()=>{
      const current=()=>modal.open && filter.isConnected && id===serial && view===sheet;
      if (!current()) return;
      try {
        const name_search={query,after:stack.at(-1)};
        const raw=await host.postMessage("sheet-page\n"+request({name_search,row:undefined,column:undefined}),current);
        if (!current()) return;
        const page=JSON.parse(raw);
        if (page.error) throw Error(page.error);
        display(page);
      } catch (error) {
        if (!current()) return;
        note.textContent=locale==="zh" ? error.message : nm[11];
        prev.disabled=!stack.length;
      }
    },delay);
  }
  prev.onclick=()=>{stack.pop();load();};
  next.onclick=()=>{stack.push(cursor);load();};
  filter.oninput=()=>{stack.length=0;load(180);};
  filter.maxLength=255;
  display(sheet);
}
function insertName(){
  if (insertButton.disabled || dialogOpen()) return;
  const before=input.value, start=input.selectionStart, end=input.selectionEnd;
  const direction=input.selectionDirection, cell=active, sheet=view;
  clearTimeout(timer);
  const modal=createElement("dialog");
  modal.id="formula-names";
  aria(modal,"labelledby","formula-title");
  const field=(tag,id,text="")=>{
    const el=createElement(tag);
    el.id=id;
    el.textContent=text;
    modal.append(el);
    return el;
  };
  field("h2","formula-title",insertTitle);
  const filter=field("input","formula-filter");
  filter.type="text";
  filter.placeholder=filterTitle;
  aria(filter,"label",filterTitle);
  filter.style.cssText=fieldStyle;
  const list=field("select","formula-list");
  list.size=6;
  aria(list,"label",namesTitle);
  list.style.cssText="display:block;width:min(275px,75vw);margin:9px 0";
  const detail=field("div","formula-ref");
  detail.style.cssText="overflow-wrap:anywhere;margin-bottom:12px";
  const cancel=field("button","formula-cancel",t[11]);
  const ok=field("button","formula-ok",insertLabel);
  ok.className="primary";
  ok.style.marginInlineStart="8px";
  cancel.onclick=()=>modal.close();
  // 限制為單一識別字，避免把外部檔案的名稱當成公式片段。
  let items;
  function describe(){
    const item=items[list.value];
    ok.disabled=!item;
    detail.textContent=item ? rangeReference(item.selection) : "—";
  }
  function populate(ranges){
    items=ranges.filter(item=>/^[\p{L}_][\p{L}\p{N}_.]*$/u.test(item.name));
    const query=filter.value.trim().toLowerCase();
    list.replaceChildren(...items.flatMap(({name},i)=>name.toLowerCase().includes(query)?[new Option(name,i)]:[]));
    list.selectedIndex=list.length ? 0 : -1;
    describe();
  };
  list.onchange=describe;
  modal.onkeydown=event=>{
    if (event.isComposing) return;
    if (event.target===filter && ["ArrowDown","ArrowUp"].includes(event.key)) {
      event.preventDefault();
      list.selectedIndex=Math.min(list.length-1,Math.max(0,list.selectedIndex+(event.key==="ArrowDown"?1:-1)));
      describe();
    }
    if (event.key==="Enter" && (event.target===filter || event.target===list)) {
      event.preventDefault();
      ok.click();
    }
  };
  list.ondblclick=()=>ok.click();
  ok.onclick=()=>modal.close("insert");
  modal.onclose=()=>{
    modal.remove();
    if (view!==sheet || active!==cell || input.value!==before || busy) return;
    input.focus();
    input.setSelectionRange(start,end,direction);
    if (modal.returnValue==="insert") {
      const name=items[list.value].name;
      // 保留公式開頭的等號，即使選取範圍包含它。
      const offset=before ? 1 : 0;
      input.setRangeText((before ? "" : "=")+name,Math.max(offset,start),Math.max(offset,end),"end");
      input.dispatchEvent(new Event("input",{bubbles:true}));
    }
  };
  if (sheet.more_names) namePages(modal,filter,list,populate);
  else {
    filter.oninput=()=>populate(sheet.named_ranges);
    filter.oninput();
  }
  document.body.append(modal);
  modal.showModal();
  filter.focus();
}
function manageNames(proposed="") {
  if (!officeCanFind() || dialogOpen() || !commit()) return;
  clearTimeout(timer);
  const selected=rangeReference(selection || sheetLocation());
  let items=view.named_ranges || [];
  manager.replaceChildren();
  const make=(tag,id,text,parent=manager)=>{
    const el=createElement(tag);
    el.id=id;
    el.textContent=text;
    parent.append(el);
    return el;
  };
  make("h2","manager-title",nm[0]);
  const form=make("form","manager-form","");
  form.style.cssText="display:grid;gap:9px;width:min(300px,75vw)";
  const field=(id,tag,title)=>{
    const label=make("label",id+"-label",title,form);
    label.htmlFor=id;
    const el=make(tag,id,"",form);
    el.style.cssText=fieldStyle;
    return el;
  };
  const picker=field("manager-picker","select",namesTitle);
  picker.add(new Option(nm[1],""));
  for (const item of items) picker.add(new Option(item.name,item.name));
  const name=field("manager-name","input",nm[2]);
  name.maxLength=255;
  name.required=true;
  const scope=field("manager-scope","select",nm[3]);
  scope.add(new Option(nm[4],""));
  scope.add(new Option(view.sheets[view.sheet].name,view.sheet));
  const ref=field("manager-reference","input",nm[5]);
  ref.required=true;
  ref.maxLength=160;
  const use=make("button","manager-selection",nm[12],form);
  use.type="button";
  use.onclick=()=>{ref.value=selected;resetWarning();};
  const notice=make("output","manager-status","",form);
  notice.setAttribute("role","alert");
  notice.style.overflowWrap="anywhere";
  const actions=make("div","manager-actions","",form);
  actions.className="actions";
  const cancel=make("button","manager-cancel",t[11],actions);
  cancel.type="button";
  cancel.onclick=()=>manager.close();
  const remove=make("button","manager-delete",nm[8],actions);
  remove.type="button";
  const submit=make("button","manager-ok",nm[6],actions);
  submit.className="primary";
  let confirming=false;
  function resetWarning(){
    confirming=false;
    remove.textContent=nm[8];
    notice.textContent="";
  }
  form.oninput=resetWarning;
  picker.onchange=()=>{
    resetWarning();
    const item=items[picker.selectedIndex-1];
    name.value=item?.name || "";
    name.readOnly=scope.disabled=!!item;
    scope.value=item?.scope ?? "";
    ref.value=item ? rangeReference(item.selection) : selected;
    remove.hidden=!item;
    submit.textContent=nm[item?7:6];
  };
  async function applyName(op){
    const request={op,name:name.value,scope:scope.value===""?null:Number(scope.value)};
    if (op!=="delete_name") request.reference=ref.value;
    manager.close();
    if (!await makeSheetStep(request)) {
      resetWarning();
      notice.textContent=locale==="zh" ? $("file-state").textContent : nm[11];
      manager.showModal();
    }
  }
  remove.onclick=()=>{
    if (confirming) return applyName("delete_name");
    confirming=true;
    remove.textContent=nm[10];
    notice.textContent=nm[9];
  };
  form.onsubmit=event=>{
    event.preventDefault();
    if (!confirming) applyName(picker.value ? "update_name" : "create_name");
  };
  if (view.more_names) {
    const filter=make("input","manager-filter","");
    filter.placeholder=filterTitle;
    aria(filter,"label",filterTitle);
    filter.style.cssText=name.style.cssText+";margin-bottom:8px";
    form.before(filter);
    namePages(manager,filter,picker,ranges=>{
      items=ranges;
      picker.replaceChildren(new Option(nm[1],""),...items.map(item=>new Option(item.name,item.name)));
      picker.selectedIndex=items.length && filter.value.trim() ? 1 : 0;
      picker.onchange();
      name.disabled=ref.disabled=use.disabled=submit.disabled=picker.disabled;
      scope.disabled ||= picker.disabled;
    });
  } else picker.onchange();
  name.value=proposed;
  manager.showModal();
  name.focus();
  name.select();
}
manager.onclose=()=>{if (needsRecalc && !busy && !manager.open) scheduleRecalc();};
function renameDialog(value, error = "") {
  if (!view || busy || dialogOpen()) return;
  clearTimeout(timer);
  sheetName.value = value ?? view.sheets[view.sheet].name;
  $("sheet-name-error").textContent = error;
  nameDialog.showModal();
  sheetName.focus();
  sheetName.select();
}
$("sheet-name-form").onsubmit = async event => {
  event.preventDefault();
  const name = sheetName.value;
  if (name === view.sheets[view.sheet].name) { nameDialog.close(); return; }
  const message = !name.trim() || name.length > 31 || /[\x00-\x1f:\\/?*\[\]]|^'|'$/.test(name) ? t[33] :
    name.toLowerCase() === "history" ? t[34] :
    view.sheets.some((tab,i) => i !== view.sheet && tab.name.toLowerCase() === name.toLowerCase()) ? t[32] : "";
  if (message) {
    $("sheet-name-error").textContent = message;
    sheetName.focus();
    return;
  }
  nameDialog.close();
  if (!await makeSheetStep({op:"rename",sheet:view.sheet,name})) renameDialog(name,$("file-state").textContent);
};
$("sheet-name-cancel").onclick = () => nameDialog.close();
$("sheet-rename").onclick = () => renameDialog();
$("sheet-add").onclick = addSheet;
sheetPicker.onchange = () => changeSheet(Number(sheetPicker.value));
$("up").onclick = () => operation("page",{row:Math.max(1,view.row-pageRows)});
$("down").onclick = () => operation("page",{row:view.row+pageRows});
$("left").onclick = () => operation("page",{column:Math.max(1,view.column-pageColumns)});
$("right").onclick = () => operation("page",{column:view.column+pageColumns});
$("apply").onclick = () => { if (commit()) { choose(...active,true); operation("page"); } };
input.oninput = () => { undoneDraft = null; updateTitle(); };
input.addEventListener("keydown", event => {
  if (event.isComposing) return;
  if (event.key === "Enter" && !event.shiftKey) {
    event.preventDefault();
    if (commit()) { choose(...active,true); operation("page"); }
  } else if (event.key === "Escape" && view && !dialog.open) {
    event.stopPropagation();
    choose(...active,true);
    updateTitle();
  }
});
function pickCell(event,extend) {
  const th=event.target.closest("th");
  if (th && !busy && commit()){
    const axis=th.scope==="row"?1:th.cellIndex?2:3;
    const r=axis===1?th.parentNode.sectionRowIndex:active[0], c=axis===2?th.cellIndex-1:active[1];
    choose(r,c,true,{...(extend?anchor:{row:view.row+r,column:view.column+c}),axis});
    return true;
  }
  const cell = event.target.closest("td[data-row]");
  if (!cell || busy || !commit()) return false;
  choose(Number(cell.dataset.row),Number(cell.dataset.column),true,extend ? anchor : null);
  return true;
}
grid.addEventListener("pointerdown",event=>{
  if (event.button!==0) return;
  if (event.pointerType==="touch") { dragging="tap"; return; }
  if (pickCell(event,event.shiftKey)) dragging=event.pointerId;
});
grid.addEventListener("pointerover",event=>{
  if (event.pointerId===dragging && (event.buttons&1)) pickCell(event,true);
});
window.addEventListener("pointerup",()=>{if (dragging!=="tap") dragging=null;});
window.addEventListener("pointercancel",()=>{dragging=null;});
grid.addEventListener("click",event=>{
  if (!event.detail || dragging==="tap" || event.pointerType==="touch") pickCell(event,event.shiftKey);
  dragging=null;
});
async function moveCell(row,column,extend) {
  if (row<1 || row>rowLimit || column<1 || column>columnLimit || !commit()) return;
  const point={row,column,anchor:extend ? anchor : null};
  if (view.cells[row-view.row]?.[column-view.column]) {
    choose(row-view.row,column-view.column,true,point.anchor);
    return;
  }
  try {
    await findSheetPage({row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns},point);
  } catch (error) { status(error.message); }
}
function pasteAt(range,tsv,origin,values_only,transpose,skip_blanks) {
  const {sheet,row,column}=range;
  const page = view.cells[row-view.row]?.[column-view.column] ? {} :
    {row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns};
  return operation("page",{...page,paste:{sheet,row,column,tsv,origin,values_only,transpose,skip_blanks}});
}
function clearRange(range) {
  const height=range.bottom-range.row+1, width=range.right-range.column+1;
  if (height*width>2048) { status(t[35]); return; }
  return pasteAt(range,("\t".repeat(width-1)+"\n").repeat(height));
}
grid.addEventListener("dblclick", event => {
  if (event.target.closest("td[data-row]") && !input.readOnly) { input.focus(); input.select(); }
});
grid.addEventListener("keydown", async event => {
  if (busy || !view || event.altKey || event.isComposing || !event.target.matches("td")) return;
  const ctrl=event.ctrlKey || event.metaKey;
  const axis=ctrl && event.key.toLowerCase()==="a"?3:event.key===" "?(ctrl?2:0)+(event.shiftKey?1:0):0;
  if (axis) {
    event.preventDefault();
    if (commit()) choose(...active,true,{...anchor,axis});
    return;
  }
  if (ctrl) {
    if (/^(Arrow(Up|Down|Left|Right)|Home|End)$/.test(event.key)) {
      event.preventDefault();
      try {
        const page=await findSheetPage({...sheetLocation(),navigate:event.key.replace("Arrow","").toLowerCase()});
        render(page,true,{...page.selection,anchor:event.shiftKey?anchor:null});
      } catch (error) { status(error.message); }
    }
    return;
  }
  if (event.key==="Escape" && selection) {
    event.preventDefault(); choose(...active,true); return;
  }
  if (!input.readOnly && (event.key === "Delete" || event.key === "Backspace")) {
    event.preventDefault();
    if (selection) { clearRange(selection); return; }
    input.value = "";
    if (commit()) operation("page");
    return;
  }
  if (!input.readOnly && [...event.key].length === 1) {
    event.preventDefault();
    input.focus();
    undoneDraft = null;
    input.value = event.key;
    input.setSelectionRange(input.value.length,input.value.length);
    updateTitle();
    return;
  }
  if (event.key === "Enter" || event.key === "F2") {
    if (!input.readOnly) { event.preventDefault(); input.focus(); input.select(); }
    return;
  }
  const diff = {ArrowUp:[-1,0],ArrowDown:[1,0],ArrowLeft:[0,-1],ArrowRight:[0,1],Tab:[0,event.shiftKey ? -1 : 1]}[event.key];
  if (!diff) return;
  const [r,c] = [active[0]+diff[0],active[1]+diff[1]];
  const row=view.row+r, column=view.column+c;
  if (event.key==="Tab" && (column<1 || column>columnLimit)) return;
  event.preventDefault();
  moveCell(row,column,event.shiftKey && event.key!=="Tab");
});
// 僅在本機剪貼簿版本仍相符時使用來源。外部貼上、剪下及公式列均沿用原文。
// 系統剪貼簿的回覆為非同步，等版本和內容到齊後才開放下一次操作。
async function clipboardMessage(message) {
  busy=true;
  enable();
  try { return await host.postMessage(message); }
  finally { busy=false; enable(); }
}
async function copyGrid(tsv,origin,cut,values) {
  // 系統純文字只分享計算結果。原始公式及型別由本機格線格式保留。
  const plain=values.tsv;
  const packet=JSON.stringify({tsv,origin,cut,values})+"\n"+plain;
  const size=text=>new TextEncoder().encode(text).length;
  if (size(plain)>16384 || size(packet)>524288 || /[\x00-\x08\x0b-\x0d\x0e-\x1f\x7f]/.test(plain)) throw Error();
  if (await clipboardMessage("sheet-grid-store\n"+packet)!=="OK") throw Error();
}
async function clipboard(key,editing,valuesOnly=false,transpose,skip_blanks) {
  if (!host || !view || busy || (input.readOnly && key !== "c")) return;
  const range = !editing && selection;
  if (range && anchor.axis) { status(t[35]); return; }
  if (!editing && key!=="v") {
    const point=sheetLocation(), selected=selection, cell=active;
    const area={...(range || {...point,bottom:point.row,right:point.column}),include_values:true};
    if (!commit()) return;
    if (!fitsRequest({copy_range:area},changes,sheetSteps)) { status(t[35]); return; }
    try {
      const {tsv,origin,values} = await findSheetPage({copy_range:area});
      if (selection!==selected || active!==cell || busy) return;
      const unchanged=input.value;
      await copyGrid(tsv,origin,key==="x",values);
      if (key==="x" && !busy && selection===selected && active===cell && input.value===unchanged) await clearRange(area);
    } catch { status(t[37]); }
    return;
  }
  const before = input.value, start = editing ? input.selectionStart : 0, end = editing ? input.selectionEnd : before.length;
  const originalView = view, originalCell = active;
  if (key !== "v" && start === end) return;
  try {
    const copied = before.slice(start,end);
    const response = await clipboardMessage(key === "v" ? (editing ? "paste" : "sheet-grid-read") : "clip\n" + copied);
    if (busy || view !== originalView || active !== originalCell || input.value !== before) return;
    const target=range || sheetLocation();
    if (key==="v" && !editing && response.startsWith("G\n")) {
      const grid=JSON.parse(response.slice(2));
      if (transpose && grid.cut) {
        status(transposeHint);
        return;
      }
      const table=valuesOnly ? grid.values : grid;
      if (!table) throw Error();
      // 跨檔時來源分頁可能不存在，依目的分頁解析未限定的參照。
      const origin={...table.origin,sheet:target.sheet};
      if (grid.cut || valuesOnly) Object.assign(origin,{row:target.row,column:target.column});
      await pasteAt(target,table.tsv,origin,undefined,transpose,skip_blanks);
      return;
    }
    if (key==="v" && response.startsWith("P\n")) {
      const text = response.slice(2);
      if (valuesOnly || transpose || skip_blanks) {
        const tsv=/[\t\r\n]/.test(text) ? text : '"'+text.replaceAll('"','""')+'"';
        await pasteAt(target,tsv,undefined,valuesOnly,transpose,skip_blanks);
        return;
      }
      if (!editing && /[\t\r\n]/.test(text)) {
        await pasteAt(range || sheetLocation(),text);
        return;
      }
      if (range) {
        await pasteAt(range,'"' + text.replaceAll('"','""') + '"');
        return;
      }
      input.setRangeText(text,start,end,"end");
    }
    else if (key === "x" && response === "OK") input.setRangeText("",start,end,"end");
    else return;
    undoneDraft = null;
    updateTitle();
    if (!editing && commit()) operation("page");
  } catch { status(key==="v" ? t[36] : t[37]); }
}
for (const [id,key] of [["cut","x"],["copy","c"]]) $(id).onclick = () => clipboard(key,false);
window.addEventListener("keydown", event => {
  if (event.altKey || event.isComposing || dialogOpen()) return;
  if (!event.shiftKey && ((event.key==="F5" && !event.ctrlKey && !event.metaKey) ||
      (event.key.toLowerCase()==="g" && event.ctrlKey!==event.metaKey))) {
    event.preventDefault();
    if (view && !busy) { address.focus(); address.select(); }
    return;
  }
  if (event.target===address && ["d","r"].includes(event.key.toLowerCase())) return;
  if (event.key==="F3" && !event.shiftKey && !event.ctrlKey && !event.metaKey &&
      event.target!==address && !insertButton.disabled) {
    event.preventDefault(); insertName(); return;
  }
  if (event.key==="F3" && !event.shiftKey && event.ctrlKey!==event.metaKey) {
    event.preventDefault(); manageNames(); return;
  }
  if (event.key === "F11" && event.shiftKey && !event.ctrlKey && !event.metaKey) {
    event.preventDefault(); addSheet(); return;
  }
  if (event.ctrlKey === event.metaKey) return;
  const key = event.key.toLowerCase(), action = {s:event.shiftKey ? "save" : "update",o:"open",n:"new"}[key];
  if (!event.shiftKey && (key==="d" || key==="r") && (event.target.matches("td") || event.target.closest(".office-ribbon"))) {
    event.preventDefault();
    fill(key==="d" ? "down" : "right");
    return;
  }
  if (action) { event.preventDefault(); if (!$(action).disabled) $(action).click(); return; }
  if ((event.target === input || event.target.matches("td")) && ["c","x","v"].includes(key)) {
    event.preventDefault(); clipboard(key,event.target === input,key==="v" && event.shiftKey && event.target!==input);
  }
});
window.addEventListener("agenticos-editor-close", async () => {
  if (!host) return;
  const close = !busy && !manager.open && !nameDialog.open && !dialog.open && await decision();
  host.postMessage(close ? "close" : "stay").catch(() => {});
});
window.addEventListener("agenticos-editor-open",async () => { await initialSheet; operation("selected"); });
enable();
const initialSheet = operation("new");
