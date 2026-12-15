"use strict";
const setText = (node,text) => { node.textContent=text; };
const listen = (node,...args) => node.addEventListener(...args);
const aria = (node,key,value) => node.setAttribute("aria-"+key,value);
const makeElement = tag => document.createElement(tag);
const $ = id => document.getElementById(id);
const translations = JSON.parse($("office-translations").content.textContent);
const locale = navigator.language.split("-")[0];
installPdf();
const editorFormat = document.body.dataset.officeFormat;
if (editorFormat === "docx") $("slides").hidden = true;
if (editorFormat === "pptx") $("word").hidden = true;
const t = translations[locale] || translations.en;
document.documentElement.lang = locale === "zh" ? "zh-TW" : locale in translations ? locale : "en";
const labels = ["title","word","slides","open","save","setup-heading","copy-install","refresh-runtime","edit-heading","prev-slide","next-slide","block-label","text-label","apply","prev-block","next-block","preview-heading","preview","prev-page","next-page","discard-heading","cancel","discard"];
labels.forEach((id,index) => { $(id).textContent = t[index]; });
["file-tab","home-tab","view-tab","office-home","cut","copy","paste","slide-label","slide-jump","update","append-paragraph","append-slide","bold","italic","underline"].forEach((id,index) => { $(id).textContent = t[31+index]; });
const host = window.webkit?.messageHandlers?.documentEditor;
const editor = $("text"), block = $("block"), modal = $("discard-modal");
const changes = new Map();
const appended = [];
let slideOrder, paragraphSort;
const sortLabels=({
  zh:["從此段起算","升冪","降冪","還原排序","請先儲存文字與格式變更，再調整段落順序。","請選取至少兩個連續的正文段落，避開表格、分節與欄位。"],
  ja:["この段落からの数","昇順","降順","元に戻す","並べ替える前に変更を保存してください。","表、セクション、フィールドを含まない本文を2段落以上選択してください。"],
  ko:["현재부터 단락 수","오름차순","내림차순","정렬 복원","정렬하기 전에 변경 내용을 저장하세요.","표, 구역, 필드를 제외한 본문 단락을 두 개 이상 선택하세요."]
})[locale] || ["Paragraphs from here","Ascending","Descending","Reset sort","Save edits before sorting.","Choose at least two body paragraphs without tables, section breaks or fields."];
const paragraphCount=$("paragraph-count");
["range","asc","desc","reset"].forEach((key,i)=>setText($("paragraph-"+key),sortLabels[i]));
function currentParagraph(){
  const id=view?.blocks[block.selectedIndex]?.id || "";
  return /^body\/[1-9]\d*$/.test(id) ? Number(id.slice(5)) : 0;
}
function paragraphControls(){
  $("paragraph-sort").hidden=view?.format!=="docx" || !view.revision;
  const unavailable=busy || !currentParagraph();
  paragraphCount.disabled=unavailable;
  $("paragraph-asc").disabled=$("paragraph-desc").disabled=unavailable || !paragraphCount.validity.valid;
  $("paragraph-reset").disabled=busy || !paragraphSort;
}
paragraphCount.oninput=paragraphControls;
function sortParagraphs(mode){
  if (busy || !view?.revision || view.format!=="docx") return;
  const reset=mode==="reset", start=currentParagraph();
  if (!reset && (!start || !paragraphCount.reportValidity())) return;
  if (!commit() || changes.size || appended.length) { status(sortLabels[4]); return; }
  const sort=reset ? null : {start,count:paragraphCount.valueAsNumber,descending:mode==="desc"};
  operation("page",{paragraph_sort:sort,preview:true,page:visiblePage?.page || 1});
}
for (const key of ["asc","desc","reset"]) $("paragraph-"+key).onclick=()=>sortParagraphs(key);
const moveSlide=document.createElement("button");
moveSlide.type="button";
moveSlide.id="move-slide";
moveSlide.textContent=({zh:"移至",ja:"移動",ko:"이동"})[locale] || "Move to";
$("move-group").innerHTML='<label for="slide-count" id="count-label"></label><input id="slide-count" type="number" min="1" value="1" required>';
const slideCount=$("slide-count");
$("count-label").textContent=({zh:"從本頁起張數",ja:"このページからの枚数",ko:"현재부터 장수"})[locale] || "Slides from here";
const reverseSlides=makeElement("button"), resetSlides=makeElement("button");
reverseSlides.type=resetSlides.type="button";
reverseSlides.id="reverse-slides";
resetSlides.id="reset-slides";
reverseSlides.textContent=({zh:"反轉順序",ja:"逆順にする",ko:"순서 뒤집기"})[locale] || "Reverse order";
resetSlides.textContent=({zh:"還原順序",ja:"元の順序に戻す",ko:"순서 복원"})[locale] || "Reset order";
const titleSortButtons=["asc","desc"].map((direction,index)=>{
  const button=makeElement("button");
  button.id="slide-title-"+direction;
  button.type="button";
  button.textContent=(({zh:"標題",ja:"タイトル",ko:"제목"})[locale] || "Title")+(index?" ↓":" ↑");
  button.title=button.ariaLabel=({zh:["依標題升冪排列","依標題降冪排列"],ja:["タイトルの昇順","タイトルの降順"],ko:["제목 오름차순","제목 내림차순"]}[locale] || ["Sort by title ascending","Sort by title descending"])[index];
  button.onclick=()=>reorderSlides(direction);
  return button;
});
$("move-group").append(moveSlide,reverseSlides,...titleSortButtons,resetSlides);
function reorderSlides(mode) {
  if (busy || !view) return;
  const moving=mode==="move", reset=mode==="reset";
  const part=moving ? $("slide-target").valueAsNumber : view.part;
  if (moving && (!$("slide-go").reportValidity() || part===view.part)) return;
  if (!reset && !slideCount.reportValidity()) return;
  const count=slideCount.valueAsNumber;
  if (moving && part+count-1>view.parts) {
    status((({zh:"目的頁上限",ja:"移動先の上限",ko:"최대 대상 페이지"})[locale] || "Last valid destination")+" "+(view.parts-count+1));
    return;
  }
  if (!view.revision || changes.size || appended.length || editor.value!==baseline) {
    status(({zh:"請先儲存文字和新增的投影片，再調整順序",ja:"並べ替え前に編集と追加を保存してください",ko:"정렬 전에 편집 내용과 새 슬라이드를 저장하세요"})[locale] || "Save edits and new slides before reordering.");
    return;
  }
  if (mode==="asc" || mode==="desc") {
    operation("page",{slide_sort:{start:part,count,descending:mode==="desc"},part,page:part,offset:0,preview:true});
    return;
  }
  const order=!reset && slideOrder ? slideOrder.slice() : Array.from({length:view.parts},(_,i)=>i+1);
  if (!reset) {
    const group=order.splice(view.part-1,count);
    order.splice(part-1,0,...(moving ? group : group.reverse()));
  }
  operation("page",{slide_order:order,part,page:part,offset:0,preview:true});
}
moveSlide.onclick=()=>reorderSlides("move");
reverseSlides.onclick=()=>reorderSlides("reverse");
resetSlides.onclick=()=>reorderSlides("reset");
function orderControls() {
  slideCount.disabled=moveSlide.disabled=busy || !view || view.parts<2;
  reverseSlides.disabled=slideCount.disabled || !slideCount.validity.valid || !(slideCount.valueAsNumber>=2);
  for(const button of titleSortButtons) button.disabled=reverseSlides.disabled || slideCount.valueAsNumber>10000;
  resetSlides.disabled=busy || !slideOrder;
}
slideCount.oninput=orderControls;
const utf8 = new TextEncoder();
const editHistory = new OfficeEditHistory();
let view = null, visiblePage = null, baseline = "", busy = false, available = {};
let lastSelection = 0;
let undoneDraft = null;
setText($("strike"),({zh:"刪除線",ja:"取り消し線",ko:"취소선"})[locale] || "Strikethrough");
const positions=["normal","superscript","subscript"];
const effects = {bold:1,italic:2,underline:4,strike:8,superscript:16,subscript:32};
const positionLabels=({zh:["上標","下標"],ja:["上付き文字","下付き文字"],ko:["위 첨자","아래 첨자"]})[locale] || ["Superscript","Subscript"];
positionLabels.forEach((label,i)=>$(positions[i+1]).textContent=label);
const styledText = $("styled-text");
aria(styledText,"label",t[46]);
let draft, typing, inputRange;
const layoutVersions = new Map();

// 將使用者目前所在的 UTF-16 選區轉成 Office 編輯協定的 Unicode 碼點。
function range() {
  const start = Array.from(editor.value.slice(0,editor.selectionStart)).length;
  return [start,start+Array.from(editor.value.slice(editor.selectionStart,editor.selectionEnd)).length];
}
// 低 22 位存字元效果與字級，接著 25 位存 RGB 加一，最高五位存螢光筆色票。用整數運算保留黑色與繼承的差異。
const colorUnit=2**22, highlightUnit=2**47;
const highlights=["FFFF00","00FF00","00FFFF","FF00FF","0000FF","FF0000","000080","008080",
  "008000","800080","800000","808000","808080","C0C0C0","000000","FFFFFF"];
