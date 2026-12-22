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
for(const [id,key] of [["up","PageUp"],["down","PageDown"],["left","Alt+PageUp"],["right","Alt+PageDown"]]){
  const button=$(id);
  button.title=button.textContent+" ("+key+")";
  button.setAttribute("aria-keyshortcuts",key);
}
sheetTabs.title=sheetPicker.title=$("sheet-label").textContent+" (Ctrl+PageUp / Ctrl+PageDown)";
let tabChange = null;
const fillLabels = labels(
  "向下填滿|向右填滿|向上填滿|向左填滿|無法填滿，請檢查範圍與來源。",
  "下方向へコピー|右方向へコピー|上方向へコピー|左方向へコピー|コピー元と範囲を確認してください。",
  "아래쪽 채우기|오른쪽 채우기|위쪽 채우기|왼쪽 채우기|원본과 범위를 확인하세요.",
  "Fill down|Fill right|Fill up|Fill left|Cannot fill. Check the source and range."
);
const fillMode = createElement("select");
const modes = labels(
  "一般填滿|等差數列|等比數列|只填空白|就近填滿空白|線性內插|線性趨勢|編號遞增|每天|週一至週五|每週|每月|每季|每年|月初|月初平日|季初|季末|月底|月底平日|循環長度",
  "通常のコピー|等差数列|等比数列|空白のみ|最も近い値で空白を埋める|線形補間|線形トレンド|連番|毎日|平日|毎週|毎月|四半期|毎年|月初|月初の平日|四半期初|四半期末|月末|月末の平日|周期",
  "일반 채우기|등차수열|등비수열|빈 셀만|가장 가까운 값으로 빈 셀 채우기|선형 보간|선형 추세|일련번호|매일|평일|매주|매월|분기별|매년|월초|첫 평일|분기 초|분기 말|월말|마지막 평일|반복 주기",
  "Normal fill|Linear series|Growth series|Fill blanks only|Fill blanks from nearest|Linear interpolation|Linear trend|Serial IDs|Daily|Weekdays|Weekly|Monthly|Quarterly|Yearly|Month start|First weekday|Quarter start|Quarter end|Month end|Last weekday|Cycle length"
);
fillMode.id = "fill-mode";
aria(fillMode,"label",modes.join(" / "));
const fillKeys = ["","series","growth","blanks_only","nearest","interpolate","trend","serial","day","weekday","week","month","quarter","year","month_start","first_weekday","quarter_start","quarter_end","month_end","last_weekday"];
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
const textModes = [
  ["","文字整理","テキスト整形","텍스트 정리","Text cleanup"],
  ["trim","去除首尾空白","前後の空白を削除","앞뒤 공백 제거","Trim outer whitespace"],
  ["compact","合併多餘空白","連続する空白をまとめる","연속 공백 줄이기","Collapse whitespace"],
  ["upper","轉為大寫","大文字に変換","대문자로 변환","Uppercase"],
  ["lower","轉為小寫","小文字に変換","소문자로 변환","Lowercase"],
  ["proper","單字首字母大寫","単語の先頭を大文字にする","단어 첫 글자를 대문자로","Capitalize words"],
  ["clean","移除控制字元","制御文字を削除","제어 문자 제거","Remove control characters"],
  ["number","轉為數值","数値に変換","숫자로 변환","Convert to number"],
  ["halfwidth","英數轉半形","英数字を半角にする","영숫자 반각 변환","Halfwidth letters and digits"],
  ["fullwidth","英數轉全形","英数字を全角にする","영숫자 전각 변환","Fullwidth letters and digits"]
];
const textError = ["無法整理文字，請檢查選區及內容長度。","選択範囲と文字数を確認してください。",
  "선택 범위와 텍스트 길이를 확인하세요.","Check the selection and text length."][languageIndex];
textTools.id = "text-transform";
for (const [key,...names] of textModes) textTools.add(new Option(names[languageIndex],key));
aria(textTools,"label",textTools.options[0].text);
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
const controls = ["distinct-rows","split-text","text-transform","manage-names","values","transpose","paste-special",...fillIds,"install-office","office-home","new","open","update","save","pdf","pdf-range","apply","up","down","left","right","sheet","cut","copy","paste","sheet-add","sheet-rename"].map($);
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
    dataCell(...active).focus();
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
// 工作表內座標與資料頁索引分開。頁面外的凍結儲存格只顯示標題，點擊會跳至原格。
const paneLabels=labels(
  "凍結窗格|凍結首列|凍結首欄|取消凍結|凍結選取儲存格上方的列及左側的欄",
  "ウィンドウ枠の固定|先頭行の固定|先頭列の固定|固定を解除|選択セルの上の行と左の列を固定",
  "틀 고정|첫 행 고정|첫 열 고정|틀 고정 취소|선택한 셀 위의 행과 왼쪽 열 고정",
  "Freeze panes|Freeze top row|Freeze first column|Unfreeze panes|Freeze rows above and columns left of the active cell"
);
const freezeMenu=createElement("select");
freezeMenu.id="freeze-panes";
aria(freezeMenu,"label",paneLabels[0]);
freezeMenu.title=paneLabels[4];
for(const [i,mode] of ["","active","row","column","clear"].entries()){
  freezeMenu.add(new Option(paneLabels[i?i-1:0],mode));
}
freezeMenu.options[0].disabled=true;
freezeMenu.options[1].textContent=paneLabels[4];
freezeMenu.style.maxWidth="min(14em,100%)";
$("view-tools").prepend(freezeMenu);
freezeMenu.onchange=()=>{
  const mode=freezeMenu.value;
  freezeMenu.selectedIndex=0;
  if(!mode || !view || busy) return;
  const point=sheetLocation();
  const rows=mode==="active"?point.row-1:Number(mode==="row");
  const columns=mode==="active"?point.column-1:Number(mode==="column");
  if(rows===(view.frozen?.rows||0) && columns===(view.frozen?.columns||0)) return;
  makeSheetStep({op:"freeze",sheet:view.sheet,rows,columns});
};
// 在同一份草稿上分頁篩選。原始列號保留給定位和 Agent 使用。
function installRangeFilter(){
  const [title,clear,close,prev,next,blank,apply,all,search,more,limit,none,hint]=labels(
    "篩選|清除篩選|關閉|上一頁|下一頁|（空白）|套用|全部|搜尋欄位值|請搜尋以縮小候選範圍|請選取含標題與資料的範圍，最多 32 欄及十萬個資料格。|沒有符合的資料|點選結果可回到原始儲存格",
    "フィルター|すべて解除|閉じる|前へ|次へ|（空白）|適用|すべて|値を検索|検索で候補を絞り込んでください|見出しとデータを含む範囲を選択してください。最大32列、10万セル。|一致するデータがありません|セルを選ぶと元の位置に移動します",
    "필터|필터 지우기|닫기|이전|다음|（빈 셀）|적용|모두|값 검색|검색으로 범위를 좁히세요|제목과 데이터가 있는 범위를 선택하세요. 최대 32열, 10만 셀입니다.|일치하는 데이터 없음|셀을 클릭하면 원래 위치로 이동합니다",
    "Filter|Clear filters|Close|Previous|Next|(Blanks)|Apply|All|Search values|Search to narrow the list|Select headers and data, up to 32 columns and 100,000 data cells.|No matches|Click a result to jump to the original cell"
  );
  function node(tag,id,text){
    const el=createElement(tag);
    if(id) el.id=id;
    if(text) el.textContent=text;
    return el;
  }
  function button(id,text,action){
    const el=node("button",id,text);
    el.onclick=action;
    return el;
  }
  const [ascending,descending,unsort,resetOrder]=labels(
    "升冪|降冪|取消此欄排序|清除排序",
    "昇順|降順|この列の並べ替えを解除|並べ替えを解除",
    "오름차순|내림차순|이 열 정렬 취소|정렬 지우기",
    "Ascending|Descending|Remove column sort|Clear sorting"
  );
  const open=button("range-filter",title,start);
  $("view-tools").prepend(open);
  controls.push(open);
  const panel=node("dialog","filter-panel"),bar=node("div","filter-bar"),heading=node("strong");
  const scroll=node("div","filter-scroll"),table=node("table"),foot=node("div","filter-foot"),count=node("output","filter-count");
  const reset=button("filter-reset",clear,()=>load(0,new Map(),sort,null,null));
  const back=button("filter-prev",prev,()=>load(Math.max(0,offset-pageRows),rules));
  const forward=button("filter-next",next,()=>load(following,rules));
  const restore=button("filter-unsort",resetOrder,()=>load(0,rules,[]));
  bar.append(heading,restore,reset,button("",close,()=>panel.close()));
  scroll.append(table);
  foot.append(count,back,forward);
  panel.append(bar,scroll,foot);
  aria(panel,"label",title);
  const menu=node("dialog","filter-menu"),caption=node("strong"),query=node("input","filter-search"),values=node("div","filter-values"),note=node("small");
  const accept=button("filter-apply",apply,()=>finish(false));
  accept.className="primary";
  const buttons=node("div","filter-actions");
  buttons.append(button("filter-all",all,()=>finish(true)),button("",close,()=>menu.close()),accept);
  query.type="search";
  query.placeholder=search;
  aria(query,"label",search);
  const orderButtons=node("div","filter-order");
  const asc=button("filter-asc","↑ "+ascending,()=>orderBy(false));
  const desc=button("filter-desc","↓ "+descending,()=>orderBy(true));
  const remove=button("filter-remove-order",unsort,()=>orderBy(null));
  orderButtons.append(asc,desc,remove);
  const [duplicate,unique]=labels("重複值|只出現一次","重複する値|一度だけ","중복 값|한 번만","Duplicates|Occurs once");
  const frequencies=node("div","filter-frequency");
  let frequency,rank;
  const [rankTitle,topText,bottomText,rankHint,rankClear,rankSize]=labels(
    "排名|最高|最低|僅計數值，保留並列。輸入 1 至 100000。|清除排名|筆數",
    "順位|上位|下位|数値のみ、同順位を含む。1～100000。|順位を解除|件数",
    "순위|상위|하위|숫자만 비교하며 동점 포함. 1~100000.|순위 지우기|개수",
    "Rank|Top|Bottom|Numbers only, including ties. Enter 1–100000.|Clear rank|Count"
  );
  const [unitTitle,percentText,percentHint]=labels(
    "排名單位|百分比|輸入 1 至 100。依數值筆數進位，保留並列。",
    "順位の単位|割合|1～100。数値の件数で切り上げ、同順位を含む。",
    "순위 단위|백분율|1~100. 숫자 개수를 기준으로 올림하며 동점을 포함합니다.",
    "Rank unit|Percent|Enter 1–100. Round up numeric rows and include ties."
  );
  const unit=node("select","filter-unit");
  unit.add(new Option(rankSize,"count"));
  unit.add(new Option(percentText+" (%)","percent"));
  aria(unit,"label",unitTitle);
  unit.onchange=validateRank;
  const ranking=node("div","filter-ranking"),direction=node("select","filter-direction");
  direction.add(new Option(topText,"top"));
  direction.add(new Option(bottomText,"bottom"));
  aria(direction,"label",rankTitle);
  const amount=node("input","filter-amount");
  amount.inputMode="numeric";
  aria(amount,"label",rankSize);
  amount.oninput=validateRank;
  amount.onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing&&!accept.disabled)finish(false);};
  const clearRank=button("filter-clear-rank",rankClear,()=>{
    if(busy)return;
    menu.close();
    load(0,rules,sort,frequency,null);
  });
  ranking.append(direction,amount,unit,clearRank);
  function validateRank(){
    const percent=unit.value==="percent";
    aria(amount,"label",percent?percentText:rankSize);
    accept.disabled=!/^[1-9][0-9]{0,5}$/.test(amount.value)||Number(amount.value)>(percent?100:100000);
    aria(amount,"invalid",accept.disabled);
    note.textContent=percent?percentHint:rankHint;
  }
  function byFrequency(mode){
    if(busy) return;
    const active=frequency?.column===column && frequency.mode===mode;
    menu.close();
    load(0,rules,sort,active?null:{column,mode});
  }
  const duplicates=button("filter-duplicate",duplicate,()=>byFrequency("duplicate"));
  const singles=button("filter-unique",unique,()=>byFrequency("unique"));
  const [rangeText,minText,maxText,rangeHint,badRange]=labels(
    "數值範圍|下限|上限|含邊界，可只填一端。|請輸入有效數字，下限不可大於上限。",
    "数値範囲|下限|上限|境界を含み、片方のみでも可。|有効な数値を小さい順に入力してください。",
    "숫자 범위|최솟값|최댓값|경곗값 포함, 한쪽만 입력 가능.|올바른 숫자를 오름차순으로 입력하세요.",
    "Number range|Minimum|Maximum|Inclusive. Either limit may be blank.|Enter valid numbers in ascending order."
  );
  const bounds=node("div","filter-bounds");
  const toggle=button("filter-number",rangeText,()=>mode(bounds.hidden));
  const rankToggle=button("filter-rank",rankTitle,()=>{
    mode(false,ranking.hidden);
    if(!ranking.hidden)amount.select();
  });
  frequencies.append(duplicates,singles,toggle,rankToggle);
  function bound(id,title){
    const label=node("label","",title),field=node("input",id);
    field.inputMode="decimal";
    field.oninput=validateBounds;
    field.onkeydown=e=>{if(e.key==="Enter" && !e.isComposing && !accept.disabled) finish(false);};
    label.append(field);
    bounds.append(label);
    return field;
  }
  const low=bound("filter-min",minText),high=bound("filter-max",maxText);
  function validateBounds(){
    const parse=field=>{
      const text=field.value.trim();
      if(!text)return undefined;
      return /^[+-]?(?:[0-9]+(?:[.][0-9]*)?|[.][0-9]+)(?:e[+-]?[0-9]+)?$/i.test(text)?Number(text):NaN;
    };
    const min=parse(low),max=parse(high);
    const invalid=[min,max].some(n=>n!==undefined&&!Number.isFinite(n))||min>max;
    accept.disabled=invalid||(min===undefined && max===undefined);
    note.textContent=invalid?badRange:rangeHint;
    return {column,min,max};
  }
  const [list,contains,starts,ends,negate,tip]=labels(
    "勾選欄位值|包含|開頭是|結尾是|排除符合項|比對全部資料列，不分大小寫。",
    "値を選択|含む|で始まる|で終わる|一致を除外|全行を大文字と小文字を区別せずに検索します。",
    "값 선택|포함|시작 문자|끝 문자|일치 제외|모든 행에서 대소문자를 구분하지 않습니다.",
    "Select values|Contains|Starts with|Ends with|Exclude matches|Matches all rows, ignoring case."
  );
  const operator=node("select","filter-operator");
  aria(operator,"label",title);
  for(const [value,name] of [["",list],["contains",contains],["starts_with",starts],["ends_with",ends]])
    operator.add(new Option(name,value));
  operator.onchange=()=>{mode(false);query.focus();};
  function mode(numeric,rankMode=false){
    clearTimeout(debounce);
    version++;
    aria(toggle,"pressed",numeric);
    aria(rankToggle,"pressed",rankMode);
    ranking.hidden=!rankMode;
    searchBar.hidden=numeric || rankMode;
    values.hidden=numeric || rankMode || !!operator.value;
    excludeLabel.lastChild.textContent=operator.value?negate:excludeText;
    bounds.hidden=!numeric || rankMode;
    if(rankMode || numeric || operator.value){
      duplicates.disabled=singles.disabled=asc.disabled=desc.disabled=remove.disabled=false;
      if(rankMode) validateRank();
      else if(numeric) validateBounds();
      else {
        note.textContent=tip;
        accept.disabled=!query.value;
      }
    }else{
      note.textContent="";
      choices(version);
    }
    positionMenu();
  }
  const [excludeText]=labels("排除勾選值","選択した値を除外","선택한 값 제외","Exclude checked values");
  const exclude=node("input","filter-exclude"),excludeLabel=node("label"),searchBar=node("div","filter-search-bar");
  exclude.type="checkbox";
  excludeLabel.append(exclude,excludeText);
  searchBar.append(operator,query,excludeLabel);
  menu.append(caption,orderButtons,frequencies,ranking,bounds,searchBar,values,note,buttons);
  document.body.append(panel,menu);
  let area,rules,offset,following,column,chosen,debounce,version=0,sort=[];
  function orderBy(direction){
    if(busy) return;
    const order=sort.slice(),index=order.findIndex(key=>key.column===column);
    if(direction===null){
      if(index<0) return;
      order.splice(index,1);
    }else{
      order[index<0?order.length:index]={column,descending:direction};
    }
    menu.close();
    load(0,rules,order);
  }
  const read=(extra,filters=rules,current)=>findSheetPage({row:undefined,column:undefined,filter_range:{
    ...area,criteria:[...filters.values()],...extra}},null,current);
  async function start(){
    if(!officeCanFind() || dialogOpen() || !commit()) return;
    area=selection?{...selection}:{sheet:view.sheet,row:1,column:1,bottom:view.used_rows,right:view.used_columns};
    if(area.bottom===rowLimit) area.bottom=view.used_rows;
    if(area.right===columnLimit) area.right=view.used_columns;
    const width=area.right-area.column+1;
    if(!width || width<1 || width>32 || area.bottom<=area.row || (area.bottom-area.row)*width>100000){
      status(limit);return;
    }
    heading.textContent=title+" · "+rangeReference(area);
    table.replaceChildren();
    count.textContent="";
    restore.disabled=back.disabled=forward.disabled=reset.disabled=true;
    filterPages.clear();
    panel.showModal();
    await load(0,new Map(),[],null,null);
  }
  async function load(index,filters,order=sort,occurrence=frequency,placement=rank){
    if(busy || !panel.open) return;
    try{
      const page=await read({offset:index,sort:order,frequency:occurrence,rank:placement},filters);
      if(!panel.open) return;
      frequency=occurrence;
      rank=placement;
      rules=filters;
      sort=order;
      restore.disabled=!sort.length;
      offset=index;
      following=page.next_offset;
      reset.disabled=!rules.size && !frequency && !rank;
      back.disabled=!offset;
      forward.disabled=following==null;
      const header=node("thead"),line=node("tr"),body=node("tbody");
      line.append(node("th","","#"));
      page.headers.forEach((name,i)=>{
        const col=area.column+i,cell=node("th");
        const label=name||columnName(col);
        const sortRank=sort.findIndex(key=>key.column===col);
        const selected=frequency?.column===col;
        const flag=(sortRank<0?"":(sort[sortRank].descending?" ↓":" ↑")+(sortRank+1))+
          (rank?.column===col?" · "+(rank.mode==="top"?topText:bottomText)+" "+(rank.count??rank.percent+"%"):"")+
          (selected?" · "+(frequency.mode==="duplicate"?duplicate:unique):"")+
          (rules.has(col)&&!rules.get(col).values?" · "+({contains,starts_with:starts,ends_with:ends}[rules.get(col).operator]||rangeText):"")+
          (rules.get(col)?.exclude?" · "+(rules.get(col).operator?negate:excludeText):"");
        if(sortRank===0) aria(cell,"sort",sort[sortRank].descending?"descending":"ascending");
        const b=button("filter-col-"+col,label+flag+(rules.has(col)?" ●":" ▾"),()=>options(col,label));
        aria(b,"pressed",rules.has(col)||selected||rank?.column===col);
        b.title=label+flag;
        cell.append(b);
        line.append(cell);
      });
      header.append(line);
      for(const {row,cells} of page.rows){
        const tr=node("tr");
        tr.append(node("th","",String(row)));
        cells.forEach((text,i)=>{
          const td=node("td"),ref=columnName(area.column+i)+row;
          const b=button("",text,()=>{if(!busy){panel.close();jump(ref);}});
          b.title=ref+" · "+text;
          aria(b,"label",b.title);
          td.append(b);
          tr.append(td);
        });
        body.append(tr);
      }
      table.replaceChildren(header,body);
      scroll.scrollTop=0;
      count.textContent=page.matches?(index+1)+"–"+(index+page.rows.length)+" / "+page.matches+" · "+hint:none;
    }catch(error){count.textContent=error.message;}
  }
  function options(col,label){
    if(busy) return;
    complete=null;
    column=col;
    const key=sort.find(item=>item.column===col);
    aria(asc,"pressed",!!key && !key.descending);
    aria(desc,"pressed",!!key?.descending);
    remove.hidden=!key;
    aria(duplicates,"pressed",frequency?.column===col && frequency.mode==="duplicate");
    aria(singles,"pressed",frequency?.column===col && frequency.mode==="unique");
    const criterion=rules.get(col);
    chosen=new Set(criterion?.values||[]);
    exclude.checked=!!criterion?.exclude;
    caption.textContent=label;
    aria(menu,"label",label);
    operator.value=criterion?.operator||"";
    query.value=criterion?.text||"";
    values.replaceChildren();
    note.textContent="";
    low.value=criterion?.min??"";
    high.value=criterion?.max??"";
    menu.showModal();
    const ranked=rank?.column===col;
    clearRank.hidden=!ranked;
    direction.value=ranked?rank.mode:"top";
    unit.value=ranked&&rank.percent!=null?"percent":"count";
    amount.value=ranked?String(rank.count??rank.percent):"10";
    mode(!ranked&&!!criterion&&!criterion.values&&!criterion.operator,ranked);
  }
  function positionMenu(){
    if(!menu.open) return;
    const anchor=$("filter-col-"+column).getBoundingClientRect();
    const x=Math.max(6,Math.min(anchor.left,innerWidth-menu.offsetWidth-6));
    const below=innerHeight-anchor.bottom-10,above=anchor.top-10;
    const flip=below<270 && above>below;
    menu.style.maxHeight=Math.max(165,Math.min(innerHeight*.75,flip?above:below))+"px";
    const y=flip?anchor.top-menu.offsetHeight-4:anchor.bottom+4;
    menu.style.left=x+"px";
    menu.style.top=Math.max(6,Math.min(y,innerHeight-menu.offsetHeight-6))+"px";
  }
  window.addEventListener("resize",positionMenu);
  menu.onclick=event=>{
    if(event.target!==menu) return;
    const box=menu.getBoundingClientRect();
    if(event.clientX<box.left || event.clientX>box.right || event.clientY<box.top || event.clientY>box.bottom) menu.close();
  };
  let complete=null;
  async function choices(ticket){
    if(!menu.open || ticket!==version) return;
    if(busy){debounce=setTimeout(()=>choices(ticket),100);return;}
    accept.disabled=true;
    duplicates.disabled=singles.disabled=asc.disabled=desc.disabled=remove.disabled=true;
    try{
      // 完整清單才能在本機搜尋。被截斷的欄位仍交給引擎比對全部資料。
      const term=query.value.toLowerCase();
      if(complete){
        const matching=[];
        for(const [label,text] of complete) if(text.includes(term)) matching.push(label);
        values.replaceChildren(...matching);
        note.textContent=matching.length?"":none;
        positionMenu();
        accept.disabled=!chosen.size || chosen.size>256;
        return;
      }
      const page=await read({choices:column,query:query.value},rules,()=>menu.open && ticket===version);
      if(!menu.open || ticket!==version) return;
      if(!term && page.clipped===false) complete=[];
      const fragment=document.createDocumentFragment();
      for(const [text,n] of page.choices){
        const label=node("label"),check=node("input");
        check.type="checkbox";
        check.checked=chosen.has(text);
        check.onchange=()=>{
          if(check.checked) chosen.add(text);
          else chosen.delete(text);
          accept.disabled=!chosen.size || chosen.size>256;
        };
        label.append(check,node("span","",text||blank),node("small","",String(n)));
        fragment.append(label);
        if(complete) complete.push([label,text.toLowerCase()]);
      }
      values.replaceChildren(fragment);
      note.textContent=page.clipped?more:page.choices.length?"":none;
      positionMenu();
      accept.disabled=!chosen.size || chosen.size>256;
    }catch(error){if(ticket===version) note.textContent=error.message;}
    finally{if(ticket===version) duplicates.disabled=singles.disabled=asc.disabled=desc.disabled=remove.disabled=false;}
  }
  query.onkeydown=e=>{
    if(operator.value && e.key==="Enter" && !e.isComposing && !accept.disabled)finish(false);
  };
  query.oninput=()=>{
    if(operator.value){accept.disabled=!query.value;return;}
    clearTimeout(debounce);
    const ticket=++version;
    if(complete) choices(ticket);
    else debounce=setTimeout(()=>choices(ticket),220);
  };
  // 前一個選單的關閉事件可能晚於下一個欄位開啟。
  menu.onclose=()=>{if(!menu.open){version++;complete=null;clearTimeout(debounce);}};
  panel.onclose=()=>{if(!panel.open) filterPages.clear();};
  function finish(remove){
    if(busy) return;
    const filters=new Map(rules);
    if(!remove && !ranking.hidden){
      validateRank();
      if(accept.disabled)return;
      menu.close();
      load(0,rules,sort,frequency,{column,mode:direction.value,[unit.value]:Number(amount.value)});
      return;
    }
    if(remove) filters.delete(column);
    else if(!bounds.hidden){
      const range=validateBounds();
      if(accept.disabled)return;
      filters.set(column,range);
    }
    else if(operator.value){
      if(!query.value)return;
      filters.set(column,{column,operator:operator.value,text:query.value,exclude:exclude.checked});
    }
    else filters.set(column,{column,values:[...chosen],exclude:exclude.checked});
    menu.close();
    load(0,filters,sort,frequency,remove&&rank?.column===column?null:rank);
  }
}
installRangeFilter();