const highlightOf=value=>Math.floor(value/highlightUnit);
const highlightHex=value=>highlightOf(value) ? "#"+highlights[highlightOf(value)-1] : "";
const colorCode=rgb=>rgb ? parseInt(rgb.slice(1),16)+1 : 0;
const colorOf=value=>Math.floor((value%highlightUnit)/colorUnit);
const colorHex=value=>colorOf(value) ? "#"+(colorOf(value)-1).toString(16).padStart(6,"0").toUpperCase() : "";
const sizeOf=value=>(value%colorUnit)>>>6;
function styleBits(style) { return (highlights.indexOf(style?.highlight?.slice(1))+1)*highlightUnit + colorCode(style?.fontColor)*colorUnit + ((Math.round((style?.fontSize || 0)*100)<<6) | (style?.bold ? 1 : 0) | (style?.italic ? 2 : 0) | (style?.underline ? 4 : 0) | (style?.strike ? 8 : 0) | (style?.baseline==="superscript" ? 16 : style?.baseline==="subscript" ? 32 : 0)); }
function formatMap(marks, length) {
  const map = new Float64Array(length);
  for (const mark of marks || []) {
    map.fill(styleBits(mark),mark.start,mark.end);
  }
  return map;
}
// 逐字格式只在計算時展開，草稿、歷程與訊息皆記錄為連續區段。
function formatRanges(map, base) {
  const spans = [];
  for (let i=0; i<map.length;) {
    const value=map[i], previous=base?.[i] ?? 0;
    const changed=(value ^ previous)&(colorUnit-1);
    const highlight=highlightOf(value)!==highlightOf(previous);
    const recolor=colorOf(value)!==colorOf(previous);
    let j=i+1;
    while (j<map.length && map[j]===value && (!base || base[i]===base[j])) j++;
    if (changed || recolor || highlight) {
      const span = {start:i,end:j};
      if (highlight) span.highlight=highlightHex(value) || "inherit";
      if (recolor) span.fontColor=colorHex(value) || "inherit";
      for (const [name,bit] of Object.entries(effects)) if (bit<16 && (changed & bit)) span[name] = !!(value & bit);
      if (changed & 48) span.baseline=positions[(value >> 4)&3];
      if (changed >>> 6) span.fontSize=sizeOf(value)/100;
      spans.push(span);
    }
    i=j;
  }
  return spans;
}
function textChange(before, after, selection) {
  const old = [...before], next = [...after];
  const common = Math.min(old.length,next.length);
  let prefix=0, suffix=0;
  // 相鄰相同字元可能有不同樣式，以實際輸入位置消除字串差分的歧義。
  const limit = selection ? Math.min(selection[0],common) : common;
  while (prefix<limit && old[prefix]===next[prefix]) prefix++;
  const remaining = selection ? Math.min(common-prefix,old.length-selection[1]) : common-prefix;
  while (suffix<remaining && old[old.length-1-suffix]===next[next.length-1-suffix]) suffix++;
  return {prefix,last:old.length-suffix,added:next.length-prefix-suffix,length:next.length};
}
function moveFormat(map, change, insertion) {
  const {prefix,last,added,length} = change;
  const next = new Float64Array(length);
  next.set(map.subarray(0,prefix));
  next.fill(insertion ?? map[Math.min(prefix,map.length-1)] ?? 0,prefix,prefix+added);
  next.set(map.subarray(last),prefix+added);
  return next;
}
function sourceFormat(before, after, marks, savedRuns, runs, caret) {
  if (!before.length) return new Float64Array([...after].length).fill(caret);
  const map = formatMap(marks,[...before].length);
  if (!runs || !savedRuns || runs.length!==savedRuns.length) return moveFormat(map,textChange(before,after));
  const old = [...before], text = [...after], next = new Float64Array(text.length);
  let start=0, offset=0;
  for (let i=0;i<runs.length;i++) {
    const oldEnd = start+savedRuns[i], newEnd = offset+runs[i];
    const edit = textChange(old.slice(start,oldEnd).join(""),text.slice(offset,newEnd).join(""));
    next.set(moveFormat(map.subarray(start,oldEnd),edit),offset);
    start=oldEnd; offset=newEnd;
  }
  return next;
}
function resetDraft(item) {
  draft = {text:item?.text || "",marks:item?.marks || [],runs:item?.runLengths,caret:styleBits(item?.caretStyle)};
  typing = inputRange = null;
  renderFormat();
}
function syncDraft() {
  if (draft.text===editor.value) return;
  if (editor.value.length>8192) { styledText.hidden=true; return; }
  const edit = textChange(draft.text,editor.value,inputRange);
  const old = formatMap(draft.marks,[...draft.text].length);
  const insertion = typing && typing.at===edit.prefix ? typing.value : undefined;
  const marks = formatRanges(moveFormat(old,edit,insertion ?? (!old.length ? draft.caret : undefined)));
  const runs = editedRunLengths(edit,draft.runs);
  typing = insertion===undefined ? null : {at:edit.prefix+edit.added,value:insertion};
  inputRange = null;
  draft = {text:editor.value,marks,runs,caret:old[0] ?? draft.caret};
  renderFormat();
}
function renderFormat() {
  styledText.hidden = !draft.marks.length;
  const fragment = document.createDocumentFragment();
  if (!styledText.hidden) {
    const letters = [...draft.text];
    let previous=0;
    for (const mark of draft.marks) {
      if (previous<mark.start) fragment.append(letters.slice(previous,mark.start).join(""));
      const node = makeElement("span");
      if (mark.bold) node.style.fontWeight="bold";
      if (mark.italic) node.style.fontStyle="italic";
      node.style.textDecoration=[mark.underline && "underline",mark.strike && "line-through"].filter(Boolean).join(" ");
      if (mark.baseline && mark.baseline!=="normal") {
        node.style.verticalAlign=mark.baseline==="superscript" ? "super" : "sub";
        node.style.fontSize="75%";
      }
      if (mark.highlight) {
        node.style.backgroundColor=mark.highlight;
        if (!mark.fontColor) node.style.color="#000";
      }
      if (mark.fontColor) node.style.color=mark.fontColor;
      if (mark.fontSize) node.style.fontSize=(mark.fontSize*(mark.baseline && mark.baseline!=="normal" ? 0.75 : 1))+"pt";
      setText(node,letters.slice(mark.start,mark.end).join(""));
      fragment.append(node);
      previous=mark.end;
    }
    if (previous<letters.length) fragment.append(letters.slice(previous).join(""));
  }
  styledText.replaceChildren(fragment);
}
const alignments=["left","center","right","justify"];
const alignNames=({
  zh:["靠左對齊","置中","靠右對齊","左右對齊"],
  ja:["左揃え","中央揃え","右揃え","両端揃え"],
  ko:["왼쪽 맞춤","가운데 맞춤","오른쪽 맞춤","양쪽 맞춤"]
})[locale] || ["Align Left","Center","Align Right","Justify"];
function formatAction(id,label,path) {
  const button=makeElement("button");
  button.id=button.dataset.aosIcon=id;
  setText(button,label);
  const svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="none" stroke="black" stroke-width="2" stroke-linejoin="round" d="'+path+'"/></svg>';
  button.style.setProperty("--aos-icon",'url("data:image/svg+xml,'+encodeURIComponent(svg)+'")');
  button.onmousedown=event=>event.preventDefault();
  $("cut").before(button);
  return button;
}
const sizeLabels=({
  zh:["字級（點）","繼承","混合","還原字級"],
  ja:["フォントサイズ（ポイント）","継承","混在","サイズをリセット"],
  ko:["글꼴 크기(pt)","상속","혼합","글꼴 크기 초기화"]
})[locale] || ["Font size (pt)","Inherit","Mixed","Reset font size"];
const fontSize=makeElement("input"), sizes=makeElement("datalist");
fontSize.id="font-size";
fontSize.type="number";
fontSize.min="1";
fontSize.max="400";
fontSize.title=sizeLabels[0];
aria(fontSize,"label",sizeLabels[0]);
fontSize.style.cssText="width:7.2em;max-width:100%;font:inherit;color:inherit;background:var(--surface);border:1px solid var(--line);border-radius:6px;padding:4px";
sizes.id="font-sizes";
for (const pt of [8,9,10,10.5,11,12,14,16,18,20,22,24,26,28,32,36,40,44,48,54,60,66,72,80,96]) {
  sizes.append(new Option(String(pt),String(pt)));
}
fontSize.setAttribute("list",sizes.id);
const resetSize=formatAction("reset-font-size",sizeLabels[3],"M3 18l5-14h2l5 14M5 13h8M18 10l-3 3 3 3M15 13h4a4 4 0 0 1 0 8h-6");
$("bold").before(fontSize,sizes,resetSize);
function showSize(selected,start,end) {
  fontSize.disabled=busy || !selected?.editable;
  fontSize.step=view?.format==="pptx" ? "0.01" : "0.5";
  let size=0;
  if (draft && selected?.editable) {
    if (start===end) {
      const pos=Math.min(start,[...draft.text].length-1);
      const mark=draft.marks.find(m=>m.start<=pos && pos<m.end);
      size=sizeOf(typing?.value ?? (draft.text ? styleBits(mark) : draft.caret));
    } else {
      let count=0;
      for (const m of draft.marks) {
        if (!m.fontSize || m.start>=end || m.end<=start) continue;
        const next=Math.round(m.fontSize*100);
        if (size && size!==next) {size=-1;break;}
        size=next;
        count+=Math.min(end,m.end)-Math.max(start,m.start);
      }
      if (count && count<end-start) size=-1;
    }
  }
  resetSize.disabled=fontSize.disabled || !size;
  if (document.activeElement!==fontSize) {
    fontSize.value=size>0 ? String(size/100) : "";
    fontSize.placeholder=size<0 ? sizeLabels[2] : sizeLabels[1];
  }
}
function applySize(units) {
  if (brush) setBrush(null);
  toggleFormat(fontSize.id,units);
}
resetSize.onclick=()=>applySize(0);
fontSize.onchange=()=>{
  if (fontSize.value && fontSize.reportValidity()) applySize(Math.round(fontSize.valueAsNumber*100));
  else formatButtons();
};
fontSize.onkeydown=event=>{
  if (event.isComposing) return;
  if (event.key==="Enter" || event.key==="Escape") {
    event.preventDefault();
    event.stopPropagation();
    if (event.key==="Enter" && fontSize.value && !fontSize.reportValidity()) return;
    // 交由 change 在失焦時送出一次，取消時只重繪目前的字級。
    if (event.key==="Escape") fontSize.value="";
    editor.focus();
    formatButtons();
  }
};
// 色盤的固定結構和樣式放在編輯器腳本，避免超過桌面 HTML 訊息上限。
const colorStyle=makeElement("style");
colorStyle.textContent=`#font-color,#highlight{position:relative}
#font-color::after,#highlight::after{content:"";position:absolute;bottom:3px;left:21%;width:58%;height:4px;background:var(--sample);border-radius:1px;outline:1px solid var(--line)}
#color-grid{display:grid;grid-template-columns:repeat(6,minmax(0,1fr));gap:7px;margin:12px 0}
#color-grid button{min-height:30px;min-width:0;padding:0;border-radius:5px}
#color-grid button[aria-pressed=true]{outline:2px solid var(--accent);outline-offset:2px}
#color-value{width:100%;margin:5px 0 12px;padding:7px;border:1px solid var(--line);background:var(--bg);color:inherit;border-radius:6px;font:inherit}
#color-dialog{width:min(312px,92vw)}
`;
document.head.append(colorStyle);
document.body.insertAdjacentHTML("beforeend",`<dialog id="color-dialog" aria-labelledby="color-heading">
<form id="color-form">
<h2 id="color-heading"></h2><output id="color-status"></output>
<div id="color-grid"></div>
<label id="color-label" for="color-value"></label>
<input id="color-value" required pattern="#[0-9a-fA-F]{6}" maxlength="7" autocomplete="off" spellcheck="false">
<div class="actions"><button type="button" id="color-inherit"></button><button type="button" id="color-cancel"></button><button class="primary" id="color-apply"></button></div>
</form></dialog>
`);
const colorLabels=({
  zh:["文字顏色","自訂色碼","沿用樣式","混合顏色"],
  ja:["文字の色","カラーコード","スタイルを継承","複数の色"],
  ko:["글꼴 색","색상 코드","스타일 상속","혼합 색상"]
})[locale] || ["Font Color","Custom color","Inherit","Mixed colors"];
const colorButton=formatAction("font-color",colorLabels[0],"M5 17L11 3h2l6 14M7 12h10");
const highlightLabel=({zh:"螢光筆",ja:"蛍光ペン",ko:"텍스트 강조 색"})[locale] || "Text Highlight Color";
const marker=formatAction("highlight",highlightLabel,"M4 16l3-5 9-9 6 6-9 9-5 1zM7 11l6 6M4 16l-2 3h6");
$("underline").after(marker,colorButton);
aria(marker,"haspopup","dialog");
const colorDialog=$("color-dialog"), colorInput=$("color-value");
aria(colorButton,"haspopup","dialog");
setText($("color-heading"),colorLabels[0]);
setText($("color-label"),colorLabels[1]);
setText($("color-inherit"),colorLabels[2]);
setText($("color-apply"),$("apply").textContent);
setText($("color-cancel"),$("cancel").textContent);
let colorTarget;
function closeColor() {
  const target=colorTarget;
  colorTarget=null;
  colorDialog.close();
  if (!target || target.block!==view?.blocks[block.selectedIndex] || target.text!==editor.value) return false;
  restoreSelection(target.selection);
  typing=target.typing;
  formatButtons();
  return true;
}
function paintColor(rgb) {
  const marking=colorTarget?.marking;
  if (!closeColor()) return;
  if (brush) setBrush(null);
  if (marking) toggleFormat(marker.id,highlights.indexOf(rgb?.slice(1))+1);
  else toggleFormat(colorButton.id,colorCode(rgb));
}
const fontColors=[
  "000000","444444","777777","AAAAAA","D9D9D9","FFFFFF",
  "7F1D1D","92400E","166534","155E75","1E3A8A","581C87",
  "DC2626","EA580C","16A34A","0891B2","2563EB","9333EA",
  "FF8080","FFD966","86EFAC","67E8F9","93C5FD","D8B4FE"
];
function swatchFor(hex) {
  const swatch=makeElement("button"), rgb="#"+hex;
  swatch.type="button";
  swatch.title=rgb;
  aria(swatch,"label",rgb);
  swatch.style.background=rgb;
  swatch.onclick=()=>paintColor(rgb);
  return swatch;
}
colorButton.onclick=marker.onclick=event=>{
  const button=event.currentTarget, marking=button===marker;
  setText($("color-heading"),marking ? highlightLabel : colorLabels[0]);
  $("color-grid").style.gridTemplateColumns="repeat("+(marking?4:6)+",minmax(0,1fr))";
  $("color-grid").replaceChildren(...(marking ? highlights : fontColors).map(swatchFor));
  colorInput.disabled=colorInput.hidden=$("color-label").hidden=$("color-apply").hidden=marking;
  colorTarget={marking,block:view.blocks[block.selectedIndex],text:editor.value,typing,
    selection:editorSelection()};
  const rgb=button.dataset.color;
  colorInput.value=rgb || "";
  colorInput.placeholder=rgb || "#RRGGBB";
  setText($("color-status"),rgb || (button.dataset.mixed==="true" ? colorLabels[3] : colorLabels[2]));
  for (const swatch of $("color-grid").children) aria(swatch,"pressed",swatch.title===rgb);
  colorDialog.showModal();
  // 焦點跟隨目前的色票，避免首格和目前顏色同時出現焦點框。
  ($("color-grid").querySelector('[aria-pressed="true"]') || (marking ? $("color-grid").firstChild : colorInput)).focus();
};
$("color-form").onsubmit=event=>{
  event.preventDefault();
  paintColor(colorInput.value.toUpperCase());
};
$("color-cancel").onclick=closeColor;
colorDialog.oncancel=event=>{event.preventDefault();closeColor();};
$("color-inherit").onclick=()=>paintColor(null);
function showColor(selected,start,end,length,button,field,hex) {
  button.disabled=busy || !selected?.editable;
  let rgb="",mixed=false;
  if (draft && selected?.editable) {
    if (start===end) {
      const pos=Math.min(start,length-1);
      const mark=draft.marks.find(m=>m.start<=pos && pos<m.end);
      rgb=hex(typing?.value ?? (draft.text ? styleBits(mark) : draft.caret));
    } else {
      let count=0;
      for (const mark of draft.marks) {
        if (!mark[field] || mark.end<=start || mark.start>=end) continue;
        if (rgb && rgb!==mark[field]) {mixed=true;break;}
        rgb=mark[field];
        count+=Math.min(end,mark.end)-Math.max(start,mark.start);
      }
      mixed ||= count>0 && count<end-start;
    }
  }
  button.dataset.color=mixed ? "" : rgb;
  button.dataset.mixed=String(mixed);
  button.style.setProperty("--sample",mixed ? "linear-gradient(90deg,#dc2626,#16a34a,#2563eb)" : rgb || "currentColor");
}
const brushLabels=({
  zh:["格式刷","拖選文字或選取後按 Enter，Esc 取消","連續套用"],
  ja:["書式のコピー","ドラッグまたは選択後に Enter、Esc で解除","連続適用"],
  ko:["서식 복사","드래그하거나 선택 후 Enter, Esc로 취소","연속 적용"]
})[locale] || ["Format Painter","Drag over text or select and press Enter. Esc cancels.","Repeat"];
const painter=formatAction("format-painter",brushLabels[0],
  "M3 3h15v7H3zM18 6h3v7h-9v3M10 16h4v6h-4z");