function updateFreeze(){
  freezeMenu.disabled=busy || !view;
  const {rows=0,columns=0}=view?.frozen||{};
  freezeMenu.options[1].disabled=!view || (view.row+active[0]===1 && view.column+active[1]===1);
  freezeMenu.options[4].disabled=!(rows || columns);
  freezeMenu.options[0].textContent=paneLabels[0]+(rows||columns?" · "+columnName(columns+1)+(rows+1):"");
}
let extraColumns=0, hasPanes=false;
const dataCell=(r,c)=>gridRows[r]?.cells[c+1+extraColumns];
function clearPanes(){
  if(!hasPanes) return;
  for(const node of grid.querySelectorAll(".pane-extra")) node.remove();
  extraColumns=0;
}
function renderPanes(){
  const {top=0,left=0,headers=[]}=view.frozen||{};
  extraColumns=left;
  const head=$("columns");
  function extra(row,tag,r,c,value){
    const cell=createElement(tag);
    cell.className="pane-extra";
    cell.textContent=value;
    cell.title=value;
    cell.dataset.sourceRow=r;
    cell.dataset.sourceColumn=c;
    row.insertBefore(cell,row.cells[c] || null);
  }
  for(let c=1;c<=left;c++){
    extra(head.rows[0],"th",view.row,c,columnName(c));
    for(const row of gridRows){
      const r=row.sectionRowIndex;
      extra(row,"td",view.row+r,c,headers[top+r][c-1]);
    }
  }
  for(let r=1;r<=top;r++){
    const row=head.insertRow();
    row.className="pane-extra";
    extra(row,"th",r,view.column,String(r));
    headers[r-1].forEach((value,i)=>{
      const c=i<left?i+1:view.column+i-left;
      extra(row,"td",r,c,value);
    });
  }
  layoutPanes();
}
function layoutPanes(){
  if(!view || !gridRows.length) return;
  const {rows=0,columns=0}=view.frozen||{};
  const scroller=$("scroller");
  if(!rows && !columns && !hasPanes) return;
  hasPanes=!!(rows || columns);
  const zoom=parseFloat(grid.style.zoom)||1;
  const fixedRows=Math.min(rows,8,Math.max(0,Math.floor((scroller.clientHeight/zoom-80)/31)));
  const fixedCols=Math.min(columns,4,Math.max(0,Math.floor((scroller.clientWidth/zoom-150)/124)));
  const heights=[...grid.rows].slice(0,fixedRows+1).map(row=>row.offsetHeight);
  const widths=[...grid.rows[0].cells].slice(0,fixedCols+1).map(cell=>cell.offsetWidth);
  const offsets=values=>values.reduce((list,n)=>[...list,list.at(-1)+n],[0]);
  const y=offsets(heights),x=offsets(widths);
  scroller.style.scrollPadding=hasPanes?(zoom*y.at(-1))+"px 0 4px "+(zoom*x.at(-1))+"px":"";
  for(const row of grid.rows){
    const r=row.rowIndex;
    for(const cell of row.cells){
      const c=cell.cellIndex;
      const top=hasPanes && r<=fixedRows, left=hasPanes && c<=fixedCols;
      if(!top && !left && !cell.classList.contains("pane-pin")) continue;
      cell.classList.toggle("pane-pin",top || left);
      cell.classList.toggle("pane-bottom",!!fixedRows && r===fixedRows);
      cell.classList.toggle("pane-right",!!fixedCols && c===fixedCols);
      cell.style.top=top?y[r]+"px":"";
      cell.style.left=left?x[c]+"px":"";
      cell.style.zIndex=top && left?"4":top?"3":left?"2":"";
    }
  }
}
const paneObserver=new ResizeObserver(layoutPanes);
paneObserver.observe($("scroller"));
paneObserver.observe(grid);
document.addEventListener("input",event=>{if(event.target.id==="zoom-slider") layoutPanes();});