const brushHint=makeElement("small");
brushHint.setAttribute("role","status");
$("text-label").after(brushHint);
let brush=null;
function setBrush(next) {
  brush=next;
  painter.disabled=busy || (!brush && !view?.blocks[block.selectedIndex]?.editable);
  aria(painter,"pressed",!!brush);
  brushHint.hidden=!brush;
  setText(brushHint,brush ? (brush.repeat ? brushLabels[2]+" · " : "")+brushLabels[1] : "");
  editor.style.cursor=brush ? "crosshair" : "";
}
setBrush(null);
painter.onclick=event=>{
  if (busy || modal.open) return;
  if (brush) {
    setBrush(event.detail===2 ? {...brush,repeat:true} : null);
    return;
  }
  const selection=editorSelection();
  const [start,end]=range();
  if (!commit()) return;
  restoreSelection(selection);
  const map=formatMap(draft.marks,[...draft.text].length);
  const value=(start===end ? typing?.value : undefined) ?? map[Math.min(start,map.length-1)] ?? draft.caret;
  setBrush({value,repeat:event.shiftKey});
};
function paintSelection() {
  if (!brush || busy || modal.open || editor.readOnly || editor.selectionStart===editor.selectionEnd) return;
  if (toggleFormat(painter.id) && !brush.repeat) setBrush(null);
}
listen(editor,"mouseup",event=>{ if (event.button===0) paintSelection(); });
listen(document,"keydown",event=>{
  if (!brush || event.isComposing || document.querySelector("dialog[open]")) return;
  if (event.key==="Escape") {
    event.preventDefault();
    setBrush(null);
  } else if (event.target===editor && event.key==="Enter" && !event.shiftKey && !event.altKey && !event.ctrlKey && !event.metaKey) {
    event.preventDefault();
    paintSelection();
  }
});
const clearEffects=formatAction("clear-effects",({
  zh:"清除文字效果",ja:"文字効果を解除",ko:"텍스트 효과 지우기"
})[locale] || "Clear Text Effects","M2 17L8 3h2l4 9M5 11h8M9 17l8-8 5 5-7 7h-2zM13 13l5 5M14 21h8");
const changeCase=formatAction("change-case",({
  zh:"切換大小寫",ja:"大文字と小文字を切り替え",ko:"대소문자 전환"
})[locale] || "Change Case","M1 19L7 4l6 15M3 14h8M22 10v9M22 14a4 4 0 1 0 0 1");
aria(changeCase,"keyshortcuts","Shift+F3");
listen(editor,"keydown",event=>{
  if (event.key==="F3" && event.shiftKey && !event.ctrlKey && !event.metaKey && !event.altKey && !event.isComposing) {
    event.preventDefault();
    changeCase.click();
  }
});
changeCase.onclick=()=>{
  const [start,end]=range();
  const selection=editorSelection(), a=selection[0];
  if (start===end || !commit()) return;
  restoreSelection(selection);
  const chars=[...draft.text], source=chars.slice(start,end).join("");
  const convert=source.toUpperCase()===source ? "toLowerCase" : "toUpperCase";
  const result=source[convert]();
  if (source===result) return;
  const text=chars.slice(0,start).join("")+result+chars.slice(end).join("");
  if (!validBlockText(text)) return status(t[28]);
  // 依原字元分配展開後的樣式與文字區段，整段轉換保留希臘文詞尾規則。
  const map=Array.from(formatMap(draft.marks,chars.length)), runs=draft.runs?.slice();
  let run=0, limit=runs?.[0];
  for (let i=start;i<end;i++) {
    while (i>=limit) limit+=runs[++run];
    const count=[...chars[i][convert]()].length;
    if (count>1) {
      map[i]=Array(count).fill(map[i]);
      if (runs) runs[run]+=count-1;
    }
  }
  if (!recordEdit(block.selectedIndex,text,runs,formatRanges(map.flat()),selection)) return status(t[26]);
  restoreSelection([a,a+result.length,selection[2]]);
};
const resetName=({zh:"沿用樣式對齊",ja:"スタイルの配置に戻す",ko:"스타일 맞춤 복원"})[locale] || "Restore Style Alignment";
const alignButtons=[...alignments,"inherit"].map((mode,i)=>{
  const x=[3,6,9,3][i], width=i===3?18:12;
  const button=formatAction("align-"+mode,alignNames[i] ?? resetName,mode==="inherit" ?
    "M3 4h18M3 9h12M3 14h5M3 19h5M15 11l-4 4 4 4M11 15h7a3 3 0 0 1 0 6h-2" :
    "M3 5h18M"+x+" 10h"+width+"M3 15h18M"+x+" 20h"+width);
  const key="LERJ"[i];
  if (key) aria(button,"keyshortcuts","Control+"+key+" Meta+"+key);
  button.onclick=()=>{
    const selection=editorSelection();
    if (busy || !commit()) return;
    const index=block.selectedIndex, item=view.blocks[index];
    if (item.alignment!==mode && !recordEdit(index,item.text,item.runLengths,item.marks||[],selection,mode)) status(t[26]);
    restoreSelection(selection);
  };
  return button;
});
const spacingKeys=["lineSpacing","spaceBefore","spaceAfter","indentLeft","indentRight"];
const spacingLabels=({
  zh:["行距","段前","段後","左縮排","右縮排","自訂"],ja:["行間","段落前","段落後","左インデント","右インデント","カスタム"],
  ko:["줄 간격","단락 앞","단락 뒤","왼쪽 들여쓰기","오른쪽 들여쓰기","사용자 지정"]
})[locale]||["Line spacing","Before","After","Left indent","Right indent","Custom"];
const spacingOf=item=>Object.fromEntries(spacingKeys.map(key=>[key,item?.[key]??"inherit"]));
const spacingControls=spacingKeys.map((key,index)=>{
  const select=makeElement("select"),label=spacingLabels[index];
  select.id=["line-spacing","space-before","space-after","indent-left","indent-right"][index];
  select.title=label;
  aria(select,"label",label);
  select.style.cssText=fontSize.style.cssText;
  select.style.width="auto";
  const values=index ? [0,3,6,9,12,18,24,36,48,60,72] : [1,1.15,1.5,2];
  for(const value of ["inherit",...values,"unsupported"]){
    const text=value==="inherit"?sizeLabels[1]:value==="unsupported"?spacingLabels[spacingKeys.length]:value+(index?" pt":"×");
    const option=new Option(label+" · "+text,value);
    option.disabled=value==="unsupported";
    select.add(option);
  }
  $("cut").before(select);
  select.onchange=()=>{
    const selection=editorSelection(),value=select.value;
    if(busy || !commit()){formatButtons();return;}
    const i=block.selectedIndex,item=view.blocks[i];
    if(value!==item[key] && !recordEdit(i,item.text,item.runLengths,item.marks||[],selection,undefined,{...spacingOf(item),[key]:value})){
      status(t[26]);formatButtons();
    }
    restoreSelection(selection);
  };
  return select;
});
function formatButtons() {
  const selected = view?.blocks[block.selectedIndex];
  spacingControls.forEach((select,i)=>{
    const value=selected?.[spacingKeys[i]]??"inherit";
    select.value=value;
    if(!select.value && i && /^([0-9]|[1-6][0-9]|7[0-2])$/.test(value)){
      select.add(new Option(select.title+" · "+value+" pt",value));
      select.value=value;
    }
    select.disabled=busy || !selected?.editable || select.value==="unsupported";
  });
  for(const side of ["Left","Right"]){
    const points=Number(selected?.["indent"+side]);
    for(const box of [editor,styledText])
      box.style["padding"+side]=points ? "calc(min("+points+"pt, 35%) + "+(box===editor?"9px":".7em")+")":"";
  }
  const line=spacingControls[0].value;
  editor.style.lineHeight=styledText.style.lineHeight=Number(line)?line:"";
  const align=selected?.alignment;
  const physical=align==="start" || align==="end" ?
    ((align==="start")===(getComputedStyle(editor).direction==="ltr")?"left":"right") : align;
  editor.style.textAlign=styledText.style.textAlign=alignments.includes(physical)?align:"";
  alignButtons.forEach((button,i)=>{
    button.disabled=busy || !selected?.editable || align==="unsupported";
    if (i===alignments.length) button.disabled ||= !align || align==="inherit";
    else aria(button,"pressed",physical===alignments[i]);
  });
  const [start,end] = selected && editor.value.length<=8192 ? range() : [0,0];
  if (typing && (start!==end || typing.at!==start)) typing=null;
  const textLength = draft && (start===end) ? [...draft.text].length : 0;
  changeCase.disabled=busy || !selected?.editable || start===end;
  painter.disabled=busy || (!brush && !selected?.editable);
  showSize(selected,start,end);
  showColor(selected,start,end,textLength,colorButton,"fontColor",colorHex);
  showColor(selected,start,end,textLength,marker,"highlight",highlightHex);
  clearEffects.disabled=true;
  for (const [name,bit] of Object.entries(effects)) {
    const button = $(name);
    button.disabled = busy || !selected?.editable;
    let state=false;
    if (draft && !button.disabled) {
      if (start===end) {
        const pos=start===textLength ? Math.max(0,start-1) : start;
        const mark = draft.marks.find(mark=>mark.start<=pos && pos<mark.end);
        state = !!((typing?.value ?? (draft.text ? styleBits(mark) : draft.caret)) & bit);
      } else {
        let count=0;
        for (const mark of draft.marks) {
          if (styleBits(mark)&bit) count+=Math.max(0,Math.min(end,mark.end)-Math.max(start,mark.start));
        }
        state = count===end-start ? true : count>0 ? "mixed" : false;
      }
    }
    if (state) clearEffects.disabled=false;
    aria(button,"pressed",state);
  }
}

function status(text) { $("state").textContent = text; }
function dirty() { return !!paragraphSort || !!slideOrder || appended.length > 0 || changes.size > 0 || editor.value !== baseline; }
// 成功寫入的段落或投影片成為歷程分界；後續文字仍可復原。
function canUndo() {
  const entry = editHistory.peekUndo;
  return !!entry && (!entry.from || appended.at(-1) === entry);
}
function title() {
  setText($("title"),(view ? view.name || t[23] : t[0]) + (dirty() ? " •" : ""));
}
function historyButtons() {
  const draft = editor.value !== baseline;
  $("quick-save").disabled = busy || !view;
  $("undo").disabled = busy || !view || (!draft && !canUndo());
  $("redo").disabled = busy || !view || draft || (undoneDraft === null && !editHistory.canRedo);
}
function showInputState() {
  if (visiblePage && editor.value !== baseline) showPreview(null);
  syncDraft();
  formatButtons();
  editor.setCustomValidity("");
  editor.removeAttribute("aria-invalid");
  title();
  historyButtons();
  status(dirty() ? t[27] : "");
}
const countButton=makeElement("button");
const countLabels=({zh:["字數統計","字詞","字元","不含空白","段落","本頁字詞"],
  ja:["文字カウント","単語","文字","空白を除く","段落","スライドの単語"],
  ko:["단어 수","단어","문자","공백 제외","단락","슬라이드 단어"]})[locale] ||
  ["Word count","Words","Characters","Without spaces","Paragraphs","Slide words"];