const selectCell = (cell, selected = true) => aria(cell,"selected",selected);
// 只記錄畫面上選取的儲存格與標題，全欄選取也不會配置整欄資料。
let highlighted = new Set();
const pastedCells = new Set();
function choose(r, c, focus, extend = null, bounds = null) {
  undoneDraft = null;
  for (const node of pastedCells) node.classList.remove("pasted");
  pastedCells.clear();
  const old = dataCell(...active);
  active = [r,c];
  updateFreeze();
  const cell = dataCell(r,c);
  if (old && old!==cell) old.tabIndex = -1;
  if (cell.tabIndex!==0) cell.tabIndex = 0;
  const nextHighlight = new Set([cell]);
  const end = sheetLocation();
  anchor = extend || end;
  selection = null;
  const {axis}=anchor;
  if (bounds || axis || anchor.row!==end.row || anchor.column!==end.column) {
    let row = Math.min(anchor.row,end.row), column = Math.min(anchor.column,end.column);
    let bottom = Math.max(anchor.row,end.row), right = Math.max(anchor.column,end.column);
    if (bounds) ({row,column,bottom,right}=bounds);
    if (axis&1) { column=1; right=columnLimit; }
    if (axis&2) { row=1; bottom=rowLimit; }
    selection = {sheet:view.sheet,row,column,bottom,right};
    for (let i=Math.max(view.row,row);i<=Math.min(bottom,view.row+view.cells.length-1);i++)
      for (let j=Math.max(view.column,column);j<=Math.min(right,view.column+view.cells[0].length-1);j++)
        nextHighlight.add(dataCell(i-view.row,j-view.column));
    const rows=column===1 && right===columnLimit, cols=row===1 && bottom===rowLimit;
    if (rows || cols) anchor={...anchor,axis:(rows?1:0)+(cols?2:0)};
    if (rows || cols) for (const th of grid.querySelectorAll("th:not(.pane-extra)")) {
      const i=th.parentNode.sectionRowIndex+view.row, j=th.cellIndex-extraColumns+view.column-1;
      if (th.scope==="row" ? rows && i>=row && i<=bottom : cols && j>=column && j<=right)
        nextHighlight.add(th);
    }
    address.value = address.defaultValue = rows && !cols ? row+":"+bottom : cols && !rows ? columnName(column)+":"+columnName(right) : columnName(column)+row+":"+columnName(right)+bottom;
  } else address.value = address.defaultValue = position(r,c);
  for (const node of highlighted) if (!nextHighlight.has(node)) selectCell(node,false);
  for (const node of nextHighlight) if (!highlighted.has(node)) selectCell(node);
  highlighted = nextHighlight;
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
  clearPanes();
  const old = view;
  const same = old && old.sheet === next.sheet && old.row === next.row && old.column === next.column;
  view = next;
  const sheetsChanged=!old || JSON.stringify(old.sheets)!==JSON.stringify(view.sheets);
  const ranges=view.named_ranges || [];
  names.hidden=!ranges.length;
  if (!names.hidden && (sheetsChanged || old.more_names!==view.more_names ||
      JSON.stringify(old.named_ranges)!==JSON.stringify(ranges))) {
    names.replaceChildren(new Option(namesTitle+(view.more_names?"…":""),""),
      ...ranges.map(({name,selection:s})=>new Option(name+" · "+view.sheets[s.sheet].name+"!"+columnName(s.column)+s.row+
        (s.bottom===s.row && s.right===s.column ? "" : ":"+columnName(s.right)+s.bottom),name)));
  }
  needsRecalc = false;
  if (sheetsChanged) {
    sheetPicker.replaceChildren(...view.sheets.flatMap((item, index) => {
      if (item.state!=="visible") return [];
      const option = new Option(item.name, index);
      return [option];
    }));
    sheetTabs.replaceChildren(...view.sheets.flatMap((item,index) => {
      if (item.state!=="visible") return [];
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
  if (sheetsChanged || old.sheet!==view.sheet) for (const tab of sheetTabs.children) {
    const selected = Number(tab.dataset.sheet) === view.sheet;
    aria(tab,"pressed",selected);
    if (selected && old?.sheet !== view.sheet) tab.scrollIntoView({block:"nearest",inline:"nearest"});
  }
  // 同尺寸資料頁沿用表格節點，列欄座標由頁面起點換算。
  const reuse = old && old.cells.length===view.cells.length &&
    old.cells[0].length===view.cells[0].length;
  if (reuse) {
    if (old.row!==view.row) for (let r=0;r<gridRows.length;r++)
      gridRows[r].cells[0].textContent=view.row+r;
    if (old.column!==view.column) {
      const cells=$("columns").rows[0].cells;
      for (let c=1;c<cells.length;c++) cells[c].textContent=columnName(view.column+c-1);
    }
    // 重算可能改變其他儲存格的公式結果，只重繪畫面有變動的項目。
    view.cells.forEach((row,r) => row.forEach((data,c) => {
      const prior=old.cells[r][c];
      if(prior.display!==data.display || prior.input!==data.input || prior.formula!==data.formula)
        writeCell(dataCell(r,c),data);
    }));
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
    highlighted.clear();
    pastedCells.clear();
    active = [0,0];
  }
  if (!same && old) $("scroller").scrollTo(0,0);
  renderPanes();
  if (selected) choose(selected.row-view.row,selected.column-view.column,focus,selected.anchor,selected.bounds);
  else if (same && reuse) choose(...active,focus,anchor,selection);
  else choose(0,0,focus);
  updateTitle();
}
function enable() {
  updateFreeze();
  updateHistoryControls();
  $("find").disabled = !officeCanFind();
  controls.forEach(button => { button.disabled = busy || (!view && !["office-home","new","open","install-office"].includes(button.id)); });
  names.disabled = address.readOnly = busy || !view;
  aria(sheetTabs,"busy",busy);
  if (!view) { input.readOnly = true; updateInsertName(); return; }
  $("up").disabled ||= view.row === 1;
  $("left").disabled ||= view.column === 1;
  $("down").disabled ||= view.row+pageRows > rowLimit;
  $("right").disabled ||= view.column+pageColumns > columnLimit;
  input.readOnly = busy || view.cells[active[0]][active[1]].truncated;
  for (const id of ["apply","cut","paste","values","transpose","paste-special"]) $(id).disabled ||= input.readOnly;
  updateInsertName();
  enableFill();
}
function enableFill() {
  $("distinct-rows").disabled = $("split-text").disabled = textTools.disabled = busy || !view || !!anchor?.axis;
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
// 保留最近翻閱的頁面。鍵包含版本、工作表、草稿和結構操作，以字串長度限制總量。
const pendingPages = new Map(), filterPages = new Map();
function rememberPage(key,text,cache=pendingPages) {
  if (key.length+text.length > 4*1024*1024) return;
  cache.delete(key);
  cache.set(key,text);
  let units=0;
  for (const [k,v] of cache) units+=k.length+v.length;
  while (cache.size>8 || units>4*1024*1024) {
    const oldest=cache.keys().next().value;
    units-=oldest.length+cache.get(oldest).length;
    cache.delete(oldest);
  }
}
async function readSheetPage(extra) {
  const row = extra.row ?? view.row, column = extra.column ?? view.column;
  const dr = row-view.row, dc = column-view.column;
  const turn = view.revision && Object.keys(extra).every(k=>k==="row" || k==="column")
    && ((Math.abs(dr)===pageRows && !dc) || (Math.abs(dc)===pageColumns && !dr));
  const sheet=extra.sheet ?? view.sheet;
  const switchTab=view.revision && sheet!==view.sheet && row===1 && column===1 &&
    Object.keys(extra).every(k=>k==="sheet" || k==="row" || k==="column");
  if (!turn && !switchTab) {
    pendingPages.clear();
    return host.postMessage("sheet-page\n"+request(extra));
  }
  const key = request({sheet,row,column});
  if (pendingPages.has(key)) {
    const text = pendingPages.get(key);
    pendingPages.delete(key);
    pendingPages.set(key,text);
    return text;
  }
  const adjacent_pages = [];
  for (let i=1;turn && i<=3;i++) {
    const r=row+i*dr, c=column+i*dc;
    if (r<1 || r>rowLimit || c<1 || c>columnLimit) break;
    if (!pendingPages.has(request({row:r,column:c}))) adjacent_pages.push({row:r,column:c});
  }
  const batch = {row,column,adjacent_pages};
  const body = adjacent_pages.length && fitsRequest(batch,changes,sheetSteps) ? request(batch) : key;
  const reply = JSON.parse(await host.postMessage("sheet-page\n"+body));
  const pages = reply.adjacent_pages;
  delete reply.adjacent_pages;
  const text = JSON.stringify(reply);
  if (!reply.error && reply.revision===view.revision && reply.sheet===sheet &&
      reply.row===row && reply.column===column && key===request({sheet,row,column})) {
    if (Array.isArray(pages)) {
      for (const item of pages) {
        if (item.revision===view.revision && item.sheet===view.sheet &&
            adjacent_pages.some(p=>p.row===item.row && p.column===item.column))
          rememberPage(request({row:item.row,column:item.column}),JSON.stringify(item));
      }
    }
    rememberPage(key,text);
  }
  return text;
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
  writeCell(dataCell(r,c),data);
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
async function operation(action, extra = {}, replay = null, prepared = null) {
  if (!host) { status(t[16]); return; }
  const handoff = action === "selected";
  if (busy || manager.open || dialog.open || nameDialog.open || special.open || splitDialog.open) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  const replacing = action === "open" || action === "new" || handoff;
  if (replacing ? !(await decision()) : !replay && !commit()) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  if ((extra.paste || extra.fill || extra.text_transform || extra.split_text || extra.distinct_rows) && !fitsRequest(extra,changes,sheetSteps)) { status(t[35]); return; }
  clearTimeout(timer);
  busy = true;
  enable();
  if (action === "pdf" || action === "save" || action === "update") status(t[14]);
  try {
    const turn = action==="page" && !replay;
    const payload = turn ? null : handoff ? "selected" : replacing ? "sheet-" + action : "sheet-" + action + "\n" + request(extra,replay?.changes,replay?.steps);
    if (!turn) pendingPages.clear();
    const text = prepared ? null : turn ? await readSheetPage(extra) : await host.postMessage(payload);
    if (text === "C") { status(dirty() ? t[18] : ""); return; }
    const reply = prepared || JSON.parse(text);
    if (reply.error) {
      status(locale==="zh" ? reply.error : extra.text_transform ? textError : extra.fill ? fillLabels[4] : extra.paste ? t[36] : reply.error);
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
      if (extra.paste || extra.fill || extra.text_transform || extra.split_text || extra.distinct_rows) {
        // 引擎完成整個矩形的檢查與重算後，才一次提交畫面、草稿及歷程。
        const {sheet,row,column,bottom,right,changes:items} = reply.filled || reply.pasted || reply.transformed || reply.split || reply.distinct;
        delete reply.distinct;
        delete reply.split;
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
      // 開啟或重新計算後的頁面也可在返回時重用，避開尚未更新公式的草稿。
      if (view.revision && (replacing || (turn && !Object.keys(extra).length)))
        rememberPage(request({}),text);
      const range = replay?.entry;
      if (range?.cells && !range.batchSize && !range.anchor && !replay.backwards) {
        for (let r=range.row;r<=Math.min(range.bottom,view.row+view.cells.length-1);r++)
          for (let c=range.column;c<=Math.min(range.right,view.column+view.cells[0].length-1);c++){
            const node=dataCell(r-view.row,c-view.column);
            node.classList.add("pasted");
            pastedCells.add(node);
          }
        status((dirty() ? t[18]+" · " : "")+position(...active)+":"+columnName(range.right)+range.bottom);
      } else status(dirty() ? t[18] : "");
    }
    return true;
  } catch { status(t[16]); }
  finally { busy = false; enable(); }
}
function officeCanFind() {
  return !!view && !!host && !busy && !dialog.open && !nameDialog.open && !special.open && !splitDialog.open;
}
async function findSheetPage(extra, selected, current) {
  if (!officeCanFind()) throw Error(t[16]);
  if (!commit()) throw Error(t[17]);
  clearTimeout(timer);
  // 候選值沿用原生橋接佇列。切換模式後仍能立即套用，過期的查詢不送出。
  const background=!!extra.filter_range?.choices;
  if(!background){busy=true;enable();}
  try {
    // 篩選只在本次面板內重用，避免清除工作表翻頁快取。
    const key=extra.filter_range && view.revision ? request(extra) : null;
    const cached=key && filterPages.get(key);
    const text=key || background
      ? cached ?? await host.postMessage("sheet-page\n"+(key??request(extra)),current)
      : await readSheetPage(extra);
    if(current && !current()) return null;
    const result=JSON.parse(text);
    if(key && !cached && !result.error && result.revision===view.revision &&
        result.sheet===view.sheet && $("filter-panel").open) rememberPage(key,text,filterPages);
    if (result.error) throw Error(result.error);
    if (selected) render(result,true,selected);
    return result;
  } finally {
    if(!background){busy=false;enable();}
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
bindOfficeInstaller(true);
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
  if (event.isComposing || walkSelection(event)) return;
  if (event.key === "Enter" && !event.shiftKey) {
    event.preventDefault();
    if (commit()) { choose(...active,true); if(needsRecalc) operation("page"); }
  } else if (event.key === "Escape" && view && !dialog.open) {
    event.stopPropagation();
    choose(...active,true);
    updateTitle();
  }
});
function pickCell(event,extend) {
  const pinned=event.target.closest("[data-source-row]");
  if(pinned){
    if(!busy && event.type!=="pointerover") moveCell(+pinned.dataset.sourceRow,+pinned.dataset.sourceColumn,extend);
    return false;
  }
  const th=event.target.closest("th");
  if (th && !busy && commit()){
    const axis=th.scope==="row"?1:th.cellIndex?2:3;
    const r=axis===1?th.parentNode.sectionRowIndex:active[0], c=axis===2?th.cellIndex-1-extraColumns:active[1];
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
// 保留矩形選區，讓焦點依填寫方向循環，跨頁時一併帶入選區邊界。
function walkSelection(event) {
  if (!selection || anchor.axis || event.ctrlKey || event.metaKey || event.altKey ||
      (event.key!=="Tab" && event.key!=="Enter")) return false;
  event.preventDefault();
  if (busy || event.isComposing) return true;
  const {row,column,bottom,right}=selection;
  const point=sheetLocation(), vertical=event.key==="Enter";
  const stride=vertical ? bottom-row+1 : right-column+1;
  const count=(bottom-row+1)*(right-column+1);
  const y=point.row-row, x=point.column-column;
  const offset=vertical ? x*stride+y : y*stride+x;
  const next=(offset+count+(event.shiftKey ? -1 : 1))%count;
  const major=Math.floor(next/stride), minor=next%stride;
  moveCell(row+(vertical ? minor : major),column+(vertical ? major : minor),true,selection);
  return true;
}
async function moveCell(row,column,extend,bounds=null) {
  if (row<1 || row>rowLimit || column<1 || column>columnLimit || !commit()) return;
  const point={row,column,anchor:extend ? anchor : null,bounds};
  if (view.cells[row-view.row]?.[column-view.column]) {
    choose(row-view.row,column-view.column,true,point.anchor,point.bounds);
    return;
  }
  try {
    await findSheetPage({row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns},point);
  } catch (error) { status(error.message); }
}
function pasteRequest(range,tsv,origin,values_only,transpose,skip_blanks) {
  const {sheet,row,column}=range;
  const page = view.cells[row-view.row]?.[column-view.column] ? {} :
    {row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns};
  return {...page,paste:{sheet,row,column,tsv,origin,values_only,transpose,skip_blanks}};
}
function pasteAt(...args) {
  return operation("page",pasteRequest(...args));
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
  if (busy || !view || event.isComposing || !event.target.matches("td")) return;
  const ctrl=event.ctrlKey || event.metaKey;
  if (event.key==="PageUp" || event.key==="PageDown") {
    const step=event.key==="PageUp" ? -1 : 1;
    if (ctrl && (event.shiftKey || event.altKey)) return;
    event.preventDefault();
    if (ctrl) {
      let index=view.sheet+step;
      while (view.sheets[index] && view.sheets[index].state!=="visible") index+=step;
      if (view.sheets[index]) await changeSheet(index);
    } else {
      const {row,column}=sheetLocation();
      const clamp=(n,max)=>Math.max(1,Math.min(n,max));
      await moveCell(event.altKey ? row : clamp(row+step*pageRows,rowLimit),
        event.altKey ? clamp(column+step*pageColumns,columnLimit) : column,event.shiftKey);
    }
    return;
  }
  if (event.altKey) return;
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
  if (walkSelection(event)) return;
  if (event.key==="Escape" && selection) {
    event.preventDefault(); choose(...active,true); return;
  }
  if (!input.readOnly && (event.key === "Delete" || event.key === "Backspace")) {
    event.preventDefault();
    if (selection) { clearRange(selection); return; }
    input.value = "";
    if (commit() && needsRecalc) operation("page");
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
function plainTSV(text){return /[\t\r\n]/.test(text) ? text : '"'+text.replaceAll('"','""')+'"';}
const special=$("special-dialog"),specialButton=$("paste-special");
function installSpecialPaste(){
  // 只在使用者開啟對話框時擷取一次剪貼簿。預覽及套用共用同一張試算表快照。
  const specialWords=labels(
    "選擇性貼上|運算方式|直接貼上|加上複製值|減去複製值|乘以複製值|除以複製值|貼上選項|重複填滿選區|預覽中…|變更格數|無變更|請檢查範圍、數字和除數。|套用|空白|請先複製資料。",
    "形式を選択して貼り付け|演算|そのまま貼り付け|コピーした値を加算|コピーした値を減算|コピーした値を乗算|コピーした値で除算|オプション|選択範囲に繰り返す|プレビュー中…|変更セル数|変更なし|範囲、数値、除数を確認してください。|適用|空白|データをコピーしてください。",
    "선택하여 붙여넣기|연산|그대로 붙여넣기|복사한 값 더하기|복사한 값 빼기|복사한 값 곱하기|복사한 값으로 나누기|옵션|선택 영역 반복 채우기|미리 보는 중…|변경된 셀 수|변경 없음|범위, 숫자 및 나누는 값을 확인하세요.|적용|빈 셀|먼저 데이터를 복사하세요.",
    "Paste Special|Operation|Replace|Add copied values|Subtract copied values|Multiply by copied values|Divide by copied values|Options|Repeat over selection|Previewing…|Cells to change|No changes|Check the size, numbers and divisor.|Apply|Blank|Copy some data first."
  );
  const specialForm=$("special-form"), math=$("special-operation"), only=$("special-values"),
    tile=$("special-tile"), flip=$("special-transpose"), skip=$("special-skip"),
    confirmPaste=$("special-apply"), message=$("special-message"), list=$("special-list");
  specialButton.textContent=$("special-title").textContent=specialWords[0];
  aria(specialButton,"description","Ctrl / ⌘ + Alt / ⌥ + V");
  // 共用工具列在編輯器初始化後才將剪貼簿按鈕分組。
  queueMicrotask(()=>extraPaste.after(specialButton));
  $("special-label").textContent=specialWords[1];
  $("special-options-title").textContent=specialWords[7];
  $("special-cancel").textContent=t[11];
  confirmPaste.textContent=specialWords[13];
  for(const [i,key] of ["","add","subtract","multiply","divide"].entries())
    math.add(new Option(["","＋  ","−  ","×  ","÷  "][i]+specialWords[i+2],key));
  for(const [box,label] of [[only,valuesLabel],[flip,transposeLabel],[skip,skipLabel],[tile,specialWords[8]]])
    box.labels[0].textContent=label;
  let snapshot=null, draftPaste=null, pasteSerial=0, pasteTimer, preferValues=true;
  function resetPreview(text) {
    ++pasteSerial;
    clearTimeout(pasteTimer);
    draftPaste=null;
    confirmPaste.disabled=true;
    list.replaceChildren();
    message.textContent=text;
  }
  function previewSpecial(){
    resetPreview(specialWords[9]);
    const mathMode=math.value;
    only.disabled=!!mathMode;
    only.checked=!!mathMode || preferValues;
    if(!snapshot) return;
    const {grid:packet,plain,range}=snapshot;
    const serial=pasteSerial;
    const current=()=>special.open && pasteSerial===serial;
    pasteTimer=setTimeout(async()=>{
      if(!current()) return;
      try {
        const table=packet && (only.checked ? packet.values : packet);
        const tsv=packet ? table.tsv : plainTSV(plain);
        const origin=packet ? {...table.origin,sheet:range.sheet} : undefined;
        const extra=pasteRequest(range,tsv,origin,!packet && only.checked,flip.checked,skip.checked);
        if(tile.checked) Object.assign(extra.paste,{bottom:range.bottom,right:range.right});
        if(mathMode) extra.paste.operation=mathMode;
        if(!fitsRequest(extra,changes,sheetSteps)){message.textContent=t[35];return;}
        const body=request(extra);
        const raw=await host.postMessage("sheet-page\n"+body,current);
        if(!current()) return;
        const reply=JSON.parse(raw);
        if(reply.error) {message.textContent=locale==="zh"?reply.error:specialWords[12];return;}
        const {changes:items,...bounds}=reply.pasted;
        $("special-range").textContent=rangeReference(bounds);
        message.textContent=items.length ? specialWords[10]+" · "+items.length : specialWords[11];
        for(const item of items.slice(0,3)){
          const line=createElement("div");
          const formula=item.after_value!==undefined;
          const fields=[columnName(item.column)+item.row,formula?"ƒ "+numberFormat.format(item.before_value):item.before];
          if(mathMode) {
            line.className="math";
            fields.push(math.selectedOptions[0].text[0]+" "+item.operand);
          }
          fields.push("→",formula?numberFormat.format(item.after_value):item.after);
          for(const [index,part] of fields.entries()){
            const field=createElement("span");
            field.textContent=part || "("+specialWords[14]+")";
            field.title=formula && index===1 ? item.before :
              formula && index===fields.length-1 ? item.after : field.textContent;
            line.append(field);
          }
          list.append(line);
        }
        if(items.length) {
          draftPaste={extra,body,reply};
          confirmPaste.disabled=false;
        }
      } catch { if(current) message.textContent=specialWords[12]; }
    },100);
  }
  specialButton.onclick=async()=>{
    if(!host || !view || busy || dialogOpen() || input.readOnly || !commit()) return;
    if(anchor?.axis) {status(t[35]);return;}
    const range=selection || sheetLocation();
    clearTimeout(timer);
    specialForm.reset();
    preferValues=true;
    tile.checked=!!selection;
    tile.disabled=!selection;
    only.disabled=false;
    snapshot=null;
    resetPreview(specialWords[9]);
    const serial=pasteSerial;
    $("special-range").textContent=rangeReference(range);
    special.showModal();
    const current=()=>special.open && serial===pasteSerial;
    try {
      const response=await host.postMessage("sheet-grid-read",current);
      if(!current()) return;
      if(response.startsWith("G\n")) {
        const packet=JSON.parse(response.slice(2));
        if(packet.cut){resetPreview(specialWords[15]);return;}
        snapshot={range,grid:packet};
      } else if(response.startsWith("P\n") && response.length>2) {
        snapshot={range,plain:response.slice(2)};
      } else {resetPreview(specialWords[15]);return;}
      previewSpecial();
    } catch { if(current()) resetPreview(t[36]); }
  };
  specialForm.onchange=e=>{
    if(e.target===only) preferValues=only.checked;
    if(snapshot) previewSpecial();
  };
  $("special-cancel").onclick=()=>special.close();
  special.onclose=()=>{
    if(special.open) return;
    snapshot=null;
    resetPreview("");
    $("special-range").textContent="";
    if(needsRecalc && !busy) scheduleRecalc();
  };
  specialForm.onsubmit=e=>{
    e.preventDefault();
    const prepared=draftPaste;
    if(!prepared || !special.open || confirmPaste.disabled) return;
    if(request(prepared.extra)!==prepared.body) {previewSpecial();return;}
    special.close();
    operation("page",prepared.extra,null,prepared.reply);
  };
}
installSpecialPaste();
const splitDialog=$("split-dialog");
function installRangePreview(){
  const [title,separator,other,start,merge,trim,preview,asText,apply,replace,empty,check,invalid,oneColumn,...names]=labels(
    "文字分欄|分隔符號|自訂符號|輸出起點|合併連續分隔符號|去除首尾空白|分欄預覽|結果以文字儲存|套用|允許覆寫標示的儲存格|沒有變更|請檢查分隔符號和資料。|請輸入起始儲存格，例如 B2。|請選取單欄資料。|逗號|定位字元|分號|空格|直線|自訂",
    "区切り位置|区切り文字|その他の文字|出力先|連続する区切り文字をまとめる|前後の空白を削除|プレビュー|文字列として出力|適用|色付きのセルを上書きする|変更なし|区切り文字とデータを確認してください。|開始セルを入力してください（B2 など）。|1 列を選択してください。|コンマ|タブ|セミコロン|スペース|縦棒|その他",
    "텍스트 나누기|구분 기호|사용자 지정 기호|시작 셀|연속 구분 기호 병합|앞뒤 공백 제거|미리 보기|텍스트로 저장|적용|강조한 셀 덮어쓰기|변경 없음|구분 기호와 데이터를 확인하세요.|시작 셀을 입력하세요 (예 B2).|한 열을 선택하세요.|쉼표|탭|세미콜론|공백|세로 막대|직접 입력",
    "Text to columns|Delimiter|Custom character|Destination|Merge consecutive delimiters|Trim outer spaces|Preview|Output as text|Apply|Overwrite highlighted cells|No changes|Check the delimiter, data and range.|Enter a starting cell such as B2.|Select a single column.|Comma|Tab|Semicolon|Space|Vertical bar|Custom"
  );
  const button=$("split-text"),form=$("split-form"),sep=$("split-separator"),custom=$("split-other"),
    dest=$("split-destination"),combine=$("split-merge"),strip=$("split-trim"),overwrite=$("split-overwrite"),
    warning=$("split-warning"),confirm=$("split-apply"),message=$("split-message"),
    header=$("split-head"),rows=$("split-rows"),scroll=$("split-scroll");
  const [distinctTitle,rule,first,last,single,hasHeader,ignore,keys,all,none,required,from,to,kept,excluded,
    listPreview,valuesOnly,failed]=labels(
    "不重複清單|保留方式|每組第一筆|每組最後一筆|只出現一次的資料|首列為標題|忽略大小寫|比對欄位|全選|全不選|請至少選一個比對欄位。|來源|輸出|保留|排除|清單預覽|保留原表，公式輸出為值|請檢查比對欄與輸出位置。",
    "重複しない行の抽出|残す行|各組の先頭|各組の末尾|1 回だけの行|先頭行は見出し|大文字と小文字を区別しない|照合する列|すべて選択|すべて解除|列を選択してください。|元|出力|残す|除外|プレビュー|元の表を残し、数式は値で出力|条件と出力先を確認してください。",
    "고유 행 추출|유지할 행|첫 번째 행|마지막 행|한 번만 나타난 행|첫 행은 머리글|대소문자 무시|비교할 열|모두 선택|모두 해제|비교할 열을 선택하세요.|원본|출력|유지|제외|미리 보기|원본을 유지하고 수식은 값으로 출력|조건과 출력 위치를 확인하세요.",
    "Extract distinct rows|Keep|First of each group|Last of each group|Rows occurring once|First row is a header|Ignore case|Compare columns|Select all|Clear all|Select a comparison column.|Source|Output|Kept|Excluded|List preview|Keep source, output formulas as values|Check the criteria and output range."
  );
  const distinctButton=$("distinct-rows"),keep=$("distinct-keep"),hasTitle=$("distinct-header"),
    insensitive=$("distinct-case"),keyList=$("distinct-columns"),toggle=$("distinct-toggle");
  for(const [control,caption] of [[keep,rule],[hasTitle,hasHeader],[insensitive,ignore]])
    control.labels[0].textContent=caption;
  [first,last,single].forEach((label,i)=>keep.add(new Option(label,["first","last","single"][i])));
  $("distinct-legend").textContent=keys;
  distinctButton.textContent=distinctTitle;
  button.textContent=title;
  queueMicrotask(()=>textTools.after(button,distinctButton));
  for(const [control,caption] of [[sep,separator],[custom,other],[dest,start],[combine,merge],[strip,trim]])
    control.labels[0].textContent=caption;
  $("split-cancel").textContent=t[11];
  confirm.textContent=apply;
  [",","\t",";"," ","|",""].forEach((ch,i)=>sep.add(new Option(names[i]+(ch.trim()?"  "+ch:""),ch)));
  let source,draft,serial=0,delay,distinct=false;
  function labelColumns(){
    for(const label of keyList.children){
      const col=Number(label.firstChild.value);
      const value=hasTitle.checked && view.cells[source.row-view.row]?.[col-view.column]?.display;
      label.lastChild.textContent=label.title=columnName(col)+(value?" · "+value:"");
    }
  }
  function chooseColumns(){
    const list=document.createDocumentFragment();
    for(let c=source.column;c<=source.right;c++){
      const label=createElement("label"),check=createElement("input");
      check.type="checkbox";
      check.name="columns";
      check.value=String(c);
      check.defaultChecked=true;
      label.append(check,createElement("span"));
      list.append(label);
    }
    keyList.replaceChildren(list);
    labelColumns();
  }
  toggle.onclick=()=>{
    const select=!!keyList.querySelector(":not(:checked)[type=checkbox]");
    for(const box of keyList.querySelectorAll("input")) box.checked=select;
    previewRange();
  };
  function reset(){
    clearTimeout(delay);
    serial++;
    draft=null;
    overwrite.checked=false;
    warning.hidden=true;
    confirm.disabled=true;
    header.replaceChildren();
    rows.replaceChildren();
    $("split-caption").textContent="";
    scroll.removeAttribute("aria-busy");
    scroll.scrollTo(0,0);
    message.textContent="";
  }
  function renderPreview(block){
    const {row,column,bottom,right,changes:items,unchanged}=block;
    const area=columnName(column)+row+":"+columnName(right)+bottom;
    $("split-caption").textContent=(distinct?listPreview:preview)+" "+area;
    const stats=distinct ? kept+" "+block.kept_rows+" · "+excluded+" "+block.excluded_rows : (bottom-row+1)+" × "+(right-column+1);
    message.textContent=area+" · "+stats+(items.length?"":" · "+empty);
    const titles=header.insertRow();
    function heading(line,text,scope){
      const th=createElement("th");
      th.scope=scope;
      th.textContent=text;
      if(distinct && !line.cells.length) th.dataset.source="";
      line.append(th);
    }
    heading(titles,distinct?from+" → "+to:"#","col");
    for(let c=column;c<=right;c++) heading(titles,columnName(c),"col");
    const body=document.createDocumentFragment();
    for(let r=row;r<=bottom;r++){
      const tr=createElement("tr");
      heading(tr,distinct?block.source_rows[r-row]+" → "+r:String(r),"row");
      for(let c=column;c<=right;c++) tr.insertCell();
      body.append(tr);
    }
    let conflicts=0;
    const cleared=["清空","クリア","비우기","Clear"][languageIndex];
    for(const item of [...items,...unchanged]){
      const cell=body.children[item.row-row].cells[item.column-column+1];
      const value=item.after.replace(/^'/,"");
      cell.textContent=value;
      cell.title=value;
      if(item.before){
        const prior=createElement("del"),next=createElement("span");
        prior.textContent=item.before.replace(/^'/,"");
        next.textContent=value || cleared;
        cell.dataset.replace="";
        cell.title=prior.textContent+" → "+next.textContent;
        cell.replaceChildren(prior," → ",next);
        aria(cell,"label",cell.title);
        conflicts++;
      }
    }
    rows.replaceChildren(body);
    warning.hidden=!conflicts;
    overwrite.labels[0].textContent=replace+" ("+conflicts+")";
    confirm.disabled=!items.length || !!conflicts;
  }
  function previewRange(){
    reset();
    custom.parentElement.hidden=distinct || !!sep.value;
    const delimiter=sep.value || custom.value;
    let columns;
    if(distinct){
      columns=Array.from(keyList.querySelectorAll("input:checked"),box=>Number(box.value));
      toggle.textContent=columns.length===keyList.childElementCount?none:all;
      if(!columns.length){message.textContent=required;return;}
    }else if(Array.from(delimiter).length!==1 || delimiter==='"'){message.textContent=check;return;}
    const pos=/^([A-Z]{1,3})([1-9]\d{0,6})$/.exec(dest.value.trim().toUpperCase());
    if(!pos){message.textContent=invalid;return;}
    const column=Array.from(pos[1]).reduce((n,ch)=>n*26+ch.charCodeAt(0)-64,0),row=Number(pos[2]);
    if(row>rowLimit || column+(distinct?source.right-source.column:1)>columnLimit){message.textContent=invalid;return;}
    // 預覽僅讀取草稿。覆寫核准只適用於已核對的這次輸出，修改任何選項即重置。
    const extra={row:row-(row-1)%pageRows,column:column-(column-1)%pageColumns};
    const base={...source,destination:{row,column},trim:strip.checked,overwrite:true};
    if(distinct) extra.distinct_rows={...base,columns,header:hasTitle.checked,keep:keep.value,ignore_case:insensitive.checked};
    else extra.split_text={...base,delimiter,merge_delimiters:combine.checked};
    const problem=distinct?failed:check;
    if(!fitsRequest(extra,changes,sheetSteps)){message.textContent=t[35];return;}
    const version=serial,current=()=>splitDialog.open && serial===version;
    scroll.setAttribute("aria-busy","true");
    delay=setTimeout(async()=>{
      if(!current()) return;
      try{
        const body=request(extra);
        const raw=await host.postMessage("sheet-page\n"+body,current);
        if(!current()) return;
        const reply=JSON.parse(raw);
        if(reply.error){message.textContent=locale==="zh"?reply.error:problem;return;}
        renderPreview(distinct?reply.distinct:reply.split);
        draft={body,extra,reply};
      }catch{if(current()) message.textContent=problem;}
      finally{if(current()) scroll.removeAttribute("aria-busy");}
    },120);
  }
  distinctButton.onclick=button.onclick=event=>{
    if(!host || !view || busy || dialogOpen() || !commit()) return;
    distinct=event.currentTarget===distinctButton;
    const area=selection || sheetLocation();
    const {sheet,row,column,bottom=row,right=column}=area;
    if(anchor?.axis || (!distinct && right!==column)){status(oneColumn);return;}
    if((bottom-row+1)*(right-column+1)>2048){status(t[35]);return;}
    clearTimeout(timer);
    source={sheet,row,column,bottom};
    form.reset();
    $("split-title").textContent=distinct?distinctTitle:title;
    $("split-preview").textContent=distinct?listPreview:preview;
    $("split-hint").textContent=distinct?valuesOnly:asText;
    keep.parentElement.hidden=hasTitle.parentElement.hidden=insensitive.parentElement.hidden=$("distinct-keys").hidden=!distinct;
    sep.parentElement.hidden=combine.parentElement.hidden=distinct;
    sep.autofocus=!distinct;
    keep.autofocus=distinct;
    if(distinct){
      source.right=right;
      chooseColumns();
    }
    dest.value=right+(distinct?right-column+1:2)<=columnLimit?columnName(right+1)+row:"";
    $("split-source").textContent=rangeReference(area);
    splitDialog.showModal();
    previewRange();
  };
  form.oninput=e=>{
    if(e.target===overwrite) confirm.disabled=!draft || !overwrite.checked;
    else {
      if(e.target===hasTitle) labelColumns();
      previewRange();
    }
  };
  $("split-cancel").onclick=()=>splitDialog.close();
  splitDialog.onclose=()=>{
    if(splitDialog.open) return;
    reset();
    keyList.replaceChildren();
    source=null;
    if(needsRecalc && !busy) scheduleRecalc();
  };
  form.onsubmit=e=>{
    e.preventDefault();
    if(!draft || confirm.disabled || !splitDialog.open || (!warning.hidden && !overwrite.checked)) return;
    const {body,extra,reply}=draft;
    if(body!==request(extra)){previewRange();return;}
    splitDialog.close();
    operation("page",extra,null,reply);
  };
}
installRangePreview();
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
        const tsv=plainTSV(text);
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
  if (event.isComposing || dialogOpen()) return;
  if (event.altKey) {
    if (!event.shiftKey && event.ctrlKey!==event.metaKey &&
        (event.code==="KeyV" || event.key.toLowerCase()==="v") &&
        (event.target.matches("td") || event.target.closest(".office-ribbon"))) {
      event.preventDefault();
      specialButton.click();
    }
    return;
  }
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
  const close = !busy && !manager.open && !nameDialog.open && !dialog.open && !special.open && !splitDialog.open && await decision();
  host.postMessage(close ? "close" : "stay").catch(() => {});
});
window.addEventListener("agenticos-editor-open",async () => { await initialSheet; operation("selected"); });
enable();
const initialSheet = operation("new");

// 將選區的統計公式放進相鄰空格，先顯示草稿，保留使用者確認及復原的機會。
async function officeInsert(name,message){
  if(busy || !view || !commit()) return;
  const area=selection || sheetLocation();
  const {row,column,bottom=row,right=column}=area;
  const horizontal=bottom===row && right!==column;
  const r=horizontal?row:bottom+1, c=horizontal?right+1:column;
  if(r>rowLimit || c>columnLimit){status(message);return;}
  await moveCell(r,c,false);
  const current=sheetLocation();
  if(current.sheet!==area.sheet || current.row!==r || current.column!==c || input.readOnly || input.value){
    status(message);
    return;
  }
  input.value="="+name+"("+columnName(column)+row+":"+columnName(right)+bottom+")";
  input.dispatchEvent(new Event("input",{bubbles:true}));
  input.focus();
}