setText(countButton,countLabels[0]);
countButton.onclick=()=>operation("page",{statistics:true});
$("state").before(countButton);
const previewAction = makeElement("button");
previewAction.className = "primary";
setText(previewAction,t[17]);
previewAction.style.cssText = "display:block;margin:2em auto";
previewAction.onclick = () => $("preview").click();
$("preview-panel").append(previewAction);
// 放映使用獨立頁碼，不切換編輯中的投影片或重設復原紀錄。
const showLabels = ({
  zh:["從頭放映","從目前頁放映","黑屏","結束放映","放映時間"],
  ja:["最初から再生","現在のスライドから","暗転","終了","経過時間"],
  ko:["처음부터","현재 슬라이드부터","검은 화면","종료","경과 시간"]
})[locale] || ["From beginning","From current slide","Black screen","End show","Elapsed time"];
const showButtons=showLabels.slice(0,2).map((text,i)=>{
  const button=makeElement("button");
  button.id=i?"show-current":"show-start";
  setText(button,text);
  const shortcut=i?"Shift+F5":"F5";
  button.title=text+" ("+shortcut+")";
  aria(button,"keyshortcuts",shortcut);
  button.onclick=()=>startShow(i ? view.part : 1);
  $("view-tools").append(button);
  return button;
});
const spanInput=makeElement("input"),playSpan=makeElement("button");
spanInput.id="show-range";
spanInput.placeholder="2-5";
spanInput.style.width="6em";
setText(playSpan,({zh:"範圍放映",ja:"範囲再生",ko:"구간 재생"})[locale]||"Play range");
aria(spanInput,"label",playSpan.textContent);
playSpan.onclick=()=>playRange(spanInput.value);
function playRange(value){
  const match=/^([1-9]\d*)\s*-\s*([1-9]\d*)$/.exec(value.trim());
  if(match && +match[1]<=+match[2] && +match[2]<=view.parts) startShow(+match[1],+match[1],+match[2]);
  else { status(playSpan.textContent+" 1-"+view.parts);spanInput.select(); }
};
spanInput.onkeydown=e=>{if(e.key==="Enter")playSpan.click()};
$("view-tools").append(spanInput,playSpan);
showButtons.push(spanInput,playSpan);
listen(window,"agenticos-slide",({detail:a})=>{
  if(typeof a==="string" && a.includes("-") && !playSpan.disabled && view?.format==="pptx") playRange(a);
  if(a==="start" || a==="current") showButtons[Number(a==="current")].click();
});
async function startShow(first,low=1,high=view.parts) {
  if (!host || busy || view?.format!=="pptx" || document.querySelector("dialog[open]") || !commit()) return;
  const stage=makeElement("dialog");
  stage.id="slide-show";
  aria(stage,"label",showLabels[0]);
  stage.style.cssText="width:100vw;height:100vh;max-width:none;max-height:none;padding:0;margin:0;border:0;border-radius:0;background:#000;color:#fff;overflow:hidden";
  const screen=makeElement("img"), bar=makeElement("div");
  stage.append(screen,bar);
  screen.style.cssText="width:100%;height:100%;max-height:none;object-fit:contain;cursor:pointer";
  screen.alt="";
  bar.style.cssText="position:absolute;bottom:8px;left:50%;transform:translateX(-50%);max-width:98%;display:flex;align-items:center;justify-content:center;gap:6px;flex-wrap:wrap;background:#192334ec;border-radius:12px;padding:6px 10px;font-variant-numeric:tabular-nums;white-space:nowrap";
  const control=(label,symbol,action)=>{
    const button=makeElement("button");
    button.style.color="var(--ink)";
    button.title=label;
    aria(button,"label",label);
    setText(button,symbol);
    button.onclick=event=>{
      action();
      if (stage.open && event.detail) stage.focus();
    };
    bar.append(button);
    return button;
  };
  let current=first, total=view.parts, loaded=0, blank=false, hide, clock;
  const previous=control($("prev-slide").textContent,"‹",()=>go(current-1));
  const counter=makeElement("output");
  counter.style.color="inherit";
  const jump=makeElement("input");
  jump.type="number";
  jump.min=low;
  jump.required=jump.hidden=true;
  jump.style.cssText="width:5em;color:var(--ink)";
  aria(jump,"label",counter.title=$("slide-jump").textContent);
  counter.style.cursor="pointer";
  bar.append(counter,jump);
  function editPage(value) {
    counter.hidden=true;
    jump.hidden=false;
    jump.max=high;
    jump.value=value;
    reveal();
    jump.focus();
    schedule();
  }
  counter.onclick=()=>editPage("");
  jump.onblur=()=>{
    jump.hidden=true;
    counter.hidden=false;
    schedule();
  };
  const next=control($("next-slide").textContent,"›",()=>go(current+1));
  const timer=makeElement("span");
  timer.title=showLabels[4];
  setText(timer,"00:00");
  bar.append(timer);
  const [manual,interval,unit,stop,resume,repeat]=({
    zh:["手動","自動換頁間隔","秒","暫停換頁","繼續換頁","循環播放"],
    ja:["手動","自動切り替え間隔","秒","一時停止","再開","繰り返し"],
    ko:["수동","자동 전환 간격","초","일시 정지","계속","반복 재생"]
  })[locale] || ["Manual","Advance every","s","Pause","Resume","Loop"];
  const speed=makeElement("select");
  speed.id="show-speed";
  speed.style.color="var(--ink)";
  aria(speed,"label",interval);
  speed.title=interval;
  for (const n of [0,3,5,10,15,30,60]) speed.add(new Option(n?n+" "+unit:manual,String(n)));
  bar.append(speed);
  let paused=false, looping=false, advance, due=0, remaining=0, ready=false;
  const pause=control(stop,"Ⅱ",()=>{ paused=!paused; schedule(); reveal(); });
  const loop=control(repeat+" (L)","↻",()=>{
    looping=!looping;
    aria(loop,"pressed",String(looping));
    loop.classList.toggle("primary",looping);
    loop.style.color=looping?"white":"var(--ink)";
    schedule();
    reveal();
  });
  pause.id="show-pause";
  loop.id="show-loop";
  aria(loop,"pressed","false");
  speed.onchange=()=>{
    paused=false;
    schedule(true);
    stage.focus();
    reveal();
  };
  // 只計算投影片實際顯示的時間。手動翻頁或改變間隔才重設倒數。
  function schedule(reset=false) {
    if (advance!==undefined) {
      clearTimeout(advance);
      advance=undefined;
      remaining=Math.max(0,due-performance.now());
    }
    const ms=Number(speed.value)*1000;
    if (reset) remaining=ms;
    const end=current===high && !looping;
    pause.disabled=!ms || end || low===high;
    setText(pause,paused?"▶":"Ⅱ");
    pause.title=(paused?resume:stop)+" (P)";
    aria(pause,"label",pause.title);
    if (!stage.open || !ready || pause.disabled || paused || writing || blank || !jump.hidden || document.hidden) return;
    due=performance.now()+remaining;
    advance=setTimeout(()=>{
      advance=undefined;
      if (stage.open && !document.hidden) go(current===high?low:current+1);
    },remaining);
  }
  function action({detail:a}) {
    if(!stage.open)return;
    if(typeof a==="number"){
      if(Number.isInteger(a)&&a>=low&&a<=high) go(a);
    } else if(a==="end")stage.close();
    else if(a==="next")next.click();
    else if(a==="previous")previous.click();
    else if(a==="first" || a==="last")go(a==="first"?low:high);
    else if(a==="black" || a==="white" || a==="reveal") curtain(a==="reveal"?false:a);
    else if(a==="laser" || a==="pointer" || a==="pen") setTool(a);
    else if(typeof a==="string" && Object.hasOwn(inkColors,a)){
      palette.value=a;
      setTool("pen");
    }
    else if(a==="undoink" || a==="clearink") erase(a==="clearink");
    else if(a==="pause" || a==="resume") {
      if(paused!==(a==="pause"))pause.click();
    } else if(a==="loop" || a==="once") {
      if(looping!==(a==="loop"))loop.click();
    } else if(a==="manual" || /^\d+s$/.test(a)) {
      speed.value=a==="manual"?"0":a.slice(0,-1);
      speed.onchange();
    }
  }
  listen(window,"agenticos-slide",action);
  const visibility=()=>schedule();
  listen(document,"visibilitychange",visibility);
  screen.onerror=()=>{
    if (stage.open) { status(t[26]);stage.close(); }
  };
  screen.onload=()=>{
    if (stage.open && loaded===current) {
      ready=true;
      redrawInk();
      schedule(true);
    }
  };
  const [whiteLabel,laserLabel]=({
    zh:["白屏","雷射筆"],ja:["白い画面","レーザーポインター"],ko:["흰 화면","레이저 포인터"]
  })[locale] || ["White screen","Laser pointer"];
  const spot=makeElement("div");
  spot.id="show-spot";
  aria(spot,"hidden","true");
  spot.hidden=true;
  spot.style.cssText="pointer-events:none;position:absolute;left:-6px;top:-6px;width:12px;height:12px;border-radius:50%;background:#ff2030;box-shadow:0 0 0 1px white,0 0 9px 3px #f007";
  stage.insertBefore(spot,bar);
  let pointing=false;
  const laser=control(laserLabel+" (R)","●",()=>setTool(pointing?"pointer":"laser"));
  laser.id="show-laser";
  laser.style.color="#e32a3b";
  // 所有頁面共用一張透明畫布。座標以投影片原圖為準，縮放時與底圖同步等比縮放。
  const [penLabel,undoLabel,clearLabel,fullLabel]=({
    zh:["畫筆","復原本頁最後一筆","清除本頁筆跡","筆跡已達上限，請先清除部分筆跡"],
    ja:["ペン","最後の線を元に戻す","このページのインクを消去","インクの上限です。一部を消去してください"],
    ko:["펜","마지막 획 취소","현재 페이지 잉크 지우기","잉크 한도에 도달했습니다. 일부를 지워 주세요"]
  })[locale] || ["Pen","Undo last stroke","Clear ink on this slide","Ink limit reached. Clear some strokes first."];
  const ink=makeElement("canvas"), pages=new Map();
  ink.id="show-ink";
  ink.style.cssText="position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none;touch-action:none;cursor:crosshair";
  aria(ink,"label",penLabel);
  stage.insertBefore(ink,spot);
  const pen=control(penLabel+" (I)","✎",()=>setTool(writing?"pointer":"pen"));
  const inkColors={"pen-red":"#ed243e","pen-blue":"#2574ff","pen-green":"#10af62","pen-yellow":"#ffda29","pen-white":"#ffffff","pen-black":"#000000"};
  const [colorLabel,...names]=({
    zh:["畫筆顏色","紅","藍","綠","黃","白","黑"],
    ja:["ペンの色","赤","青","緑","黄","白","黒"],
    ko:["펜 색상","빨강","파랑","초록","노랑","흰색","검정"]
  })[locale] || ["Pen color","Red","Blue","Green","Yellow","White","Black"];
  const palette=makeElement("select");
  palette.id="show-pen-color";
  palette.title=colorLabel;
  aria(palette,"label",colorLabel);
  palette.style.cssText="width:auto;color:var(--ink);border-left:6px solid";
  Object.keys(inkColors).forEach((key,i)=>palette.add(new Option(names[i],key)));
  palette.onchange=()=>setTool("pen");
  palette.hidden=true;
  bar.append(palette);
  const undoInk=control(undoLabel+" (Z)","↶",()=>erase(false));
  const clearInk=control(clearLabel+" (E)","⌫",()=>erase(true));
  pen.id="show-pen";
  undoInk.id="show-undo";
  clearInk.id="show-clear";
  aria(pen,"pressed","false");
  let writing=false, stroke, pointerId, points=0, ctx;
  function updateInk(){
    ink.hidden=!!blank || !ready || (!writing && !pages.has(current));
    ink.style.pointerEvents=writing && ready && !blank?"auto":"none";
    undoInk.disabled=clearInk.disabled=!ready || !!blank || !pages.has(current);
  }
  function lift(){
    if(pointerId!==undefined && ink.hasPointerCapture(pointerId)) ink.releasePointerCapture(pointerId);
    stroke=pointerId=undefined;
  }
  function segment(x,y,u,v){
    ctx.beginPath();
    ctx.moveTo(x,y);
    ctx.lineTo(u,v);
    ctx.stroke();
  }
  function redrawInk(){
    updateInk();
    if(ink.hidden) return;
    if(ink.width!==screen.naturalWidth || ink.height!==screen.naturalHeight){
      ink.width=screen.naturalWidth;
      ink.height=screen.naturalHeight;
    }
    ctx=ink.getContext("2d");
    ctx.clearRect(0,0,ink.width,ink.height);
    ctx.lineWidth=Math.max(2,ink.width/320);
    ctx.lineCap="round";
    for(const {line,color} of pages.get(current)||[]){
      ctx.strokeStyle=color;
      segment(line[0],line[1],line[0]+.01,line[1]);
      for(let i=2;i<line.length;i+=2) segment(line[i-2],line[i-1],line[i],line[i+1]);
    }
  }
  function erase(all){
    if(undoInk.disabled) return;
    lift();
    const lines=pages.get(current);
    do { points-=lines.pop().line.length/2; } while(all && lines.length);
    if(!lines.length) pages.delete(current);
    pen.title=penLabel+" (I)";
    redrawInk();
  }
  function draw(event){
    if(!writing || !ready || blank || !event.isPrimary) return;
    const start=event.type==="pointerdown";
    if(start ? event.button!==0 : pointerId!==event.pointerId) return;
    const box=ink.getBoundingClientRect(), scale=Math.min(box.width/ink.width,box.height/ink.height);
    if(!scale) return;
    const x=(event.clientX-box.left-box.width/2)/scale+ink.width/2;
    const y=(event.clientY-box.top-box.height/2)/scale+ink.height/2;
    if(start && (x<0 || y<0 || x>ink.width || y>ink.height)) return;
    if(points>=100000){
      lift();
      pen.title=fullLabel;
      reveal();
      return;
    }
    if(start){
      ink.setPointerCapture(event.pointerId);
      pointerId=event.pointerId;
      if(!pages.has(current)) pages.set(current,[]);
      stroke=[];
      ctx.strokeStyle=inkColors[palette.value];
      pages.get(current).push({line:stroke,color:ctx.strokeStyle});
      segment(x,y,x+.01,y);
      updateInk();
    } else {
      const u=stroke.at(-2),v=stroke.at(-1);
      if(u===x && v===y) return;
      segment(u,v,x,y);
    }
    stroke.push(x,y);
    points++;
  }
  ink.onpointerdown=ink.onpointermove=draw;
  ink.onpointerup=event=>{ if(pointerId===event.pointerId){draw(event);lift();} };
  ink.onpointercancel=ink.onlostpointercapture=event=>{ if(pointerId===event.pointerId) lift(); };
  const blackout=control(showLabels[2]+" (B)","◼",()=>toggle("black"));
  const whiteout=control(whiteLabel+" (W)","◻",()=>toggle("white"));
  whiteout.id="show-white";
  control(showLabels[3]+" (Esc)","✕",()=>stage.close());
  function setTool(tool) {
    lift();
    const value=tool==="laser";
    writing=tool==="pen";
    palette.hidden=!writing;
    palette.style.borderLeftColor=inkColors[palette.value];
    pen.classList.toggle("primary",writing);
    aria(pen,"pressed",String(writing));
    redrawInk();
    schedule();
    pointing=value;
    laser.classList.toggle("primary",value);
    aria(laser,"pressed",String(value));
    if (!value) spot.hidden=true;
    screen.style.cursor=value && !blank?"crosshair":"pointer";
  }
  function mark(event) {
    if (!pointing || blank || !ready) return;
    spot.style.transform="translate("+event.clientX+"px,"+event.clientY+"px)";
    spot.hidden=false;
  }
  screen.onpointerdown=screen.onpointermove=mark;
  screen.onpointerleave=screen.onpointercancel=()=>{ spot.hidden=true; };
  function toggle(color) { curtain(blank===color?false:color); }
  function curtain(value) {
    blank=value;
    spot.hidden=true;
    stage.style.background=value==="white"?"#fff":"#000";
    screen.style.opacity=value?"0":"1";
    aria(blackout,"pressed",String(value==="black"));
    aria(whiteout,"pressed",String(value==="white"));
    lift();
    updateInk();
    screen.style.cursor=pointing && !blank?"crosshair":"pointer";
    schedule();
    reveal();
  }
  for(const button of [blackout,whiteout,laser]) aria(button,"pressed","false");
  function reveal() {
    clearTimeout(hide);
    bar.style.visibility="visible";
    if (stage.open && loaded) hide=setTimeout(()=>{
      if (!bar.contains(document.activeElement) && !bar.matches(":hover")) bar.style.visibility="hidden";
    },2200);
  }
  // 同一時間只送一個預覽請求。連續翻頁時跳過過時的畫面，保留最近三頁。
  const cache=new Map();
  let fetching=false;
  async function pump() {
    if (fetching || !stage.open) return;
    fetching=true;
    try {
      while (stage.open) {
        const page=current;
        if (!cache.has(page)) {
          const result=parse(await host.postMessage("page\n"+payload({preview:true,page})));
          if (!stage.open) return;
          const preview=result?.preview;
          if (!preview?.png || preview.page!==page) throw Error(t[26]);
          total=preview.pages;
          high=Math.min(high,total);
          cache.set(page,"data:image/png;base64,"+preview.png);
          if (cache.size>3) cache.delete(cache.keys().next().value);
          if (current!==page) continue;
        }
        screen.src=cache.get(page);
        screen.alt=t[29]+" "+page;
        setText(counter,page+" / "+total);
        if (!loaded) {
          const start=performance.now();
          clock=setInterval(()=>{
            const seconds=Math.floor((performance.now()-start)/1000);
            setText(timer,[Math.floor(seconds/60),seconds%60].map(n=>String(n).padStart(2,"0")).join(":"));
          },1000);
        }
        loaded=page;
        reveal();
        return;
      }
    } catch(error) {
      if (stage.open) {
        status(error.message || t[26]);
        stage.close();
      }
    } finally {
      fetching=false;
      if (!stage.open) finish();
    }
  }
  function go(page) {
    ready=false;
    lift();
    updateInk();
    if(!jump.hidden) stage.focus();
    spot.hidden=true;
    if (blank) curtain(false);
    current=Math.min(high,Math.max(low,page));
    schedule(true);
    previous.disabled=current===low;
    next.disabled=current===high;
    setText(counter,current+" / "+total+" …");
    clearTimeout(hide);
    bar.style.visibility="visible";
    pump();
  }
  function finish() {
    clearTimeout(hide);
    clearInterval(clock);
    clearTimeout(advance);
    window.removeEventListener("agenticos-slide",action);
    document.removeEventListener("visibilitychange",visibility);
    if (!fetching && stage.isConnected) {
      lift();
      pages.clear();
      stage.remove();
      busy=false;
      enable();
    }
  }
  stage.onclose=finish;
  screen.onclick=()=>{ if(blank) curtain(false); else if(!pointing) go(current+1); };
  stage.onpointerdown=event=>{ if(event.target!==ink) reveal(); };
  stage.onpointermove=event=>{ if((event.target!==ink && (!pointing || blank || event.target!==screen)) || event.clientY>innerHeight-75) reveal(); };
  bar.onfocusout=reveal;
  bar.onpointerleave=reveal;
  stage.onkeydown=event=>{
    if (event.ctrlKey || event.metaKey || event.altKey || event.isComposing) return;
    const key=event.key;
    if(event.target===jump){
      if(key==="Escape") stage.focus();
      else if(key==="Enter"){
        if(jump.reportValidity()) go(jump.valueAsNumber);
      } else return;
    }
    else if (/^[0-9]$/.test(key) && event.target!==speed && event.target!==palette) editPage(key);
    else if (key==="Escape") stage.close();
    else if (key==="p" || key==="P") pause.click();
    else if (key==="l" || key==="L") loop.click();
    else if ((event.target===speed || event.target===palette) && key!=="Tab") return;
    else if (key===" " && event.target.tagName==="BUTTON") return;
    else if (key==="b" || key==="B" || key===".") toggle("black");
    else if (key==="w" || key==="W" || key===",") toggle("white");
    else if (key==="i" || key==="I") pen.click();
    else if (key==="z" || key==="Z") undoInk.click();
    else if (key==="e" || key==="E") clearInk.click();
    else if (key==="r" || key==="R") setTool(pointing?"pointer":"laser");
    else if (key==="Home" || key==="End") go(key==="Home"?low:high);
    else if (["ArrowRight","ArrowDown","PageDown"," "].includes(key)) go(current+1);
    else if (["ArrowLeft","ArrowUp","PageUp","Backspace"].includes(key)) go(current-1);
    else if (key==="Tab") reveal();
    else return;
    if (key!=="Tab") event.preventDefault();
    event.stopPropagation();
  };
  busy=true;
  enable();
  document.body.append(stage);
  stage.showModal();
  stage.focus();
  go(first);
}
listen(document,"keydown",event=>{
  if (event.key==="F5" && !event.ctrlKey && !event.metaKey && !event.altKey && view?.format==="pptx") {
    event.preventDefault();
    showButtons[Number(event.shiftKey)].click();
  }
});
function enable() {
  paragraphControls();
  orderControls();
  for (const button of showButtons) {
    button.hidden=(view?.format || editorFormat)!=="pptx";
    button.disabled=busy || view?.format!=="pptx";
  }
  $("page-number").parentElement.hidden = !visiblePage;
  previewAction.hidden = !view || !!visiblePage;
  previewAction.disabled = busy;
  countButton.disabled = busy || !view;
  const selected = view?.blocks[Number(block.value)];
  const format = view?.format || editorFormat;
  for (const [id,kind] of [["append-paragraph","docx"],["append-slide","pptx"]]) {
    $(id).hidden = format !== kind;
    $(id).disabled = busy || view?.format !== kind;
  }
  for (const id of ["office-home","word","slides","open","update","save","pdf","pdf-range","preview","prev-slide","next-slide","slide-target","slide-jump","prev-page","next-page","prev-block","next-block","apply","block","refresh-runtime","copy-install","cut","copy","paste"]) {
    $(id).disabled = busy || !!({
      word: !available.docx, slides: !available.pptx, open: !available.docx && !available.pptx,
      save: !view, pdf: !view, "pdf-range": !view, update: !view, preview: !view, "prev-slide": !view || view.part <= 1,
      "next-slide": !view || view.part >= view.parts, "prev-page": !visiblePage || visiblePage.page <= 1,
      "next-page": !visiblePage || visiblePage.page >= visiblePage.pages, "prev-block": !view?.offset,
      "next-block": view?.next_offset == null, apply: !selected?.editable, block: !view?.blocks.length,
      "slide-target": !view, "slide-jump": !view, cut: !selected?.editable, copy: !selected, paste: !selected?.editable,
    })[id];
  }
  editor.readOnly = busy || !selected?.editable;
  formatButtons();
  $("find").disabled = !officeCanFind();
  historyButtons();
}
function showBlock() {
  lastSelection = block.selectedIndex;
  undoneDraft = null;
  const selected = view?.blocks[Number(block.value)];
  editor.value = baseline = selected?.text || "";
  resetDraft(selected);
  editor.setCustomValidity("");
  editor.removeAttribute("aria-invalid");
  enable();
}
function refresh(next, selectedId = null) {
  view = next;
  // 讀取草稿時後端已將樣式切成新 run，寫回仍依原件的 run 分配文字。
  for (const item of view.blocks) {
    const change = changes.get(view.part+":"+item.id);
    if (change) item.runLengths = change.runLengths;
  }
  block.replaceChildren(...view.blocks.map((item,index) => {
    const snippet = item.text.trim().slice(0,45);
    return new Option(`${view.offset+index+1} · ${snippet || "—"}`,index);
  }));
  const index = view.blocks.findIndex(item => item.id === selectedId);
  if (index >= 0) block.value = index;
  $("slide-navigation").hidden = view.format !== "pptx";
  setText($("slide-number"),`${view.part} / ${view.parts}`);
  $("slide-target").value = view.part;
  $("slide-target").max = view.parts;
  slideCount.max=view.parts-view.part+1;
  slideCount.value=1;
  orderControls();
  showBlock();
  title();
}
function showPreview(preview) {
  visiblePage = preview;
  $("page-number").parentElement.hidden = !preview;
  previewAction.hidden = !view || !!preview;
  const image = $("image");
  $("paper").hidden = !preview;
  setText($("page-number"),preview ? `${preview.page} / ${preview.pages}` : "");
  if (!preview) {
    $("prev-page").disabled = $("next-page").disabled = true;
    image.removeAttribute("src");
    return;
  }
  image.width = preview.width;
  image.height = preview.height;
  image.alt = `${t[29]} ${preview.page}`;
  image.src = "data:image/png;base64," + preview.png;
}
// 依 OOXML 文字節點分配取代的字元。以 Unicode 碼點計數，和讀寫引擎一致。
function editedRunLengths(change, lengths) {
  if (!lengths) return undefined;
  const {prefix,last,added:inserted} = change;
  let start = 0;
  return lengths.map((length, index) => {
    const end = start + length;
    const removed = Math.max(0, Math.min(end, last) - Math.max(start, prefix));
    const receivesText = (start <= prefix && prefix < end) || (prefix === end && index === lengths.length-1);
    start = end;
    return length - removed + (receivesText ? inserted : 0);
  });
}

function sameRuns(a, b) {
  return a === b || (a && b && a.length === b.length && a.every((n,i) => n === b[i]));
}

function setChange(part, item, text, runLengths, desiredMarks, batch=false, alignment, spacing) {
  const key = part+":"+item.id;
  const addition = appended.find(entry => entry.part === part && entry.id === item.id);
  const existing = changes.get(key);
  const before = addition ? text : existing?.before ?? item.text;
  const savedRuns = addition ? undefined : existing ? existing.savedRuns : item.runLengths;
  const savedMarks = addition ? [] : existing ? existing.savedMarks : item.marks || [];
  const savedCaret = addition ? styleBits(addition.caretStyle) : existing?.savedCaret ?? styleBits(item.caretStyle);
  const original = savedMarks.length || desiredMarks.length || savedCaret ?
    sourceFormat(addition ? "" : before,text,savedMarks,savedRuns,runLengths,savedCaret) : null;
  const marks = original ? formatRanges(formatMap(desiredMarks,original.length),original) : [];
  const savedSpacing=existing?.savedSpacing ?? spacingOf(item);
  spacing ??= existing?.spacing ?? savedSpacing;
  const savedAlignment=existing?.savedAlignment ?? item.alignment ?? "inherit";
  alignment ??= existing?.alignment ?? savedAlignment;
  const previous = addition?.text;
  if (addition) { addition.text=text; runLengths=undefined; }
  if (text===before && sameRuns(savedRuns,runLengths) && !marks.length && alignment===savedAlignment && spacingKeys.every(k=>spacing[k]===savedSpacing[k])) changes.delete(key);
  else changes.set(key,{part,id:item.id,before,text,savedRuns,savedMarks,savedCaret,runLengths,marks,savedAlignment,alignment,savedSpacing,spacing});
  if (batch || requestFits()) return true;
  if (addition) addition.text=previous;
  if (existing) changes.set(key,existing); else changes.delete(key);
  return false;
}
function displayEdit(index, text, runLengths, marks, alignment, spacing) {
  const item = view.blocks[index];
  item.text = baseline = editor.value = text;
  item.runLengths = runLengths;
  item.marks = marks;
  item.alignment = alignment;
  Object.assign(item,spacing);
  resetDraft(item);
  block.options[index].textContent = `${view.offset+index+1} · ${text.trim().slice(0,45) || "—"}`;
  undoneDraft = null;
  showPreview(null);
  showInputState();
}
function recordEdit(index,text,afterRuns,marks,selection,alignment=view.blocks[index].alignment ?? "inherit",spacing=spacingOf(view.blocks[index])) {
  const item = view.blocks[index];
  if (!setChange(view.part,item,text,afterRuns,marks,false,alignment,spacing)) return false;
  editHistory.record({part:view.part,offset:view.offset,id:item.id,before:baseline,after:text,
    beforeSpacing:spacingOf(item),afterSpacing:spacing,
    beforeAlignment:item.alignment ?? "inherit",afterAlignment:alignment,
    beforeRuns:item.runLengths,afterRuns,beforeMarks:item.marks||[],afterMarks:marks,
    layout:layoutVersions.get(view.part+":"+item.id),selection});
  displayEdit(index,text,afterRuns,marks,alignment,spacing);
  return true;
}
function validBlockText(text) {
  return !(/[\u0000-\u0008\u000a-\u001f\ud800-\udfff\ufffe\uffff]/u.test(text) || utf8.encode(text).length > 8192);
}
function commit(index = block.selectedIndex, report = true) {
  if (!view || editor.value === baseline) return true;
  const item = view.blocks[index];
  const text = editor.value;
  if (!item?.editable || !validBlockText(text)) {
    if (report) {
      editor.setCustomValidity(t[28]); aria(editor,"invalid","true"); editor.reportValidity();
    }
    return false;
  }
  syncDraft();
  const pending = changes.get(view.part + ":" + item.id);
  const afterRuns = pending && text === pending.before ? pending.savedRuns : draft.runs;
  if (!recordEdit(index,text,afterRuns,draft.marks)) {
    if (report) status(t[26]);
    return false;
  }
  return true;
}
function editorSelection() {
  return [editor.selectionStart,editor.selectionEnd,editor.selectionDirection];
}
function restoreSelection(selection) {
  if (!selection) return;
  editor.focus();
  editor.setSelectionRange(...selection);
  formatButtons();
}
function toggleFormat(name,units) {
  const button=$(name);
  if (busy || modal.open || !view || button.disabled) return;
  const selection=editorSelection();
  const [start,end]=range();
  if (!commit()) return;
  restoreSelection(selection);
  const map=formatMap(draft.marks,[...draft.text].length);
  const bit=effects[name], on=button.getAttribute("aria-pressed")!=="true";
  const apply=value=>{
    if (button===painter) return brush.value;
    const low=value%colorUnit, high=value-low;
    if (button===marker) return units*highlightUnit+value%highlightUnit;
    if (button===colorButton) return highlightOf(value)*highlightUnit+units*colorUnit+low;
    if (button===fontSize) return high+((low&63) | (units<<6));
    if (button===clearEffects) return high+(low&~63);
    return high+(on ? (bit>=16 ? low&~48 : low)|bit : low&~bit);
  };
  if (start===end) {
    const value=typing?.value ?? map[Math.min(start,map.length-1)] ?? draft.caret;
    typing={at:start,value:apply(value)};
  } else {
    let changed=false;
    for (let i=start;i<end;i++) {
      const after=apply(map[i]);
      if (map[i]!==after) changed=true;
      map[i]=after;
    }
    if (changed && !recordEdit(block.selectedIndex,draft.text,draft.runs,formatRanges(map),selection)) {
      status(t[26]);
      return false;
    }
    restoreSelection(selection);
  }
  formatButtons();
  return true;
}
for (const name of [...Object.keys(effects),clearEffects.id]) {
  $(name).onmousedown = event => event.preventDefault();
  $(name).onclick = () => toggleFormat(name);
}
listen(document,"selectionchange",() => { if (document.activeElement===editor) formatButtons(); });
listen(editor,"select",formatButtons);
listen(editor,"beforeinput",event=>{
  inputRange=range();
  if (inputRange[0]===inputRange[1] && event.inputType==="deleteContentBackward")
    inputRange[0]=Math.max(0,inputRange[0]-1);
});
async function moveHistory(backwards) {
  if (busy || modal.open || !view) return;
  if (!backwards && undoneDraft !== null) {
    editor.value = undoneDraft;
    undoneDraft = null;
    showInputState();
    return;
  }
  if (editor.value !== baseline) {
    if (!backwards) return;
    if (!commit(block.selectedIndex,false)) {
      // 未通過輸入限制的草稿仍可在同一個文字欄復原及重做。
      undoneDraft = editor.value;
      editor.value = baseline;
      showInputState();
      return;
    }
  }
  const entry = backwards ? editHistory.peekUndo : editHistory.peekRedo;
  if (!entry) return;
  if (entry.batch) {
    if (await applyBatch(entry,backwards)) {
      if (backwards) editHistory.undo(item=>item===entry);
      else editHistory.redo(item=>item===entry);
      historyButtons();
    }
    return;
  }
  if (entry.from) {
    if (backwards && !canUndo()) return;
    if (!await loadStructure(entry,!backwards)) return;
    if (backwards) editHistory.undo(item => item === entry);
    else editHistory.redo(item => item === entry);
    historyButtons();
    return;
  }
  if (entry.part !== view.part || !view.blocks.some(item => item.id === entry.id)) {
    if (!await operation("page",{part:entry.part,offset:entry.offset},entry.id)) return;
  }
  function replay(edit, reverse) {
    const index = view.blocks.findIndex(item => item.id === edit.id);
    const item = view.blocks[index];
    const current = reverse ? edit.after : edit.before;
    const replacement = reverse ? edit.before : edit.after;
    const sameLayout = edit.layout===layoutVersions.get(edit.part+":"+edit.id);
    const lengths = sameLayout ? (reverse ? edit.beforeRuns : edit.afterRuns) : editedRunLengths(textChange(current,replacement),item?.runLengths);
    const marks = reverse ? edit.beforeMarks : edit.afterMarks;
    const spacing=reverse ? edit.beforeSpacing : edit.afterSpacing;
    const alignment=reverse ? edit.beforeAlignment : edit.afterAlignment;
    if (edit !== entry || view.part !== edit.part || !item?.editable || item.text !== current ||
        !setChange(edit.part,item,replacement,lengths,marks,false,alignment,spacing)) {
      status(t[26]);
      return false;
    }
    lastSelection = block.selectedIndex = index;
    displayEdit(index,replacement,lengths,marks,alignment,spacing);
    restoreSelection(edit.selection);
    return true;
  }
  if (backwards) editHistory.undo(replay);
  else editHistory.redo(replay);
  historyButtons();
}
function payload(extra) {
  return JSON.stringify({paragraph_sort:paragraphSort,slide_order:slideOrder,revision:view?.revision,part:view?.part || 1,offset:view?.offset || 0,
    edits:Array.from(changes.values(),({part,id,before,text,runLengths,marks,alignment,savedAlignment,spacing,savedSpacing}) => ({part,id,before,text,runLengths,...Object.fromEntries(spacingKeys.filter(k=>spacing[k]!==savedSpacing[k]).map(k=>[k,spacing[k]])),alignment:alignment!==savedAlignment?alignment:undefined,marks:marks.length ? marks : undefined})),
    ...(appended.length ? {append:appended.map(entry => entry.text)} : {}),...extra});
}
function requestFits(extra = {}) {
  const count = extra.append?.length ?? appended.length;
  return changes.size <= 256 && count <= 256 && utf8.encode(payload(extra)).length <= 512*1024;
}
async function loadStructure(entry, adding) {
  const proposed = adding ? [...appended,entry] : appended.slice(0,-1);
  const next = adding ? {select_last:true} : {part:entry.from.part,offset:entry.from.offset};
  next.append = proposed.map(item => item.text);
  if (!requestFits(next)) { status(t[26]); return false; }
  if (!await operation("page",next,adding ? null : entry.from.id)) return false;
  if (adding) {
    entry.part = view.part;
    entry.id = view.blocks[0].id;
    entry.caretStyle = view.blocks[0].caretStyle;
    appended.push(entry);
  } else appended.pop();
  showInputState();
  editor.focus();
  return true;
}
async function addStructure() {
  if (!view || busy || modal.open || !commit()) return;
  const from = {part:view.part,offset:view.offset,id:view.blocks[block.selectedIndex]?.id};
  const entry = {from,text:""};
  if (await loadStructure(entry,true)) {
    editHistory.record(entry);
    historyButtons();
  }
}
function confirmDiscard() {
  if (!dirty()) return Promise.resolve(true);
  if (modal.open) return Promise.resolve(false);
  return new Promise(resolve => {
    modal.returnValue = "";
    modal.addEventListener("close",() => resolve(modal.returnValue === "discard"),{once:true});
    modal.showModal();
  });
}
function parse(text) {
  if (text === "C") return null;
  const value = JSON.parse(text);
  if (value.error) throw new Error(value.error);
  return value;
}
async function operation(command, extra = {}, destinationId = null) {
  if (!host) { status(t[26]); return; }
  const handoff = command === "selected";
  if (busy || modal.open) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  const replacing = command === "open" || handoff || command.startsWith("new-");
  if (replacing ? !(await confirmDiscard()) : !commit()) {
    if (handoff) host.postMessage("skip-selected").catch(() => {});
    return;
  }
  const selectedId = view?.blocks[Number(block.value)]?.id;
  let previewAfterOpen = false;
  busy = true;
  enable();
  status(t[24]);
  try {
    const raw = await host.postMessage(replacing ? command : command + "\n" + payload(extra));
    const next = parse(raw);
    if (!next) { status(dirty() ? t[27] : ""); return; }
    if (next.statistics) {
      const {words,characters,nonspace,paragraphs}=next.statistics;
      const counts=[words,characters,nonspace,paragraphs];
      if (view.format==="pptx") counts.push(next.part_statistics.words);
      status(counts.map((n,i)=>countLabels[i+1]+" "+n.toLocaleString()).join(" · "));
      return true;
    }
    if (next.exported) { status("PDF ✓ " + next.name); return true; }
    if (next.saved) {
      const styled = [...changes.entries()].filter(([,change]) => change.marks.length);
      for (const [key] of styled) layoutVersions.set(key,next.revision);
      changes.clear();
      appended.length = 0;
      paragraphSort=undefined;
      slideOrder=undefined;
      view.name = next.name;
      view.revision = next.revision;
      if (styled.length) {
        // 存檔後格式範圍可能拆出新的字元 run，下一次輸入採用磁碟的新分布。
        for (const item of view.blocks) {
          if (layoutVersions.get(view.part+":"+item.id)===next.revision) item.runLengths=undefined;
        }
        const selection=editorSelection();
        try {
          const page = parse(await host.postMessage("page\n"+payload({})));
          if (page) refresh(page,selectedId);
          editor.setSelectionRange(...selection);
        } catch (error) { title(); status(t[25]+" · "+(error.message || t[26])); return true; }
      }
      title();
      status(next.directory_synced ? t[25] : t[30]);
    } else {
      if (extra.slide_sort) {
        if (!Array.isArray(next.slide_order) || next.slide_order.length!==view.parts) throw new Error(t[26]);
        extra.slide_order=next.slide_order;
      }
      if (replacing || extra.slide_order || "paragraph_sort" in extra) {
        paragraphSort=extra.paragraph_sort || undefined;
        slideOrder=extra.slide_order?.some((n,i)=>n!==i+1) ? extra.slide_order : undefined;
        setBrush(null);
        closeOfficeFind(true);
        changes.clear();
        appended.length = 0;
        editHistory.clear();
        layoutVersions.clear();
      }
      if (extra.select_last && !next.blocks[0]?.editable) throw Error(t[26]);
      refresh(next, replacing || extra.select_last ? null : destinationId ?? selectedId);
      if (extra.slide_sort) slideCount.value=extra.slide_sort.count;
      previewAfterOpen = replacing && !next.preview;
      if (next.preview || replacing || extra.part != null || extra.select_last) showPreview(next.preview || null);
      status(dirty() ? t[27] : "");
    }
  } catch (error) {
    status(extra.paragraph_sort && /invalid_part|text_style_boundary/.test(error.message) ?
      sortLabels[5] : error instanceof SyntaxError ? t[26] : error.message);
    return false;
  }
  finally { busy = false; enable(); }
  if (previewAfterOpen) operation("page",{preview:true,page:1});
  return true;
}
function officeCanFind() {
  return !!(view && host && !busy && !modal.open);
}
const widthOption = makeElement("input");
widthOption.type = "checkbox";
widthOption.id = "ignore-width";
widthOption.onchange = clearFindResults;
const widthLabel = makeElement("label");
widthLabel.append(widthOption,({zh:"忽略英數符號全半形",ja:"英数字・記号の全半角を無視",ko:"영숫자 및 기호 전각·반각 무시"})[locale] || "Ignore ASCII width");
$("office-find").querySelector("input[type=checkbox]").closest("div").append(" ",widthLabel);
async function officeSearchPage(search) {
  if (widthOption.checked) search.ignore_width = true;
  if (!officeCanFind() || !commit()) throw Error(t[26]);
  busy = true;
  enable();
  try {
    return parse(await host.postMessage("page\n" + payload({search})));
  } finally { busy = false; enable(); }
}
// 以原文的碼點索引分配樣式，避免反覆搜尋已取代的內容。
function batchEntry(plan,value) {
  const added=Array.from(value).length;
  const batch=plan.edits.map((edit,i)=>{
    const {part,id,text}=edit, key=part+":"+id, row=plan.originals[i];
    const current=changes.get(key);
    const runs=current ? current.runLengths : row.runLengths;
    const old=formatMap(row.marks,Array.from(row.text).length);
    const map=new Float64Array([...text].length);
    const lengths=runs?.slice();
    let source=0,target=0,run=0,boundary=runs?.[0];
    for (const [start,end] of row.spans) {
      map.set(old.subarray(source,start),target);
      target+=start-source;
      map.fill(old[start],target,target+added);
      target+=added;
      source=end;
      if (runs) {
        for (let pos=start;pos<end;pos++) {
          while (pos>=boundary) boundary+=runs[++run];
          lengths[run]+=(pos===start ? added : 0)-1;
        }
      }
    }
    map.set(old.subarray(source),target);
    return {part,layout:layoutVersions.get(key),
      before:{id,text:row.text,marks:row.marks,runLengths:runs},
      after:{id,text,marks:formatRanges(map),runLengths:lengths}};
  });
  const batchSize=utf8.encode(JSON.stringify(batch)).length;
  if (batchSize>4*1024*1024) throw Error(allLimit);
  return {batch,batchSize};
}
async function applyBatch(entry,reverse) {
  const saved=new Map(changes), additions=appended.map(item=>item.text);
  let accepted=false;
  try {
    for (const item of entry.batch) {
      const {part,before,after,layout}=item;
      const [from,to]=reverse ? [after,before] : [before,after];
      const same=layout===layoutVersions.get(part+":"+from.id);
      setChange(part,same ? from : {...from,runLengths:undefined},to.text,
        same ? to.runLengths : undefined,to.marks,true);
    }
    if (!requestFits()) { status(allLimit); return false; }
    accepted=await operation("page");
    if (accepted) showPreview(null);
    return accepted;
  } finally {
    if (!accepted) {
      changes.clear();
      saved.forEach((change,key)=>changes.set(key,change));
      appended.forEach((item,i)=>item.text=additions[i]);
      title();
      historyButtons();
    }
  }
}
async function officeReplaceBatch(plan,value) {
    const entry=batchEntry(plan,value);
    closeOfficeFind();
    if (await applyBatch(entry,false)) {
      editHistory.record(entry);
      historyButtons();
      status(allDone+plan.count);
      editor.focus();
    }
}
async function officeRevealMatch(hit,text) {
  if (!officeCanFind() || !await operation("page", {
    part:hit.part, offset:hit.offset, focus:{id:hit.id, start:hit.start}
  }, hit.id)) throw Error($("state").textContent || t[26]);
  const item = view.blocks[block.selectedIndex];
  const start = hit.start - (item?.text_start || 0), end = start + hit.end - hit.start;
  if (item?.id !== hit.id || editor.value.slice(start,end) !== hit.matched) throw Error(t[26]);
  editor.focus();
  editor.setSelectionRange(start,end);
  if (text!==undefined && text!==hit.matched) {
    if (!item.editable) throw Error(({zh:"唯讀文字",ja:"読み取り専用",ko:"읽기 전용"})[locale] || "Read only");
    insertSelection(text);
  }
}
async function checkRuntime() {
  if (!host || busy) return;
  busy = true;
  enable();
  try {
    available = parse(await host.postMessage("status")) || {};
    $("setup").hidden = !!(available.docx && available.pptx);
    setText($("install"),available.install || "");
  } catch { status(t[26]); }
  finally { busy = false; enable(); }
}
$("word").onclick = () => operation("new-docx");
$("slides").onclick = () => operation("new-pptx");
$("append-paragraph").onclick = $("append-slide").onclick = addStructure;
$("open").onclick = () => operation("open");
$("save").onclick = () => operation("save");
$("undo").onclick = () => moveHistory(true);
$("redo").onclick = () => moveHistory(false);
$("update").onclick = () => operation(view?.revision ? "update" : "save");
$("office-home").onclick = () => host?.postMessage("office-home").catch(() => {});
$("prev-slide").onclick = () => operation("page",{part:view.part-1,offset:0,preview:true,page:view.part-1});
$("next-slide").onclick = () => operation("page",{part:view.part+1,offset:0,preview:true,page:view.part+1});
$("slide-go").onsubmit = event => {
  event.preventDefault();
  const page = $("slide-target").valueAsNumber;
  if (view?.format === "pptx" && page >= 1 && page <= view.parts && page !== view.part) previewPage(page);
};
$("prev-block").onclick = () => operation("page",{offset:Math.max(0,view.offset-24)});
$("next-block").onclick = () => operation("page",{offset:view.next_offset});
$("preview").onclick = () => operation("page",{preview:true,page:visiblePage?.page || (view.format === "pptx" ? view.part : 1)});
$("prev-page").onclick = () => previewPage(visiblePage.page-1);
$("next-page").onclick = () => previewPage(visiblePage.page+1);
function previewPage(page) {
  operation("page",view.format === "pptx" ? {preview:true,page,part:page,offset:0} : {preview:true,page});
}
block.onfocus = () => { lastSelection = block.selectedIndex; };
block.onchange = () => {
  if (commit(lastSelection)) { lastSelection = block.selectedIndex; showBlock(); }
  else block.selectedIndex = lastSelection;
};
listen($("edit-form"),"submit",event => { event.preventDefault(); commit(); });
listen(editor,"input",() => {
  undoneDraft = null;
  showInputState();
});
$("refresh-runtime").onclick = checkRuntime;
$("copy-install").onclick = () => {
  if (!available.install || busy) return;
  host.postMessage("clip\n" + available.install).catch(() => {});
};
const clipboardError = ({zh:"剪貼簿操作失敗", ja:"クリップボード操作に失敗しました", ko:"클립보드 작업 실패"})[locale] || "Clipboard operation failed";
async function clipboard(key,plain=false) {
  const selected = view?.blocks[block.selectedIndex];
  if (!host || busy || !selected || (key!=="c" && !selected.editable)) return;
  const start=editor.selectionStart, end=editor.selectionEnd, before=editor.value;
  if (key!=="v" && start===end) return;
  syncDraft();
  if (draft.text!==before) { status(t[28]); return; }
  let message=plain ? "paste" : "rich-read";
  if (key!=="v") {
    const [prefix,last]=range(), old=formatMap(draft.marks,[...before].length);
    const text=before.slice(start,end), values=old.subarray(prefix,last);
    const styles=Array.from(values,v=>(v&63).toString(16).padStart(2,"0")).join("");
    const sizes=values.some(sizeOf) ? Array.from(values,v=>sizeOf(v).toString(16).padStart(4,"0")).join("") : undefined;
    const colors=values.some(colorOf) ? Array.from(values,v=>colorOf(v).toString(16).padStart(7,"0")).join("") : undefined;
    const markers=values.some(highlightOf) ? Array.from(values,v=>highlightOf(v).toString(16).padStart(2,"0")).join("") : undefined;
    message="rich-store\n"+JSON.stringify({text,styles,sizes,colors,markers})+"\n"+text;
  }
  try {
    busy=true;
    enable();
    let answer;
    try { answer=await host.postMessage(message); }
    finally { busy=false; enable(); }
    if (selected!==view?.blocks[block.selectedIndex] || editor.value!==before ||
        editor.selectionStart!==start || editor.selectionEnd!==end) return;
    let text="", styles;
    if (key!=="v") {
      if (answer!=="OK") throw Error();
      if (key==="c") return;
    } else if (answer==="C") return;
    else if (answer.startsWith("P\n")) text=answer.slice(2);
    else if (!plain && answer.startsWith("R\n")) {
      let sizes,colors,markers;
      ({text,styles,sizes,colors,markers}=JSON.parse(answer.slice(2)));
      if (typeof text!=="string" || typeof styles!=="string" || /[^0-9a-f]/.test(styles)) throw Error();
      const n=[...text].length;
      const codes=styles.length===n ? [...styles] : styles.match(/../g);
      if (!n || (styles.length!==n && styles.length!==2*n)) throw Error();
      styles=Float64Array.from(codes,v=>parseInt(v,16));
      if (styles.some(v=>v>=48)) throw Error();
      if (sizes!==undefined) {
        if (typeof sizes!=="string" || sizes.length!==4*n || /[^0-9a-f]/.test(sizes)) throw Error();
        for (let i=0;i<n;i++) {
          const units=parseInt(sizes.slice(i*4,i*4+4),16);
          if (units && (units<100 || units>40000)) throw Error();
          styles[i]|=(view.format==="docx" ? Math.round(units/50)*50 : units)<<6;
        }
      }
      if (colors!==undefined) {
        if (typeof colors!=="string" || colors.length!==7*n || /[^0-9a-f]/.test(colors)) throw Error();
        for (let i=0;i<n;i++) {
          const color=parseInt(colors.slice(i*7,i*7+7),16);
          if (color>0x1000000) throw Error();
          styles[i]+=color*colorUnit;
        }
      }
      if (markers!==undefined) {
        if (typeof markers!=="string" || markers.length!==2*n || /[^0-9a-f]/.test(markers)) throw Error();
        for (let i=0;i<n;i++) {
          const marker=parseInt(markers.slice(i*2,i*2+2),16);
          if (marker>highlights.length) throw Error();
          styles[i]+=marker*highlightUnit;
        }
      }
    } else throw Error();
    insertSelection(text,styles);
  } catch {status(clipboardError);}
}
function insertSelection(text,styles) {
  const start=editor.selectionStart, end=editor.selectionEnd, before=editor.value;
  const [prefix,last]=range(), old=formatMap(draft.marks,[...before].length);
  const next=before.slice(0,start)+text+before.slice(end);
  if (!validBlockText(next)) { status(t[28]); return; }
  const added=[...text].length;
  const edit={prefix,last,added,length:old.length+added-(last-prefix)};
  const insertion=typing?.at===prefix ? typing.value : !old.length ? draft.caret : undefined;
  const map=moveFormat(old,edit,insertion);
  if (styles) map.set(styles,prefix);
  if (next===before && map.every((v,i)=>v===old[i])) return;
  const runs=next===before ? draft.runs : editedRunLengths(edit,draft.runs);
  if (!commit()) return;
  if (!recordEdit(block.selectedIndex,next,runs,formatRanges(map),[start,end])) {
    restoreSelection([start,end]);
    status(t[26]);
    return;
  }
  restoreSelection([start+text.length,start+text.length]);
}
for (const [id,key] of [["cut","x"],["copy","c"],["paste","v"]]) $(id).onclick = () => clipboard(key);
listen(document,"keydown",event => {
  if (event.ctrlKey === event.metaKey || event.altKey || event.isComposing || document.querySelector("dialog[open]")) return;
  const key = event.key.toLowerCase();
  const action = {s:event.shiftKey ? "save" : "update",o:"open",n:(view?.format || editorFormat) === "pptx" ? "slides" : "word",
    m:!event.shiftKey && view?.format === "pptx" ? "append-slide" : null}[key];
  if ((key==="=" || key==="+") && (event.target===editor || event.target.closest?.(".office-ribbon"))) {
    event.preventDefault(); toggleFormat(event.shiftKey || key==="+" ? "superscript" : "subscript"); return;
  }
  const align="lerj".indexOf(key);
  if (key.length===1 && align>=0 && !event.shiftKey && (event.target===editor || event.target.closest?.(".office-ribbon"))) {
    event.preventDefault(); alignButtons[align].click(); return;
  }
  const format = {b:"bold",i:"italic",u:"underline","5":"strike"}[key];
  if (format && !event.shiftKey && (event.target===editor || event.target.closest?.(".office-ribbon"))) {
    event.preventDefault(); toggleFormat(format); return;
  }
  if (action) { event.preventDefault(); if (!$(action).disabled) $(action).click(); return; }
  if (event.target === editor && ["c","x","v"].includes(key)) { event.preventDefault(); clipboard(key,key==="v" && event.shiftKey); }
});
listen(window,"agenticos-editor-open",async () => { await runtimeReady; operation("selected"); });
listen(window,"agenticos-editor-close",async () => {
  if (!host) return;
  const close = !busy && await confirmDiscard();
  host.postMessage(close ? "close" : "stay").catch(() => {});
});
enable();
const runtimeReady = checkRuntime();
