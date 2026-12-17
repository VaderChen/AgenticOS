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
const bridge = window.webkit?.messageHandlers?.documentEditor;
let pendingBridge=Promise.resolve();
// 原生橋接只容許一筆進行中的請求，前景操作最多等待一張縮圖。
const host=bridge && {postMessage(message){
  const task=pendingBridge.then(()=>bridge.postMessage(message));
  pendingBridge=task.catch(()=>{});
  return task;
}};
const editor = $("text"), block = $("block"), modal = $("discard-modal");
const changes = new Map();
const appended = [];
let slideOrder, paragraphSort, paragraphMove;
const moveLabels=({
  zh:["上移","下移","還原順序","請先儲存文字與格式變更。","無法移到此位置，請確認段數並避開表格、分節與欄位。"],
  ja:["上へ","下へ","順序を戻す","先に変更を保存してください。","段落数、表、セクション、フィールドを確認してください。"],
  ko:["위로","아래로","순서 복원","변경 사항을 먼저 저장하세요.","단락 수, 표, 구역 및 필드를 확인하세요."]
})[locale] || ["Move up","Move down","Reset order","Save edits first.","Check the paragraph count, tables, section breaks and fields."];
["up","down"].forEach((key,i)=>setText($("paragraph-"+key),moveLabels[i]));
const sortLabels=({
  zh:["從此段起算","升冪","降冪","還原排序","請先儲存文字與格式變更，再調整段落順序。","請選取至少兩個連續的正文段落，避開表格、分節與欄位。"],
  ja:["この段落からの数","昇順","降順","元に戻す","並べ替える前に変更を保存してください。","表、セクション、フィールドを含まない本文を2段落以上選択してください。"],
  ko:["현재부터 단락 수","오름차순","내림차순","정렬 복원","정렬하기 전에 변경 내용을 저장하세요.","표, 구역, 필드를 제외한 본문 단락을 두 개 이상 선택하세요."]
})[locale] || ["Paragraphs from here","Ascending","Descending","Reset sort","Save edits before sorting.","Choose at least two body paragraphs without tables, section breaks or fields."];
setText($("paragraph-reverse"),({zh:"反轉順序",ja:"逆順にする",ko:"순서 뒤집기"})[locale] || "Reverse order");
const paragraphCount=$("paragraph-count");
["range","asc","desc","reset"].forEach((key,i)=>setText($("paragraph-"+key),sortLabels[i]));
function currentParagraph(){
  const id=view?.blocks[block.selectedIndex]?.id || "";
  return /^body\/[1-9]\d*$/.test(id) ? Number(id.slice(5)) : 0;
}
function paragraphControls(){
  $("paragraph-sort").hidden=view?.format!=="docx" || !view.revision;
  const unavailable=busy || !currentParagraph();
  const invalid=unavailable || !paragraphCount.validity.valid;
  const moving=!!paragraphMove;
  paragraphCount.disabled=unavailable || moving;
  $("paragraph-asc").disabled=$("paragraph-desc").disabled=$("paragraph-reverse").disabled=invalid || moving || paragraphCount.valueAsNumber<2;
  const locked=invalid || !!paragraphSort || (moving && currentParagraph()!==paragraphMove.to);
  $("paragraph-up").disabled=locked || currentParagraph()<=1;
  $("paragraph-down").disabled=locked || currentParagraph()+paragraphCount.valueAsNumber>100000;
  $("paragraph-reset").disabled=busy || !(paragraphSort || moving);
  setText($("paragraph-reset"),moving ? moveLabels[2] : sortLabels[3]);
}
paragraphCount.oninput=paragraphControls;
function sortParagraphs(mode){
  if (busy || !view?.revision || view.format!=="docx") return;
  const reset=mode==="reset", start=currentParagraph();
  const step=mode==="up" ? -1 : mode==="down" ? 1 : 0;
  if (!reset && (!start || !paragraphCount.reportValidity())) return;
  if (!commit() || changes.size || appended.length) { status(moveLabels[3]); return; }
  const count=paragraphCount.valueAsNumber;
  const sort=reset || step ? null : {start,count,descending:mode==="desc"};
  if(mode==="reverse") sort.reverse=true;
  // 連續移動同一組段落時，將草稿位置換回磁碟原件的起始段。
  const origin=paragraphMove?.start ?? start;
  const to=reset ? origin : start+step;
  const move=step && to!==origin ? {start:origin,count,to} : null;
  operation("page",{paragraph_sort:sort,paragraph_move:move,preview:true,page:visiblePage?.page || 1},"body/"+to);
}
for (const key of ["up","down","asc","desc","reverse","reset"]) $("paragraph-"+key).onclick=()=>sortParagraphs(key);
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
function reorderSlides(mode,from=view?.part,to) {
  if (busy || !view) return;
  const moving=mode==="move", reset=mode==="reset";
  const part=moving ? to ?? $("slide-target").valueAsNumber : view.part;
  if (moving && (to===undefined && !$("slide-go").reportValidity() || part===from)) return;
  if (!reset && !to && !slideCount.reportValidity()) return;
  const count=to ? 1 : slideCount.valueAsNumber;
  if (moving && part+count-1>view.parts) {
    status((({zh:"目的頁上限",ja:"移動先の上限",ko:"최대 대상 페이지"})[locale] || "Last valid destination")+" "+(view.parts-count+1));
    return;
  }
  if (!canArrangeSlides()) return;
  if (mode==="asc" || mode==="desc") {
    operation("page",{slide_sort:{start:part,count,descending:mode==="desc"},part,page:part,offset:0,preview:true});
    return;
  }
  const order=!reset && slideOrder ? slideOrder.slice() : Array.from({length:view.parts},(_,i)=>i+1);
  if (!reset) {
    const group=order.splice(from-1,count);
    order.splice(part-1,0,...(moving ? group : group.reverse()));
  }
  operation("page",{slide_order:order,part,page:part,offset:0,preview:true});
}
function canArrangeSlides() {
  if (!view.revision || objectLayers.size || objectPositions.size || changes.size || appended.length || editor.value!==baseline) {
    status(({zh:"請先儲存文字和新增的投影片，再調整順序",ja:"並べ替え前に編集と追加を保存してください",ko:"정렬 전에 편집 내용과 새 슬라이드를 저장하세요"})[locale] || "Save edits and new slides before reordering.");
    return false;
  }
  return true;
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
  if(!draft.marks.length && !draft.caret && !typing && !draft.runs){
    draft.text=editor.value;
    inputRange=null;
    return;
  }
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
  styledText.replaceChildren(formattedText(draft));
}
function formattedText(draft) {
  const fragment = document.createDocumentFragment();
  if (draft.marks?.length) {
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
  return fragment;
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
const widthNames=({zh:["英數轉半形","英數轉全形"],ja:["英数字を半角にする","英数字を全角にする"],ko:["영숫자 반각 변환","영숫자 전각 변환"]})[locale]||["Halfwidth letters and digits","Fullwidth letters and digits"];
const widths=widthNames.map((label,i)=>{
  const button=formatAction(i?"fullwidth":"halfwidth",label,i?
    "M2 4v16M22 4v16M5 12h14M9 8l-4 4 4 4M15 8l4 4-4 4":
    "M12 4v16M1 12h8M5 8l4 4-4 4M23 12h-8M19 8l-4 4 4 4");
  button.onclick=()=>{
    const selection=editorSelection(),[a,b]=selection;
    if(busy || a===b || editor.readOnly || !commit())return;
    restoreSelection(selection);
    const original=draft.text.slice(a,b);
    const result=original.replace(i?/[a-zA-Z0-9]/g:/[ａ-ｚＡ-Ｚ０-９]/g,
      c=>String.fromCharCode(c.charCodeAt(0)+(i?0xfee0:-0xfee0)));
    if(original===result)return;
    const text=draft.text.slice(0,a)+result+draft.text.slice(b);
    if(!validBlockText(text))return status(t[28]);
    if(!recordEdit(block.selectedIndex,text,draft.runs,draft.marks,selection))return status(t[26]);
    restoreSelection(selection);
  };
  return button;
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
const spacingKeys=["lineSpacing","spaceBefore","spaceAfter","indentLeft","indentRight","outlineLevel","indentFirst"];
const [firstLabel,hangingLabel]=({
  zh:"首行縮排|懸掛縮排",ja:"字下げ|ぶら下げ",ko:"첫 줄 들여쓰기|내어쓰기"
}[locale]||"First line|Hanging").split("|");
const firstCaption=value=>(value<0?hangingLabel:firstLabel)+" · "+Math.abs(value)+" pt";
const [outlineName,bodyName,headingName,inheritName]=({
  zh:"大綱層級|本文|標題|繼承樣式",ja:"アウトライン レベル|本文|見出し|スタイルを継承",
  ko:"개요 수준|본문|제목|스타일 상속"
}[locale] || "Outline level|Body Text|Heading|Inherit style").split("|");
const spacingLabels=({
  zh:["行距","段前","段後","左縮排","右縮排","自訂"],ja:["行間","段落前","段落後","左インデント","右インデント","カスタム"],
  ko:["줄 간격","단락 앞","단락 뒤","왼쪽 들여쓰기","오른쪽 들여쓰기","사용자 지정"]
})[locale]||["Line spacing","Before","After","Left indent","Right indent","Custom"];
const pageKeys=["keepNext","keepLines","pageBreakBefore","widowControl"];
const paragraphKeys=[...spacingKeys,...pageKeys];
const spacingOf=item=>Object.fromEntries(paragraphKeys.map(key=>[key,item?.[key]??"inherit"]));
const spacingControls=spacingKeys.map((key,index)=>{
  const outline=key==="outlineLevel",first=key==="indentFirst";
  const select=makeElement("select"),label=first?firstLabel:outline?outlineName:spacingLabels[index];
  select.id=["line-spacing","space-before","space-after","indent-left","indent-right","outline-level","indent-first"][index];
  select.title=label;
  aria(select,"label",label);
  select.style.cssText=fontSize.style.cssText;
  select.style.width="auto";
  const values=outline?["body",1,2,3,4,5,6,7,8,9]:index ? [0,3,6,9,12,18,24,36,48,60,72] : [1,1.15,1.5,2];
  if(first) values.push(...values.slice(1).map(n=>-n));
  for(const value of ["inherit",...values,"unsupported"]){
    const text=value==="inherit"?sizeLabels[1]:value==="unsupported"?spacingLabels.at(-1):value+(index?" pt":"×");
    const name=first && typeof value==="number"?firstCaption(value):outline?({inherit:inheritName,body:bodyName,unsupported:spacingLabels.at(-1)})[value] || headingName+" "+value:label+" · "+text;
    const option=new Option(name,value);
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
const pageLabels=({
  zh:"分頁設定|與下段同頁|段落不分頁|段前分頁|孤行控制|開啟|關閉",
  ja:"改ページ設定|次の段落と分離しない|段落を分割しない|段落前で改ページ|改ページ時の孤立行防止|オン|オフ",
  ko:"페이지 나누기|다음 단락과 함께|단락 나누지 않기|단락 앞에서 페이지 나누기|단락의 첫 줄이나 마지막 줄 분리 방지|켜기|끄기"
}[locale]||"Pagination|Keep with next|Keep lines together|Page break before|Widow/Orphan control|On|Off").split("|");
const pagesSelect=makeElement("select");
pagesSelect.id="paragraph-pages";
pagesSelect.title=pageLabels[0];
aria(pagesSelect,"label",pageLabels[0]);
pagesSelect.style.cssText=spacingControls[0].style.cssText;
pagesSelect.add(new Option(pageLabels[0],""));
pagesSelect.options[0].disabled=true;
const pageGroups=pageKeys.map((key,i)=>{
  const group=makeElement("optgroup");
  group.label=pageLabels[i+1];
  for(const [value,label] of [["on",pageLabels[5]],["off",pageLabels[6]],["inherit",inheritName]]){
    const option=new Option(label,key+":"+value);
    option.dataset.label=label;
    group.append(option);
  }
  pagesSelect.append(group);
  return group;
});
$("cut").before(pagesSelect);
pagesSelect.onchange=()=>{
  const selection=editorSelection(),[key,value]=pagesSelect.value.split(":");
  pagesSelect.selectedIndex=0;
  if(!pageKeys.includes(key) || pagesSelect.disabled || busy || !commit()) return;
  const i=block.selectedIndex,item=view.blocks[i],spacing=spacingOf(item);
  if(spacing[key]!==value && !recordEdit(i,item.text,item.runLengths,item.marks||[],selection,undefined,{...spacing,[key]:value})){
    status(t[26]);
  }
  restoreSelection(selection);
};
function formatButtons() {
  const selected = view?.blocks[block.selectedIndex];
  pagesSelect.hidden=(view?.format || editorFormat)!=="docx";
  pagesSelect.disabled=pagesSelect.hidden || !currentParagraph() || busy || !selected?.editable;
  pagesSelect.selectedIndex=0;
  if(!pagesSelect.hidden) pageGroups.forEach((group,i)=>{
    const key=pageKeys[i],value=selected?.[key]??"inherit";
    if(group.dataset.value===value) return;
    group.dataset.value=value;
    group.disabled=value==="unsupported";
    for(const option of group.children){
      option.textContent=(option.value===key+":"+value?"✓ ":"")+option.dataset.label;
    }
  });
  spacingControls.forEach((select,i)=>{
    const value=selected?.[spacingKeys[i]]??"inherit";
    select.value=value;
    if(!select.value && i && /^([0-9]|[1-6][0-9]|7[0-2])$/.test(spacingKeys[i]==="indentFirst"?value.replace(/^-/,""):value)){
      select.add(new Option(spacingKeys[i]==="indentFirst"?firstCaption(value):select.title+" · "+value+" pt",value));
      select.value=value;
    }
    if(spacingKeys[i]==="outlineLevel"){
      select.hidden=(view?.format || editorFormat)!=="docx";
      select.disabled=select.hidden || !currentParagraph() || busy || !selected?.editable || select.value==="unsupported";
    }else select.disabled=busy || !selected?.editable || select.value==="unsupported";
  });
  const first=Number(selected?.indentFirst)||0;
  const leading=getComputedStyle(editor).direction==="rtl"?"Right":"Left";
  // 懸掛超出左邊距時為首行保留可見空間，檔案中的縮排值維持原樣。
  for(const box of [editor,styledText]) box.style.textIndent=first?first+"pt":"";
  for(const side of ["Left","Right"]){
    const points=Math.max(Number(selected?.["indent"+side])||0,side===leading?-first:0);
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
  for(const button of widths)button.disabled=changeCase.disabled;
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
function dirty() { return objectLayers.size>0 || objectPositions.size>0 || !!paragraphMove || !!paragraphSort || !!slideOrder || appended.length > 0 || changes.size > 0 || editor.value !== baseline; }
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
  syncDraft();
  if (visiblePage && editor.value !== baseline) showPreview(null);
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
  bar.style.cssText="position:absolute;bottom:8px;left:50%;transform:translateX(-50%);width:max-content;max-width:calc(100% - 16px);box-sizing:border-box;display:flex;align-items:center;justify-content:center;gap:4px 6px;flex-wrap:wrap;background:#192334ec;border-radius:12px;padding:6px 10px;font-variant-numeric:tabular-nums;white-space:nowrap";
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
  // 頁碼仍指向原投影片，放映順序只影響依序翻頁，保留筆跡和瀏覽紀錄。
  let order=null, descending=false;
  const beginning=()=>order?.[0] ?? (descending?high:low);
  const ending=()=>order?.at(-1) ?? (descending?low:high);
  function step(delta) {
    const target=order ? order[order.indexOf(current)+delta] : current+(descending?-delta:delta);
    if(target>=low && target<=high) go(target);
  }
  function navigation(){
    previous.disabled=current===beginning();
    next.disabled=current===ending();
    reverseShow.disabled=shuffle.disabled=low===high;
  }
  const previous=control($("prev-slide").textContent,"‹",()=>step(-1));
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
  const next=control($("next-slide").textContent,"›",()=>step(1));
  // 只保留已顯示的頁碼。翻頁中的中間請求不占用歷史，也不額外保存圖片。
  const visits=[];
  let cursor=-1, destination=-1;
  const historyLabels=({
    zh:["返回看過的投影片","前進到看過的投影片"],
    ja:["表示履歴を戻る","表示履歴を進む"],
    ko:["이전 기록으로","다음 기록으로"]
  })[locale] || ["Back in slide history","Forward in slide history"];
  const historyButtons=historyLabels.map((label,i)=>{
    const button=control(label+(i?" (])":" ([)"),i?"↪":"↩",()=>{
      const target=cursor+(i?1:-1);
      if (ready && target>=0 && target<visits.length) go(visits[target],target);
    });
    button.id=i?"show-forward":"show-back";
    button.disabled=true;
    return button;
  });
  function recordVisit() {
    if (destination>=0) cursor=destination;
    else if (visits[cursor]!==current) {
      visits.length=cursor+1;
      visits.push(current);
      if (visits.length>100) visits.shift();
      cursor=visits.length-1;
    }
    historyButtons[0].disabled=cursor<=0;
    historyButtons[1].disabled=cursor>=visits.length-1;
  }
  // 書籤只保存本次放映的原始頁碼，與隨機順序及圖片快取分開。
  const bookmarks=new Set();
  const [bookmarkLabel,listLabel]=({
    zh:["標記投影片","跳到書籤"],ja:["スライドにしおりを付ける","しおりへ移動"],
    ko:["슬라이드 책갈피","책갈피로 이동"]
  })[locale] || ["Bookmark slide","Go to bookmark"];
  const bookmark=control(bookmarkLabel+" (M)","☆",()=>changeBookmark(!bookmarks.has(current)));
  bookmark.id="show-bookmark";
  const marked=makeElement("select");
  marked.id="show-bookmarks";
  marked.title=listLabel+" (N / Shift+N)";
  aria(marked,"label",listLabel);
  marked.style.cssText="width:auto;max-width:10em;color:var(--ink)";
  marked.hidden=true;
  bar.append(marked);
  function updateBookmark(){
    const active=bookmarks.has(current);
    setText(bookmark,active?"★":"☆");
    aria(bookmark,"pressed",String(active));
    bookmark.disabled=!ready;
    marked.disabled=!ready;
    marked.value=active?String(current):"";
  }
  function changeBookmark(value){
    if(!ready || value===bookmarks.has(current)) return;
    if(value) bookmarks.add(current);
    else bookmarks.delete(current);
    marked.replaceChildren(new Option(listLabel,""));
    marked.options[0].disabled=true;
    for(const page of [...bookmarks].sort((a,b)=>a-b)) marked.add(new Option("#"+page,String(page)));
    marked.hidden=!bookmarks.size;
    updateBookmark();
    reveal();
  }
  function visitBookmark(reverse){
    if(!ready || !bookmarks.size) return;
    let target;
    for(const page of bookmarks){
      if(reverse?page<current:page>current){
        if(target===undefined || (reverse?page>target:page<target)) target=page;
      }
    }
    const wrap=marked.options[reverse?marked.options.length-1:1];
    target ??= Number(wrap.value);
    if(target!==current) go(target);
  }
  marked.onchange=()=>{
    const target=Number(marked.value);
    stage.focus();
    if(ready && bookmarks.has(target) && current!==target) go(target);
  };
  marked.onfocus=marked.onblur=()=>schedule();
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
  speed.style.cssText="width:auto;color:var(--ink)";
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
  const shuffleLabel=({zh:"隨機放映",ja:"シャッフル再生",ko:"무작위 재생"})[locale] || "Shuffle slides";
  const shuffle=control(shuffleLabel+" (S)","⤨",()=>setOrder(order?"ordered":"shuffle"));
  const reverseLabel=({zh:"倒序放映",ja:"逆順再生",ko:"역순 재생"})[locale]||"Reverse playback";
  const reverseShow=control(reverseLabel+" (D)","↓",()=>setOrder(descending?"ordered":"reverse"));
  reverseShow.id="show-reverse";
  aria(reverseShow,"keyshortcuts","D");
  aria(reverseShow,"pressed","false");
  function setOrder(mode){
    if(low===high || mode===(order?"shuffle":descending?"reverse":"ordered"))return;
    descending=mode==="reverse";
    order=null;
    if(mode==="shuffle"){
      order=Array.from({length:high-low+1},(_,i)=>low+i);
      order[current-low]=low;
      order[0]=current;
      for(let i=order.length-1;i>1;--i){
        const j=1+Math.floor(Math.random()*i);
        [order[i],order[j]]=[order[j],order[i]];
      }
    }
    for(const [button,on] of [[shuffle,!!order],[reverseShow,descending]]){
      aria(button,"pressed",String(on));
      button.classList.toggle("primary",on);
      button.style.color=on?"white":"var(--ink)";
    }
    navigation();
    schedule();
    reveal();
  }
  shuffle.id="show-shuffle";
  aria(shuffle,"pressed","false");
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
    const end=current===ending() && !looping;
    pause.disabled=!ms || end || low===high;
    setText(pause,paused?"▶":"Ⅱ");
    pause.title=(paused?resume:stop)+" (P)";
    aria(pause,"label",pause.title);
    if (!stage.open || !ready || pause.disabled || paused || writing || blank || !jump.hidden || document.activeElement===marked || document.hidden) return;
    due=performance.now()+remaining;
    advance=setTimeout(()=>{
      advance=undefined;
      if (stage.open && !document.hidden) current===ending()?go(beginning()):step(1);
    },remaining);
  }
  function action({detail:a}) {
    if(!stage.open)return;
    if(typeof a==="number"){
      if(Number.isInteger(a)&&a>=low&&a<=high) go(a);
    } else if(a==="end")stage.close();
    else if(a==="next")next.click();
    else if(a==="previous")previous.click();
    else if(a==="back" || a==="forward") historyButtons[Number(a==="forward")].click();
    else if(a==="first" || a==="last")go(a==="first"?beginning():ending());
    else if(a==="shuffle" || a==="ordered" || a==="reverse") setOrder(a);
    else if(a==="black" || a==="white" || a==="reveal") curtain(a==="reveal"?false:a);
    else if(a==="laser" || a==="pointer" || a==="pen" || a==="highlighter") setTool(a);
    else if(typeof a==="string" && Object.hasOwn(inkColors,a)){
      penColor=a;
      setTool("pen");
    }
    else if(a==="bookmark" || a==="unbookmark") changeBookmark(a==="bookmark");
    else if(a==="nextmark" || a==="prevmark") visitBookmark(a==="prevmark");
    else if(a==="redoink") redoInk.click();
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
      recordVisit();
      updateBookmark();
      redrawInk();
      aria(stage,"busy","false");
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
  const ink=makeElement("canvas"), pages=new Map(), undone=new Map();
  ink.id="show-ink";
  ink.style.cssText="position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none;touch-action:none;cursor:crosshair";
  aria(ink,"label",penLabel);
  stage.insertBefore(ink,spot);
  const pen=control(penLabel+" (I)","✎",()=>setTool(writing && !marking?"pointer":"pen"));
  const markerLabel=({zh:"螢光筆",ja:"蛍光ペン",ko:"형광펜"})[locale] || "Highlighter";
  const marker=control(markerLabel+" (H)","▰",()=>setTool(marking?"pointer":"highlighter"));
  marker.id="show-highlighter";
  marker.style.color="#ffda29";
  aria(marker,"pressed","false");
  // 繪製中的螢光筆使用獨立的不透明圖層，在整筆完成時才混色一次。
  let marking=false, penColor="pen-red", markerColor="pen-yellow", overlay;
  function markerLayer(){
    if(!overlay){
      overlay=makeElement("canvas");
      overlay.style.cssText=ink.style.cssText;
      overlay.style.pointerEvents="none";
      overlay.style.opacity=".4";
      aria(overlay,"hidden","true");
      stage.insertBefore(overlay,spot);
    }
    if(overlay.width!==ink.width || overlay.height!==ink.height){
      overlay.width=ink.width;
      overlay.height=ink.height;
    }
    overlay.hidden=false;
    const layer=overlay.getContext("2d");
    layer.clearRect(0,0,ink.width,ink.height);
    layer.lineWidth=Math.max(10,ink.width/48);
    layer.lineCap="round";
    return layer;
  }
  function paintMarker(line,color){
    ctx.save();
    ctx.globalAlpha=.4;
    ctx.lineWidth=Math.max(10,ink.width/48);
    ctx.lineJoin="round";
    ctx.strokeStyle=color;
    ctx.beginPath();
    ctx.moveTo(line[0],line[1]);
    if(line.length===2) ctx.lineTo(line[0]+.01,line[1]);
    for(let i=2;i<line.length;i+=2) ctx.lineTo(line[i],line[i+1]);
    ctx.stroke();
    ctx.restore();
  }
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
  palette.onchange=()=>{
    if(marking) markerColor=palette.value;
    else penColor=palette.value;
    setTool(marking?"highlighter":"pen");
  };
  palette.hidden=true;
  bar.append(palette);
  const undoInk=control(undoLabel+" (Z)","↶",()=>erase(false));
  const redoLabel=({zh:"重做本頁筆跡",ja:"線をやり直す",ko:"획 다시 실행"})[locale] || "Redo stroke";
  const redoInk=control(redoLabel+" (Y)","↷",()=>moveStroke(undone,pages));
  redoInk.id="show-redo";
  const clearInk=control(clearLabel+" (E)","⌫",()=>erase(true));
  pen.id="show-pen";
  undoInk.id="show-undo";
  clearInk.id="show-clear";
  aria(pen,"pressed","false");
  let writing=false, stroke, pointerId, points=0, ctx;
  function updateInk(){
    ink.hidden=!!blank || !ready || (!writing && !pages.has(current));
    ink.style.pointerEvents=writing && ready && !blank?"auto":"none";
    undoInk.disabled=!ready || !!blank || !pages.has(current);
    redoInk.disabled=!ready || !!blank || !undone.has(current);
    clearInk.disabled=undoInk.disabled && redoInk.disabled;
  }
  function lift(){
    if(pointerId!==undefined && ink.hasPointerCapture(pointerId)) ink.releasePointerCapture(pointerId);
    if(stroke && marking){
      paintMarker(stroke,pages.get(current).at(-1).color);
      overlay.hidden=true;
    }
    stroke=pointerId=undefined;
  }
  function segment(x,y,u,v,brush=ctx){
    brush.beginPath();
    brush.moveTo(x,y);
    brush.lineTo(u,v);
    brush.stroke();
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
    for(const {line,color,highlight} of pages.get(current)||[]){
      if(highlight){paintMarker(line,color); continue;}
      ctx.strokeStyle=color;
      segment(line[0],line[1],line[0]+.01,line[1]);
      for(let i=2;i<line.length;i+=2) segment(line[i-2],line[i-1],line[i],line[i+1]);
    }
  }
  function discard(linesBySlide){
    for(const item of linesBySlide.get(current)||[]) points-=item.line.length/2;
    linesBySlide.delete(current);
  }
  function moveStroke(from,to){
    if(!ready || blank || !from.has(current)) return;
    lift();
    const lines=from.get(current);
    if(!to.has(current)) to.set(current,[]);
    to.get(current).push(lines.pop());
    if(!lines.length) from.delete(current);
    redrawInk();
  }
  function erase(all){
    if(!all) return moveStroke(pages,undone);
    if(clearInk.disabled) return;
    lift();
    discard(pages);
    discard(undone);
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
    if(start) discard(undone);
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
      const brush=marking?markerLayer():ctx;
      brush.strokeStyle=inkColors[palette.value];
      pages.get(current).push({line:stroke,color:brush.strokeStyle,highlight:marking});
      segment(x,y,x+.01,y,brush);
      updateInk();
    } else {
      const u=stroke.at(-2),v=stroke.at(-1);
      if(u===x && v===y) return;
      segment(u,v,x,y,marking?overlay.getContext("2d"):ctx);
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
    marking=tool==="highlighter";
    writing=tool==="pen" || marking;
    palette.value=marking?markerColor:penColor;
    marker.classList.toggle("primary",marking);
    aria(marker,"pressed",String(marking));
    aria(ink,"label",marking?markerLabel:penLabel);
    palette.hidden=!writing;
    palette.style.borderLeftColor=inkColors[palette.value];
    pen.classList.toggle("primary",tool==="pen");
    aria(pen,"pressed",String(tool==="pen"));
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
          const next=view.format==="pptx" && !order && page<high ? [page+1] : [];
          const result=parse(await readPage(view.format==="pptx"?{preview:true,page,part:page,offset:0}:{preview:true,page},false,next,undefined,true));
          if (!stage.open) return;
          const preview=result?.preview;
          if (!preview?.png || preview.page!==page) throw Error(t[26]);
          total=preview.pages;
          if (high>total) {
            high=total;
            if(order) order=order.filter(n=>n<=high);
            navigation();
          }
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
  function go(page,visit=-1) {
    destination=visit;
    for (const button of historyButtons) button.disabled=true;
    ready=false;
    aria(stage,"busy","true");
    lift();
    updateInk();
    if(!jump.hidden) stage.focus();
    spot.hidden=true;
    if (blank) curtain(false);
    current=Math.min(high,Math.max(low,page));
    updateBookmark();
    schedule(true);
    navigation();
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
      undone.clear();
      stage.remove();
      busy=false;
      enable();
    }
  }
  stage.onclose=finish;
  screen.onclick=()=>{ if(blank) curtain(false); else if(!pointing) step(1); };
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
    else if(event.target===marked && key!=="Tab") return;
    else if (/^[0-9]$/.test(key) && event.target!==speed && event.target!==palette) editPage(key);
    else if (key==="Escape") stage.close();
    else if (key==="p" || key==="P") pause.click();
    else if (key==="l" || key==="L") loop.click();
    else if ((event.target===speed || event.target===palette) && key!=="Tab") return;
    else if (key===" " && event.target.tagName==="BUTTON") return;
    else if (key==="[" || key==="]") historyButtons[Number(key==="]")].click();
    else if (key==="b" || key==="B" || key===".") toggle("black");
    else if (key==="w" || key==="W" || key===",") toggle("white");
    else if (key==="m" || key==="M") { if(!event.repeat) bookmark.click(); }
    else if (key==="n" || key==="N") visitBookmark(event.shiftKey);
    else if (key==="i" || key==="I") pen.click();
    else if (key==="h" || key==="H") marker.click();
    else if (key==="z" || key==="Z") undoInk.click();
    else if (key==="y" || key==="Y") redoInk.click();
    else if (key==="e" || key==="E") clearInk.click();
    else if (key==="r" || key==="R") setTool(pointing?"pointer":"laser");
    else if (key==="Home" || key==="End") go(key==="Home"?beginning():ending());
    else if (key==="d" || key==="D") { if(!event.repeat) reverseShow.click(); }
    else if (key==="s" || key==="S") shuffle.click();
    else if (["ArrowRight","ArrowDown","PageDown"," "].includes(key)) step(1);
    else if (["ArrowLeft","ArrowUp","PageUp","Backspace"].includes(key)) step(-1);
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
  wordOutline.sync();
  objectFormat.update();
  deck.sync();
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
  for (const id of ["office-home","word","slides","open","update","save","pdf","pdf-range","preview","prev-slide","next-slide","slide-target","slide-jump","prev-page","next-page","prev-block","next-block","apply","block","refresh-runtime","copy-install","install-office","cut","copy","paste"]) {
    $(id).disabled = busy || !!({
      "install-office": !available.install, word: !available.docx, slides: !available.pptx, open: !available.docx && !available.pptx,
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
  wordOutline.highlight();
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
  deck.refreshRail();
  title();
}
function showPreview(preview) {
  visiblePage = preview;
  drawObjects(preview);
  deck.redraw();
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
  $("paper").style.setProperty("--page-ratio",String(preview.width/preview.height));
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
  if (text===before && sameRuns(savedRuns,runLengths) && !marks.length && alignment===savedAlignment && paragraphKeys.every(k=>spacing[k]===savedSpacing[k])) changes.delete(key);
  else changes.set(key,{part,id:item.id,before,text,savedRuns,savedMarks,savedCaret,runLengths,marks,savedAlignment,alignment,savedSpacing,spacing});
  if (batch || requestFits()) return true;
  if (addition) addition.text=previous;
  if (existing) changes.set(key,existing); else changes.delete(key);
  return false;
}
function displayEdit(index, text, runLengths, marks, alignment, spacing) {
  const item = view.blocks[index];
  item.text = baseline = editor.value = text;
  const outlineChanged=(item.outlineLevel??"inherit")!==spacing?.outlineLevel;
  item.runLengths = runLengths;
  item.marks = marks;
  item.alignment = alignment;
  Object.assign(item,spacing);
  wordOutline.edited(item,outlineChanged);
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
  if(entry.box){
    if(await changeSlideShape(entry.box,!backwards)){
      if(backwards) editHistory.undo(item=>item===entry);
      else editHistory.redo(item=>item===entry);
      historyButtons();
    }
    return;
  }
  if(entry.layers){
    if(await applyLayers(entry.part,entry.id,backwards?entry.before:entry.after)){
      if(backwards) editHistory.undo(item=>item===entry);
      else editHistory.redo(item=>item===entry);
      historyButtons();
    }
    return;
  }
  if(entry.position){
    if(await positionObject(backwards?entry.after:entry.before,backwards?entry.before:entry.after,false)){
      if(backwards) editHistory.undo(item=>item===entry);
      else editHistory.redo(item=>item===entry);
      historyButtons();
    }
    return;
  }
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
  return JSON.stringify({slide_layers:objectLayers.size?[...objectLayers].map(([part,ids])=>({part,ids})):undefined,slide_objects:objectPositions.size?[...objectPositions.values()].map(item=>item.current):undefined,paragraph_move:paragraphMove,paragraph_sort:paragraphSort,slide_order:slideOrder,revision:view?.revision,part:view?.part || 1,offset:view?.offset || 0,
    edits:Array.from(changes.values(),({part,id,before,text,runLengths,marks,alignment,savedAlignment,spacing,savedSpacing}) => ({part,id,before,text,runLengths,...Object.fromEntries(paragraphKeys.filter(k=>spacing[k]!==savedSpacing[k]).map(k=>[k,spacing[k]])),alignment:alignment!==savedAlignment?alignment:undefined,marks:marks.length ? marks : undefined})),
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
// 只共用同一份文件、相同草稿的純預覽。保存原始回覆，避免編輯時修改快取內的段落。
const pageReads=new Map(), railKeys=new Set(), pageFlights=new Map();
let pageUnits=0, fileEpoch=0;
function resetPageReads(){
  pageReads.clear();
  railKeys.clear();
  pageFlights.clear();
  pageUnits=0;
  fileEpoch++;
}
function keepPage(key,raw,thumbnail=false){
  const size=key.length+raw.length;
  if(pageReads.has(key)){
    pageUnits-=key.length+pageReads.get(key).length;
    pageReads.delete(key);
    railKeys.delete(key);
  }
  if(size>4*1024*1024) return;
  pageReads.set(key,raw);
  pageUnits+=size;
  if(thumbnail) railKeys.add(key);
  // 縮圖與完整頁各保留最多八筆，共用原有容量，空間不足先淘汰縮圖。
  while(railKeys.size>8 || pageReads.size-railKeys.size>8 || pageUnits>4*1024*1024){
    const dropThumbnail=railKeys.size>8 || (pageUnits>4*1024*1024 && railKeys.size);
    const oldest=dropThumbnail ? railKeys.values().next().value :
      [...pageReads.keys()].find(k=>!railKeys.has(k));
    railKeys.delete(oldest);
    pageUnits-=oldest.length+pageReads.get(oldest).length;
    pageReads.delete(oldest);
  }
}
// DOCX 的段落分批讀取，與 PDF 頁碼無關。純翻頁不複製段落或重設編輯器。
function wordPreview(preview,revision){
  return JSON.stringify({preview,revision});
}
// 文字分批與 PDF 頁碼無關。每次切換都從序列化資料重建，避免編輯修改快取。
async function readWordBlocks(offset,key){
  const cached=pageReads.get(key);
  if(cached){
    pageReads.delete(key);
    pageReads.set(key,cached);
    return cached;
  }
  const epoch=fileEpoch;
  const body=payload({offset,prefetch_blocks:true});
  const raw=await host.postMessage("page\n"+(utf8.encode(body).length<=512*1024 ? body : key));
  if(epoch!==fileEpoch || payload({offset})!==key) return raw;
  const doc=parse(raw);
  if(!doc || doc.revision!==view.revision || doc.offset!==offset) return raw;
  const extras=doc.block_batches;
  delete doc.block_batches;
  let next=doc.next_offset;
  for(const item of extras || []){
    if(!Number.isInteger(next) || item.offset!==next || item.part!==1 || !Array.isArray(item.blocks)) break;
    keepPage(payload({offset:next}),JSON.stringify({...item,format:doc.format,name:doc.name,revision:doc.revision}));
    next=item.next_offset;
  }
  const result=JSON.stringify(doc);
  keepPage(key,result);
  return result;
}
function readPage(extra,force=false,nearby=null,key=payload(extra),presenting=false){
  if(!force && available.prefetch_blocks && view?.format==="docx" && view.revision &&
     Number.isInteger(extra.offset) && Object.keys(extra).length===1) return readWordBlocks(extra.offset,key);
  if(!extra.preview || Object.keys(extra).some(k=>!["preview","page","part","offset","preview_max_edge"].includes(k)))
    return host.postMessage("page\n"+key);
  const epoch=fileEpoch;
  // 放映可使用完整編輯頁，但純圖片不可當成可編輯的頁面。
  const slidesOnly=presenting && view.format==="pptx" && available.pptx_preview_only &&
    !!view.revision && !pageReads.has(key) && !pageFlights.has(key);
  const cacheKey=k=>slidesOnly ? "show:"+k : k;
  const requestBody=key;
  key=cacheKey(key);
  if(pageFlights.has(key)) return pageFlights.get(key).then(raw=>
    raw===undefined && fileEpoch===epoch ? readPage(extra,force,[],requestBody,presenting) : raw);
  if(!force && pageReads.has(key)){
    const raw=pageReads.get(key);
    pageReads.delete(key);
    pageReads.set(key,raw);
    if(railKeys.delete(key)) railKeys.add(key);
    return Promise.resolve(raw);
  }
  // 送出前固定各頁的草稿鍵。等待期間即使使用者編輯，也不會把舊頁存到新草稿。
  const keys=new Map();
  const word=view.format==="docx";
  const limit=word ? visiblePage?.pages : view.parts;
  if(word && limit && !force && Math.abs(extra.page-visiblePage.page)===1){
    const step=extra.page-visiblePage.page;
    nearby=[1,2,3].map(i=>extra.page+i*step);
  }
  // 只有使用者導覽會推斷方向。側欄、放映及缺頁重試各自指定清單。
  if(nearby===null && !force && view.format==="pptx" && available.pptx_preview_only &&
     extra.part===extra.page && extra.offset===0 && extra.part!==view.part){
    const step=Math.sign(extra.part-view.part);
    nearby=[1,2,3].map(i=>extra.part+i*step);
  }
  for(const n of nearby || []){
    if(n===extra.page || n<1 || n>limit) continue;
    const other=payload(word ? {preview:true,page:n} : {preview:true,page:n,part:n,offset:0});
    if(pageReads.has(other) || pageFlights.has(other)) continue;
    const target=extra.preview_max_edge
      ? payload({...extra,page:n,part:n}) : cacheKey(other);
    if(!pageReads.has(target) && !pageFlights.has(target)) keys.set(n,target);
    if(keys.size===3) break;
  }
  let body=requestBody;
  if(keys.size){
    const batch=payload({...extra,preview_pages:[...keys.keys()]});
    if(utf8.encode(batch).length<=512*1024) body=batch;
    else keys.clear();
  }
  const railOnly=extra.preview_max_edge && available.pptx_preview_only && view.revision;
  if(slidesOnly || railOnly || (word && available.docx_preview_only && Object.keys(extra).every(k=>k==="preview" || k==="page"))){
    const light=body.slice(0,-1)+',"preview_only":true}';
    if(utf8.encode(light).length<=512*1024) body=light;
  }
  const task=host.postMessage("page\n"+body).then(raw=>{
    if(epoch!==fileEpoch) return raw;
    const result=parse(raw);
    if(!result?.preview?.png) return raw;
    if(Array.isArray(result.preview_pages)){
      const extras=result.preview_pages;
      delete result.preview_pages;
      for(const item of extras){
        const number=word ? item.page : item.part;
        const other=keys.get(number);
        if(!other || !item.preview?.png || item.preview.page!==number ||
           item.revision!==result.revision) continue;
        if(slidesOnly || railOnly || (word && item.part===1)) keepPage(other,wordPreview(item.preview,result.revision),!!extra.preview_max_edge);
        else if(!word && item.offset===0) keepPage(other,JSON.stringify(item),!!extra.preview_max_edge);
      }
      if(!word) raw=JSON.stringify(result);
    }
    if((word || slidesOnly || railOnly) && result.revision===view.revision) raw=wordPreview(result.preview,result.revision);
    keepPage(key,raw,!!extra.preview_max_edge);
    return raw;
  }).finally(()=>{
    if(epoch!==fileEpoch) return;
    pageFlights.delete(key);
    for(const other of keys.values()) pageFlights.delete(other);
  });
  pageFlights.set(key,task);
  // 若額外頁因容量限制被略過，等到實際使用時再單獨讀取。
  for(const other of keys.values()) pageFlights.set(other,task.then(()=>pageReads.get(other),()=>undefined));
  return task;
}
async function operation(command, extra = {}, destinationId = null, force=false) {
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
    const raw = command==="page" ? await readPage(extra,force) :
      await host.postMessage(replacing ? command : command + "\n" + payload(extra));
    const next = parse(raw);
    if (!next) { status(dirty() ? t[27] : ""); return; }
    if(command==="page" && view?.format==="docx" && extra.preview &&
       Object.keys(extra).every(k=>k==="preview" || k==="page") &&
       next.preview?.png && next.revision===view.revision){
      showPreview(next.preview);
      status(dirty() ? t[27] : "");
      return true;
    }
    if (next.statistics) {
      const {words,characters,nonspace,paragraphs}=next.statistics;
      const counts=[words,characters,nonspace,paragraphs];
      if (view.format==="pptx") counts.push(next.part_statistics.words);
      status(counts.map((n,i)=>countLabels[i+1]+" "+n.toLocaleString()).join(" · "));
      return true;
    }
    if (next.exported) { status("PDF ✓ " + next.name); return true; }
    if (next.saved) {
      resetPageReads();
      if(view.format==="docx") wordOutline.changed();
      const styled = [...changes.entries()].filter(([,change]) => change.marks.length);
      for (const [key] of styled) layoutVersions.set(key,next.revision);
      changes.clear();
      appended.length = 0;
      paragraphMove=undefined;
      paragraphSort=undefined;
      slideOrder=undefined;
      const reordered=objectLayers.size>0;
      if(reordered || [...editHistory].some(entry=>entry.box || entry.layers)) editHistory.clear();
      if(reordered){
        layoutVersions.clear();
        closeOfficeFind(true);
        deck.reset();
        objectLayers.clear();
      }
      objectPositions.clear();
      view.name = next.name;
      view.revision = next.revision;
      if (reordered) {
        // 寫回後段落會依新的物件順序編號，不再使用舊的段落 ID。
        const part=view.part;
        showPreview(null);
        view.blocks=[];
        block.replaceChildren();
        showBlock();
        try {
          const page=parse(await host.postMessage("page\n"+payload({part,page:part,preview:true,offset:0})));
          if(!page) throw Error(t[26]);
          refresh(page);
          showPreview(page.preview);
        } catch(error){title();status(t[25]+" · "+error.message);return true;}
      } else if (styled.length) {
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
      if (extra.slide_sort || extra.slide_step) {
        if (!Array.isArray(next.slide_order) || next.slide_order.length!==view.parts) throw new Error(t[26]);
        extra.slide_order=next.slide_order;
      }
      if (replacing || extra.slide_order || "paragraph_sort" in extra) {
        paragraphMove=extra.paragraph_move || undefined;
        paragraphSort=extra.paragraph_sort || undefined;
        slideOrder=extra.slide_order?.some((n,i)=>n!==i+1) ? extra.slide_order : undefined;
        setBrush(null);
        closeOfficeFind(true);
        changes.clear();
        appended.length = 0;
        editHistory.clear();
        layoutVersions.clear();
        deck.reset();
        objectLayers.clear();
        objectPositions.clear();
      }
      if(replacing) wordOutline.clear();
      else if("paragraph_sort" in extra || "paragraph_move" in extra) wordOutline.changed();
      if (extra.select_last && !next.blocks[0]?.editable) throw Error(t[26]);
      refresh(next, replacing || extra.select_last ? null : destinationId ?? selectedId);
      if (extra.slide_sort) slideCount.value=extra.slide_sort.count;
      if(replacing){
        resetPageReads();
        if(next.format==="pptx" && Array.isArray(next.preview_pages)){
          const extras=next.preview_pages;
          delete next.preview_pages;
          for(const item of extras){
            const page=item.part;
            if(!Number.isInteger(page) || page<1 || page>next.parts || page===next.part ||
               item.format!=="pptx" || item.revision!==next.revision || item.offset!==0 ||
               !Array.isArray(item.blocks) || !item.preview?.png || item.preview.page!==page) continue;
            keepPage(payload({preview:true,page,part:page,offset:0}),JSON.stringify(item));
          }
        }
        if(view.format==="docx" && view.revision && available.prefetch_blocks){
          const {preview,...text}=next;
          keepPage(payload({offset:next.offset}),JSON.stringify(text));
        }
        if(next.preview?.png) keepPage(payload({preview:true,page:next.preview.page}),
          view.format==="docx" ? wordPreview(next.preview,next.revision) : JSON.stringify(next));
      }
      previewAfterOpen = replacing && !next.preview && !next.preview_unavailable;
      if (next.preview || replacing || extra.part != null || extra.select_last) showPreview(next.preview || null);
      status(dirty() ? t[27] : "");
    }
  } catch (error) {
    status((extra.paragraph_sort || extra.paragraph_move) && /invalid_part|text_style_boundary/.test(error.message) ?
      (extra.paragraph_move ? moveLabels[4] : sortLabels[5]) : error instanceof SyntaxError ? t[26] : error.message);
    return false;
  }
  finally { busy = false; enable(); }
  if (previewAfterOpen) operation("page",{preview:true,page:1});
  return true;
}
function officeCanFind() {
  return !!(view && host && !busy && !modal.open);
}
const findOptions=$("office-find").querySelector("input[type=checkbox]").closest("div");
Object.assign(findOptions.style,{display:"flex",flexWrap:"wrap",gap:"6px 12px"});
function documentFindOption(id,labels) {
  const option=makeElement("input"), label=makeElement("label");
  option.type="checkbox";
  option.id=id;
  option.onchange=clearFindResults;
  label.append(option,labels[locale] || labels.en);
  findOptions.append(label);
  return option;
}
const widthOption=documentFindOption("ignore-width",{
  zh:"忽略英數符號全半形",ja:"英数字・記号の全半角を無視",ko:"영숫자 및 기호 전각·반각 무시",en:"Ignore ASCII width"
});
const spaceOption=documentFindOption("flexible-spaces",{
  zh:"彈性空白",ja:"連続する空白を同一視",ko:"연속 공백 구분 안 함",en:"Flexible spaces"
});
async function officeSearchPage(search) {
  if (widthOption.checked) search.ignore_width = true;
  if (spaceOption.checked) search.flexible_spaces = true;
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
    $("setup").hidden = !!(["docx","pptx","python3","calc","pdf"].every(key => available[key] !== false) && available.docx && available.pptx);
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
$("preview").onclick = () => operation("page",{preview:true,page:visiblePage?.page || (view.format === "pptx" ? view.part : 1)},null,true);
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
bindOfficeInstaller(false);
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
// 縮圖沿用放映的頁面渲染。僅保留可見範圍附近的縮圖，切換文件時丟棄舊回覆。
function installDeck() {
  const [slides,outline,normal,sorter,draftLabel,empty,play]=({
    zh:["投影片","大綱","標準模式","投影片瀏覽","文字草稿","按一下以編輯文字","從目前投影片放映"],
    ja:["スライド","アウトライン","標準","スライド一覧","テキスト下書き","クリックして編集","現在のスライドから"],
    ko:["슬라이드","개요","기본","여러 슬라이드","텍스트 초안","클릭하여 편집","현재 슬라이드부터"]
  })[locale] || ["Slides","Outline","Normal","Slide sorter","Text draft","Click to edit","From current slide"];
  const main=document.querySelector("main"), rail=makeElement("aside"), list=makeElement("div");
  rail.id="slide-rail";
  list.id="slide-list";
  aria(list,"label",slides);
  main.prepend(rail);
  const draftPage=makeElement("div");
  draftPage.id="slide-draft";
  draftPage.hidden=true;
  aria(draftPage,"label",draftLabel);
  $("paper").after(draftPage);
  const action=(id,text,fn)=>{
    const b=makeElement("button");
    b.type="button";
    b.id=id;
    b.textContent=text;
    b.onclick=fn;
    return b;
  };
  const toggle=action("slide-outline",outline,()=>{
    rail.classList.toggle("outline");
    aria(toggle,"pressed",rail.classList.contains("outline"));
    schedule();
  });
  const browse=action("slide-sorter",sorter,()=>mode(!main.classList.contains("sorting")));
  const start=action("slide-play","▷ "+play,()=>$("show-current").click());
  const [selectLabel,firstLabel,lastLabel,clearLabel]=({
    zh:["多選","移至最前","移至最後","清除選取"],
    ja:["複数選択","先頭に移動","末尾に移動","選択解除"],
    ko:["다중 선택","맨 앞으로","맨 뒤로","선택 해제"]
  })[locale] || ["Select multiple","Move to start","Move to end","Clear selection"];
  const tools=makeElement("div"), picked=new Set();
  tools.id="slide-selection";
  let anchor=0, multi=false;
  const select=action("slide-multi",selectLabel,()=>selection(!multi));
  const first=action("slide-first",firstLabel,()=>movePicked(1));
  const last=action("slide-last",lastLabel,()=>movePicked(view.parts-picked.size+1));
  const clear=action("slide-clear",clearLabel,()=>selection(false));
  const steps=({zh:["前移一頁","後移一頁"],ja:["1枚前へ","1枚後ろへ"],ko:["한 장 앞으로","한 장 뒤로"]})[locale] || ["Move up one","Move down one"];
  const up=action("slide-step-up",steps[0],()=>stepPicked("up"));
  const down=action("slide-step-down",steps[1],()=>stepPicked("down"));
  const reverseLabel=({zh:"反轉所選",ja:"選択を逆順に",ko:"선택 순서 뒤집기"})[locale] || "Reverse selected";
  const reverse=action("slide-step-reverse",reverseLabel,()=>stepPicked("reverse"));
  const sortSelected=titleSortButtons.map((button,i)=>{
    const direction=i?"title_desc":"title_asc";
    const item=action("slide-step-"+direction,button.textContent,()=>stepPicked(direction));
    item.title=item.ariaLabel=button.title;
    return item;
  });
  tools.append(select,up,down,first,last,reverse,...sortSelected,clear);
  rail.append(toggle,tools,list);
  function controls(){
    select.disabled=busy || !view || view.parts<2;
    aria(select,"pressed",multi);
    select.textContent=selectLabel+(picked.size?" · "+picked.size:"");
    clear.disabled=busy || !picked.size;
    first.disabled=last.disabled=clear.disabled || picked.size===view?.parts;
    const blocked=first.disabled || picked.size>10000;
    up.disabled=blocked || !Array.from(picked).some(n=>n>1 && !picked.has(n-1));
    down.disabled=blocked || !Array.from(picked).some(n=>n<view.parts && !picked.has(n+1));
    reverse.disabled=select.disabled || picked.size<2 || picked.size>10000;
    for(const b of sortSelected) b.disabled=reverse.disabled;
    for(const b of [up,down,first,last,reverse,...sortSelected,clear]) b.hidden=!multi;
  }
  function selection(on){
    for(const n of picked) list.children[n-1]?.removeAttribute("aria-pressed");
    picked.clear();
    anchor=0;
    multi=on;
    controls();
  }
  function pick(n,range){
    multi=true;
    if(range){
      anchor ||= view.part;
      for(let i=Math.min(n,anchor);i<=Math.max(n,anchor);i++){
        picked.add(i);
        aria(list.children[i-1],"pressed",true);
      }
    }else{
      anchor=n;
      if(picked.delete(n)) list.children[n-1].removeAttribute("aria-pressed");
      else { picked.add(n); aria(list.children[n-1],"pressed",true); }
    }
    controls();
  }
  async function stepPicked(direction){
    if(busy || !view || ({up,down,reverse,title_asc:sortSelected[0],title_desc:sortSelected[1]})[direction].disabled || !canArrangeSlides()) return;
    const pages=Array.from(picked).sort((a,b)=>a-b);
    // 頁碼隨排列變動，以原檔頁碼追蹤同一批縮圖。
    const original=new Set(pages.map(n=>slideOrder?.[n-1] ?? n));
    const part=direction==="up"?Math.max(1,pages[0]-1):direction==="down"?pages[0]+1:pages[0];
    const request={slide_step:{pages,direction},part,page:part,offset:0,preview:true};
    if(!await operation("page",request) || !main.classList.contains("sorting")) return;
    multi=true;
    for(let n=1;n<=view.parts;n++){
      if(!original.has(slideOrder?.[n-1] ?? n)) continue;
      picked.add(n);
      aria(list.children[n-1],"pressed",true);
    }
    anchor=part;
    controls();
    list.children[part-1].focus();
  }
  async function movePicked(part){
    if(!picked.size || busy || !view || !canArrangeSlides()) return;
    // 依目前頁序取出選取項，索引仍指向原始檔的頁碼。
    const group=[],rest=[];
    for(let n=1;n<=view.parts;n++) (picked.has(n)?group:rest).push(slideOrder?.[n-1] ?? n);
    const order=rest.slice(0,part-1).concat(group,rest.slice(part-1));
    if(order.every((item,i)=>item===(slideOrder?.[i] ?? i+1))) return;
    if(await operation("page",{slide_order:order,part,page:part,offset:0,preview:true}) && main.classList.contains("sorting")){
      pick(part,false);
      if(group.length>1) pick(part+group.length-1,true);
      list.children[part-1].focus();
    }
  }
  $("view-tools").prepend(browse);
  document.querySelector(".office-title-row").append(start);
  const queue=new Set();
  let timer,generation=0,dragFrom;
  function mode(sort){
    if(!sort) selection(false);
    main.classList.toggle("sorting",sort);
    browse.textContent=sort?normal:sorter;
    aria(browse,"pressed",sort);
    list.querySelector("[aria-current=true]")?.scrollIntoView({block:"nearest"});
    schedule();
  }
  function jump(n){
    if(busy || !view) return;
    mode(false);
    if(n!==view.part) previewPage(n);
    else editor.focus();
  }
  listen(list,"keydown",event=>{
    if (!view || busy || event.altKey || event.metaKey || event.ctrlKey) return;
    const n=Number(event.target.closest("button")?.value);
    const next={ArrowUp:n-1,ArrowDown:n+1,Home:1,End:view.parts}[event.key];
    if(!next || next>view.parts) return;
    event.preventDefault();
    list.children[next-1].focus();
    if(!main.classList.contains("sorting")) jump(next);
  });
  listen(list,"click",event=>{
    const b=event.target.closest("button");
    if(!b || busy || !view) return;
    if(main.classList.contains("sorting") && (multi || event.ctrlKey || event.metaKey || event.shiftKey))
      pick(Number(b.value),event.shiftKey);
    else jump(Number(b.value));
  });
  listen(list,"dragstart",event=>{
    dragFrom=Number(event.target.closest("button")?.value);
    event.dataTransfer.setData("text/plain",String(dragFrom));
    event.dataTransfer.effectAllowed="move";
  });
  listen(list,"dragend",()=>{dragFrom=null;});
  listen(list,"dragover",event=>{if(dragFrom) event.preventDefault();});
  listen(list,"drop",event=>{
    event.preventDefault();
    const to=Number(event.target.closest("button")?.value);
    if(!dragFrom || !to || dragFrom===to || !view || busy) return;
    if(picked.has(dragFrom)){
      if(!picked.has(to)){
        // 往後拖曳時放在目標之後，往前拖曳時放在目標之前。
        let part=to+Number(to>dragFrom);
        for(const n of picked) if(n<to) part--;
        movePicked(part);
      }
    }else reorderSlides("move",dragFrom,to);
    dragFrom=null;
  });
  // 近三頁保留完整編輯預讀。遠頁縮圖的尺寸納入快取鍵，避免編輯與放映誤用。
  function railRequest(page){
    const extra={preview:true,page,part:page,offset:0};
    const key=payload(extra);
    if(!available.preview_max_edge || Math.abs(view.part-page)<=3 ||
       pageReads.has(key) || pageFlights.has(key)) return {extra,key};
    extra.preview_max_edge=256;
    return {extra,key:payload(extra)};
  }
  function thumbnail(b,preview){
    if(!preview?.png || preview.page!==Number(b.value)) return;
    const img=new Image();
    img.alt="";
    img.draggable=false;
    img.src="data:image/png;base64,"+preview.png;
    b.firstElementChild.replaceChildren(img);
    b.firstElementChild.style.aspectRatio=preview.width+" / "+preview.height;
    b.dataset.ready="1";
  }
  function schedule(){
    clearTimeout(timer);
    timer=setTimeout(load,400);
  }
  const observer=new IntersectionObserver(entries=>{
    for(const e of entries){
      const b=e.target;
      if(e.isIntersecting && b.isConnected){
        queue.add(b);
        // 原本的延遲只用於向引擎請求缺頁，命中快取就能直接畫出。
        const page=Number(b.value);
        if(!b.dataset.ready && view?.format==="pptx" && view.part!==page){
          const raw=pageReads.get(railRequest(page).key);
          if(raw) paintThumbnail(b,parse(raw));
        }
      }else {
        queue.delete(b);
        b.querySelector("img")?.remove();
        delete b.dataset.ready;
      }
    }
    schedule();
  },{root:list,rootMargin:"120px"});
  function paintThumbnail(b,result){
    if(result?.blocks) b.lastElementChild.textContent=result.blocks.find(item=>item.text.trim())?.text.slice(0,120) || slides+" "+b.value;
    thumbnail(b,result?.preview);
  }
  let pending=false;
  async function load(){
    if(pending || !view || view.format!=="pptx" || document.hidden) return;
    if(busy || document.querySelector("dialog[open]")) return;
    const nodes=[...queue].filter(node=>node.isConnected && !node.dataset.ready && Number(node.value)!==view.part);
    if(!nodes.length) return;
    const version=generation;
    let fetched=false;
    pending=true;
    try {
      while(nodes.length && !busy && version===generation && !document.hidden && !document.querySelector("dialog[open]")){
        const b=nodes.shift(), page=Number(b.value);
        if(!queue.has(b) || view?.part===page) continue;
        const {extra,key}=railRequest(page);
        // 先畫出同批命中的縮圖，下一批留給閒置時段。
        if(!pageReads.has(key)){
          if(fetched) break;
          fetched=true;
        }
        try {
          const nearby=nodes.slice(0,3).map(node=>Number(node.value))
            .filter(n=>!available.preview_max_edge || (Math.abs(view.part-n)>3)===!!extra.preview_max_edge);
          const result=parse(await readPage(extra,false,nearby,key));
          if(version!==generation || !queue.has(b) || view?.part===page) continue;
          paintThumbnail(b,result);
          if(!b.dataset.ready) b.dataset.ready="error";
        } catch {
          if(version===generation) b.dataset.ready="error";
        }
      }
    } finally {pending=false;schedule();}
  }
  listen(document,"visibilitychange",schedule);
  listen(document,"close",schedule,true);
  function reset(){
    selection(false);
    generation++;
    dragFrom=null;
    queue.clear();
    observer.disconnect();
    list.replaceChildren();
  }
  function refreshRail(){
    const active=view?.format==="pptx";
    main.classList.toggle("deck",active);
    rail.hidden=browse.hidden=start.hidden=!active;
    if(!active){reset();mode(false);redraw();return;}
    if(list.childElementCount!==view.parts){
      reset();
      for(let n=1;n<=view.parts;n++){
        const b=makeElement("button");
        b.type="button";
        b.draggable=true;
        b.value=String(n);
        aria(b,"label",slides+" "+n);
        b.append(makeElement("span"),makeElement("small"));
        b.lastElementChild.textContent=slides+" "+n;
        list.append(b);
        observer.observe(b);
      }
    }
    const previous=list.querySelector("[aria-current=true]");
    previous?.removeAttribute("aria-current");
    const b=list.children[view.part-1];
    aria(b,"current",true);
    if(b!==previous) b.scrollIntoView({block:"nearest"});
    redraw();
    schedule();
  }
  function redraw(typingOnly=false){
    draftPage.hidden=!view || !!visiblePage;
    if(!view) return;
    const value=(item,i)=>i===block.selectedIndex?editor.value:item.text;
    if(view.format==="pptx"){
      const b=list.children[view.part-1];
      if(!b) return;
      const title=view.blocks.map(value).find(s=>s.trim())?.slice(0,120) || slides+" "+view.part;
      b.lastElementChild.textContent=title;
      if(visiblePage){thumbnail(b,visiblePage);return;}
      b.firstElementChild.textContent=title;
      delete b.dataset.ready;
    }else if(visiblePage) return;
    function updateLine(line,item,i){
      const source=i===block.selectedIndex?draft:item;
      if(source.marks?.length && source.text===value(item,i)) line.replaceChildren(formattedText(source));
      else line.textContent=value(item,i)||empty;
    }
    // 連續輸入只更新當前段落，保留其餘段落的排版及事件。
    const index=block.selectedIndex, current=draftPage.children[index];
    if(typingOnly===true && current?.getAttribute("aria-current")==="true" &&
       draftPage.childElementCount===view.blocks.length){
      updateLine(current,view.blocks[index],index);
      return;
    }
    draftPage.replaceChildren(...view.blocks.map((item,i)=>{
      const line=makeElement("button");
      updateLine(line,item,i);
      if(i===block.selectedIndex) aria(line,"current",true);
      line.disabled=!item.editable;
      if(["left","center","right","justify"].includes(item.alignment)) line.style.textAlign=item.alignment;
      line.onclick=()=>{
        if(busy || !commit()) return;
        block.selectedIndex=i;
        showBlock();
        redraw();
        editor.focus();
      };
      return line;
    }));
  }
  listen($("paper"),"dblclick",()=>{if(view?.format==="pptx") editor.focus();});
  listen(document,"keydown",event=>{
    if(event.key==="Escape" && main.classList.contains("sorting") && !document.querySelector("dialog[open]")) mode(false);
  });
  listen(editor,"input",()=>redraw(true));
  listen(block,"change",redraw);
  refreshRail();
  return {reset,refreshRail,redraw,sync(){
    controls();
    start.disabled=busy || !view;
    if(!busy && view?.format==="pptx") schedule();
  }};
}
// 使用投影片原生座標保存位置。拖曳時只更新外框，放開後重新產生一次預覽。
const objectPositions=new Map();
const objectLayers=new Map();
async function applyLayers(part,id,ids){
  if(busy) return false;
  const previous=objectLayers.get(part);
  function set(value){
    if(value) objectLayers.set(part,value);
    else objectLayers.delete(part);
  }
  set(ids);
  if(objectLayers.size>256 || !requestFits() ||
      !await operation("page",{part,page:part,preview:true,offset:view.part===part?view.offset:0})){
    set(previous);
    title();
    return false;
  }
  objectFormat.select(String(id));
  return true;
}
// 文字方塊和移動共用同一筆草稿，避免拖曳時再新增一次物件。
const shapeLabels=({
  zh:"圖案|填滿色彩|在投影片上按一下或拖曳以繪製圖案，Esc 取消。|矩形|圓角矩形|橢圓形|三角形|菱形|向右箭號|五角星形",
  ja:"図形|塗りつぶし|クリックまたはドラッグで描画。Esc でキャンセル。|長方形|角丸四角形|楕円|三角形|ひし形|右矢印|星形",
  ko:"도형|채우기 색|클릭하거나 드래그하여 그리세요. Esc로 취소합니다.|직사각형|둥근 사각형|타원|삼각형|마름모|오른쪽 화살표|별"
}[locale] || "Shapes|Fill color|Click or drag to draw a shape. Esc cancels.|Rectangle|Rounded Rectangle|Oval|Triangle|Diamond|Right Arrow|Star").split("|");
const boxLabels=({
  zh:["文字方塊","在投影片上按一下或拖曳以放置文字方塊，Esc 取消。","請輸入單行文字（最多 8192 位元組）。","此頁無法再加入文字方塊。"],
  ja:["テキスト ボックス","クリックまたはドラッグで配置。Esc でキャンセル。","1 行のテキストを入力してください（8192 バイト以内）。","このページに追加できません。"],
  ko:["텍스트 상자","클릭하거나 드래그하여 배치하세요. Esc로 취소합니다.","한 줄로 입력하세요(최대 8192바이트).","이 페이지에 추가할 수 없습니다."]
})[locale] || ["Text Box","Click or drag on the slide to place text. Esc cancels.","Enter one line of text (up to 8192 bytes).","Cannot add another text box on this slide."];

async function changeSlideShape(box,adding){
  const key=box.part+":"+box.id;
  const previous=objectPositions.get(key);
  if(busy || !!previous===adding) return false;
  if(adding) objectPositions.set(key,{original:null,current:box});
  else objectPositions.delete(key);
  const fits=objectPositions.size<=256 && requestFits();
  if(!fits || !await operation("page",{part:box.part,page:box.part,offset:0,preview:true})){
    if(previous) objectPositions.set(key,previous);
    else objectPositions.delete(key);
    if(!fits) status(t[26]);
    title();
    return false;
  }
  if(adding) await selectObjectText(box.id,false);
  return true;
}

async function selectObjectText(id,focus){
  const shape=view.slide_geometry?.objects.find(item=>item.id===id);
  if(!shape?.text_index || busy || !commit()) return;
  const prefix="slide/"+view.part+"/"+shape.text_index+"/";
  const locate=()=>view.blocks.findIndex(item=>item.id.startsWith(prefix));
  let target=locate();
  if(target<0 && Number.isInteger(shape.text_offset) && shape.text_offset<=100000){
    if(!await operation("page",{offset:shape.text_offset})) return;
    target=locate();
  }
  if(target<0) return;
  block.selectedIndex=target;
  showBlock();
  if(focus) editor.focus();
}

function enterBoxText(rect){
  const modal=makeElement("dialog"),form=makeElement("form"),field=makeElement("input");
  modal.id="box-entry";
  aria(modal,"label",boxLabels[0]);
  field.required=true;
  field.placeholder=boxLabels[0];
  aria(field,"label",boxLabels[0]);
  const cancel=makeElement("button"),add=makeElement("button");
  cancel.textContent=t[21];
  cancel.type="button";
  cancel.onclick=()=>modal.close();
  add.textContent=$("insert-tab").textContent;
  add.className="primary";
  field.oninput=()=>field.setCustomValidity("");
  form.append(field,cancel,add);
  modal.append(form);
  document.body.append(modal);
  modal.onclose=()=>modal.remove();
  form.onsubmit=async event=>{
    event.preventDefault();
    if(!field.value.trim() || !validBlockText(field.value)){
      field.setCustomValidity(boxLabels[2]);
      field.reportValidity();
      return;
    }
    const box={...rect,insert_text:field.value};
    modal.close();
    await addSlideShape(box);
  };
  modal.showModal();
  field.focus();
}

async function addSlideShape(box){
  if(await changeSlideShape(box,true)){
    editHistory.record({box});
    historyButtons();
    $("slide-objects")?.querySelector('[data-object="'+box.id+'"]')?.focus({preventScroll:true});
  }
}

async function beginBox(shape=null){
  const hint=shape?shapeLabels[2]:boxLabels[1];
  if(view?.format!=="pptx" || busy) return;
  if($("box-placement")) return $("box-placement").blur();
  if(!commit()) return;
  if(!visiblePage && !await operation("page",{page:view.part,preview:true})) return;
  const geometry=view.slide_geometry,part=view.part;
  if(!geometry?.next_id || visiblePage?.page!==part){status(boxLabels[3]);return;}
  const area=makeElement("div"),outline=makeElement("span");
  area.tabIndex=0;
  area.id="box-placement";
  aria(area,"label",hint);
  area.append(outline);
  $("paper").append(area);
  area.focus({preventScroll:true});
  status(hint);
  const finish=rect=>{
    area.onblur=null;
    area.remove();
    status(dirty()?t[27]:"");
    if(!rect || busy || view.part!==part) return;
    const box={part,id:geometry.next_id,...rect};
    if(shape) addSlideShape({...box,...shape});
    else enterBoxText(box);
  };
  const {width,height}=geometry;
  const rectangle=(x,y,w,h)=>({
    x:Math.min(x,width-w),y:Math.min(y,height-h),w,h
  });
  const side=Math.ceil(Math.min(width,height)*.22);
  const standard=(x,y)=>shape?rectangle(x,y,side,side):rectangle(x,y,Math.ceil(width*.4),Math.ceil(height*.16));
  let start;
  function point(e){
    const r=area.getBoundingClientRect();
    return {x:Math.round(width*Math.min(1,Math.max(0,(e.clientX-r.left)/r.width))),
      y:Math.round(height*Math.min(1,Math.max(0,(e.clientY-r.top)/r.height)))};
  }
  function region(e){
    const end=point(e);
    return rectangle(Math.min(start.x,end.x),Math.min(start.y,end.y),
      Math.abs(start.x-end.x),Math.abs(start.y-end.y));
  }
  area.onpointerdown=e=>{
    if(!e.isPrimary || e.button!==0) return;
    e.preventDefault();
    area.setPointerCapture(e.pointerId);
    start={...point(e),id:e.pointerId};
  };
  area.onpointermove=e=>{
    if(start?.id!==e.pointerId) return;
    const r=region(e);
    outline.style.cssText="left:"+100*r.x/width+"%;top:"+100*r.y/height+"%;width:"+100*r.w/width+"%;height:"+100*r.h/height+"%";
  };
  area.onpointerup=e=>{
    if(start?.id!==e.pointerId) return;
    const r=region(e);
    finish(r.w<width*.02 || r.h<height*.02?standard(start.x,start.y):r);
  };
  area.onpointercancel=()=>finish();
  area.onblur=()=>{if(area.isConnected) finish();};
  area.onkeydown=e=>{
    if(e.key==="Escape") finish();
    if(e.key==="Enter"){e.preventDefault();finish(standard(Math.round(width*.3),Math.round(height*.42)));}
  };
}

function samePosition(a,b){
  return ["x","y","w","h"].every(k=>a[k]===b[k]);
}
async function positionObject(before,after,record=true){
  const from=[].concat(before),to=[].concat(after);
  if(busy || !to.length || to.every((r,i)=>samePosition(from[i],r))) return false;
  const page=to[0].part;
  // 一組物件只要求一次預覽，失敗時連同新增圖案的內容一起還原。
  const saved=new Map(objectPositions);
  for(const [i,rect] of to.entries()){
    const key=page+":"+rect.id;
    const previous=objectPositions.get(key);
    const original=previous?previous.original:from[i];
    if(original && samePosition(original,rect)) objectPositions.delete(key);
    else objectPositions.set(key,{original,current:original?rect:{...previous.current,...rect}});
  }
  const fits=objectPositions.size<=256 && requestFits();
  if(!fits || !await operation("page",{part:page,page,preview:true,offset:page===view.part?view.offset:0})){
    objectPositions.clear();
    for(const [key,value] of saved) objectPositions.set(key,value);
    title();
    if(!fits) status(t[26]);
    return false;
  }
  if(to.length>1) objectFormat.restore(to);
  if(record) editHistory.record({position:true,before,after,batchSize:to.length*128});
  historyButtons();
  return true;
}
// 數值欄以公分顯示。未修改的軸保留原始 EMU，避免重複套用時出現捨入誤差。
function installObjectFormat(){
  const [caption,choose,align,size,apply,invalid,...labels]=({
    zh:"物件格式|選取物件|對齊投影片|位置及大小（公分）|套用|請輸入投影片範圍內的位置及大小。|靠左|水平置中|靠右|靠上|垂直置中|靠下|水平位置|垂直位置|寬度|高度",
    ja:"オブジェクトの書式|オブジェクトの選択|スライドに配置|位置とサイズ (cm)|適用|スライド内に収まる値を入力してください。|左揃え|左右中央揃え|右揃え|上揃え|上下中央揃え|下揃え|横位置|縦位置|幅|高さ",
    ko:"개체 서식|개체 선택|슬라이드에 맞춤|위치 및 크기 (cm)|적용|슬라이드 안에 들어가는 값을 입력하세요.|왼쪽|가로 가운데|오른쪽|위쪽|세로 가운데|아래쪽|가로 위치|세로 위치|너비|높이"
  }[locale] || "Object Format|Select object|Align to slide|Position and size (cm)|Apply|Enter a position and size within the slide.|Align left|Center horizontally|Align right|Align top|Center vertically|Align bottom|Horizontal position|Vertical position|Width|Height").split("|");
  const tab=makeElement("button"), panel=makeElement("div"), picker=makeElement("select");
  tab.id="object-tab";
  tab.className="office-tab";
  tab.role="tab";
  tab.textContent=caption;
  panel.id="object-tools";
  panel.className="office-tools";
  panel.role="tabpanel";
  aria(tab,"controls",panel.id);
  aria(panel,"labelledby",tab.id);
  $("view-tab").after(tab);
  $("view-tools").after(panel);
  picker.id="object-picker";
  aria(picker,"label",choose);
  panel.append(picker);
  function group(text){
    const node=makeElement("div");
    node.className="ribbon-group";
    node.dataset.caption=text;
    node.role="group";
    aria(node,"label",text);
    panel.append(node);
    return node;
  }
  const commands=group(align), dimensions=group(size);
  const unit=360000;
  const display=n=>String(+(n/unit).toFixed(2) || n/unit);
  let target=null, geometry=null, resized=null;
  const fields={};
  const actions=[];
  const [order,...directions]=({
    zh:"排列|移到最前面|上移一層|下移一層|移到最後面",
    ja:"配置|最前面へ移動|前面へ移動|背面へ移動|最背面へ移動",
    ko:"정렬|맨 앞으로 가져오기|앞으로 가져오기|뒤로 보내기|맨 뒤로 보내기"
  }[locale] || "Arrange|Bring to Front|Bring Forward|Send Backward|Send to Back").split("|");
  const stack=group(order);
  dimensions.before(stack);
  const layerButtons=["front","forward","backward","back"].map((name,i)=>{
    const button=makeElement("button");
    button.id="layer-"+name;
    button.title=directions[i];
    aria(button,"label",button.title);
    button.textContent=["⤒","↑","↓","⤓"][i];
    button.onclick=async()=>{
      if(!target || busy) return;
      const part=view.part,id=target.id;
      const before=objectLayers.get(part);
      const after=geometry.objects.map(item=>item.id);
      const at=after.indexOf(id), to=[after.length-1,at+1,at-1,0][i];
      if(at<0 || at===to || to<0 || to>=after.length) return;
      after.splice(at,1);
      after.splice(to,0,id);
      if(await applyLayers(part,id,after)){
        editHistory.record({layers:true,part,id,before,after});
        historyButtons();
      }
    };
    stack.append(button);
    return button;
  });
  const [multiText,selectionText,horizontal,vertical,noSpace]=({
    zh:"多選|對齊選取物件|水平等距|垂直等距|選取範圍不足，請先將最外側物件移遠。",
    ja:"複数選択|選択範囲に揃える|左右に均等配置|上下に均等配置|間隔が足りません。両端の物を離してください。",
    ko:"다중 선택|선택한 개체에 맞춤|가로 간격 동일하게|세로 간격 동일하게|양 끝 개체를 더 멀리 이동하세요."
  }[locale] || "Multi-select|Align selected objects|Distribute horizontally|Distribute vertically|Move the outer objects farther apart to make room.").split("|");
  const picked=new Set(), multi=makeElement("button"), distribution=[];
  let collecting=false;
  multi.id="object-multi";
  multi.onclick=()=>{
    collecting=!collecting;
    if(!collecting) select(picker.value);
    else update();
  };
  picker.after(multi);
  const [matchTitle,matchWidth,matchHeight,matchBoth,aspectError]=({
    zh:"依首選物件調整|等寬|等高|相同大小|圖片已鎖定比例，請只統一寬度或高度。",
    ja:"最初の選択に合わせる|幅を揃える|高さを揃える|サイズを揃える|縦横比が固定されています。幅か高さを選んでください。",
    ko:"첫 선택 개체 기준|너비 맞춤|높이 맞춤|크기 맞춤|비율이 고정되어 있습니다. 너비 또는 높이만 맞추세요."
  }[locale] || "Match first selection|Same width|Same height|Same size|Aspect ratio locked. Match width or height only.").split("|");
  const [arrangement,swap,cycle]=({
    zh:"排列選取物件|交換位置|依選取順序輪換位置",
    ja:"選択したオブジェクトの配置|位置を交換|選択順に位置を入れ替え",
    ko:"선택 개체 정렬|위치 바꾸기|선택 순서대로 위치 바꾸기"
  }[locale] || "Arrange selection|Swap positions|Cycle positions in selection order").split("|");
  const match=makeElement("select");
  match.id="object-match";
  aria(match,"label",arrangement);
  match.add(new Option(arrangement,""));
  match.options[0].disabled=true;
  const exchange=new Option(swap,"swap");
  match.add(exchange);
  const mirrors=makeElement("optgroup");
  const [mirrorTitle,...mirrorLabels]=({
    zh:"鏡射位置，保留內容方向|左右鏡射位置|上下鏡射位置|雙軸鏡射位置",
    ja:"内容の向きを維持して配置を反転|配置を左右反転|配置を上下反転|配置を上下左右反転",
    ko:"내용 방향을 유지하고 위치 반전|위치 좌우 반전|위치 상하 반전|위치 상하좌우 반전"
  }[locale] || "Mirror positions without flipping content|Mirror left to right|Mirror top to bottom|Mirror both axes").split("|");
  mirrors.label=mirrorTitle;
  for(const [i,axis] of ["x","y","both"].entries())
    mirrors.append(new Option(mirrorLabels[i],"mirror-"+axis));
  match.append(mirrors);
  const [gridTitle,rowLabel,columnLabel,columnCount,gridError]=({
    zh:"依選取順序排成格線|單列|單欄|% 欄|物件超出投影片，請調整欄數或縮小物件。",
    ja:"選択順にグリッド配置|横一列|縦一列|% 列|スライドに収まりません。列数やサイズを調整してください。",
    ko:"선택 순서대로 격자 배치|한 행|한 열|%열|슬라이드에 맞게 열 수나 개체 크기를 조정하세요."
  }[locale] || "Grid in selection order|Single row|Single column|% columns|Adjust the column count or object sizes to fit the slide.").split("|");
  const grid=makeElement("optgroup");
  grid.label=gridTitle;
  match.append(grid);
  let gridSize=0;
  function gridOptions(n){
    if(n===gridSize || n<2)return;
    gridSize=n;
    grid.replaceChildren(new Option(rowLabel,"grid-"+n),new Option(columnLabel,"grid-1"));
    for(let i=2;i<n;i++)grid.append(new Option(columnCount.replace("%",i),"grid-"+i));
  }
  // 各欄、列取最大的尺寸；盡量保留原範圍及 2 mm 間距，空間不足時先縮小間距。
  function gridAxis(rects,axis,size,limit,slot,spacing){
    const widths=[];
    let low=limit,high=0;
    rects.forEach((r,i)=>{
      const j=slot(i);
      widths[j]=Math.max(widths[j]||0,r[size]);
      low=Math.min(low,r[axis]);
      high=Math.max(high,r[axis]+r[size]);
    });
    const required=widths.reduce((a,b)=>a+b,0);
    if(required>limit)return null;
    const count=widths.length-1;
    const span=spacing===null
      ? (count?Math.min(limit,Math.max(high-low,required+count*72000)):required)
      : required+count*spacing;
    if(span>limit)return null;
    let origin=Math.max(0,Math.min(limit-span,Math.round((low+high-span)/2)));
    const offsets=widths.map((width,i)=>{
      const start=origin+(count?Math.round(i*(span-required)/count):0);
      origin+=width;
      return start;
    });
    return rects.map((r,i)=>offsets[slot(i)]+Math.round((widths[slot(i)]-r[size])/2));
  }
  const [placeTitle,centerBoth]=({
    zh:"整組對齊投影片|整組置中",
    ja:"選択全体をスライドに配置|上下左右中央揃え",
    ko:"선택 영역을 슬라이드에 맞춤|정중앙에 배치"
  }[locale] || "Align selection to slide|Center on slide").split("|");
  const placement=makeElement("optgroup");
  placement.label=placeTitle;
  const anchors=new Map([
    ["slide-center",[1,1]],["slide-left",[0,null]],["slide-horizontal",[1,null]],
    ["slide-right",[2,null]],["slide-top",[null,0]],["slide-vertical",[null,1]],["slide-bottom",[null,2]],
    ["slide-top-left",[0,0]],["slide-top-right",[2,0]],
    ["slide-bottom-left",[0,2]],["slide-bottom-right",[2,2]]
  ]);
  const corners=({
    zh:"左上角|右上角|左下角|右下角",
    ja:"左上|右上|左下|右下",
    ko:"왼쪽 위|오른쪽 위|왼쪽 아래|오른쪽 아래"
  }[locale]||"Top left|Top right|Bottom left|Bottom right").split("|");
  const choices=[centerBoth,...labels.slice(0,6),...corners];
  for(const [i,key] of [...anchors.keys()].entries()) placement.append(new Option(choices[i],key));
  match.append(placement);
  const spread=makeElement("optgroup");
  spread.label=({zh:"整頁等距（含兩端留白）",ja:"スライド全体に均等配置（両端の余白を含む）",ko:"슬라이드 전체에 균등 배치 (양쪽 여백 포함)"})[locale]||"Distribute across slide including margins";
  spread.append(new Option(horizontal,"spread-x"),new Option(vertical,"spread-y"));
  match.append(spread);
  const sizes=makeElement("optgroup");
  sizes.label=matchTitle;
  match.append(sizes);
  for(const [i,label] of [matchWidth,matchHeight,matchBoth].entries())
    sizes.append(new Option(label,["w","h","both"][i]));
  match.value="";
  const [gapLabel,autoGap,gapError]=({
    zh:"格線間距 (mm)|自動|格線超出投影片，請縮小間距或調整欄數。",
    ja:"グリッド間隔 (mm)|自動|間隔を狭めるか列数を調整してください。",
    ko:"격자 간격 (mm)|자동|간격을 줄이거나 열 수를 조정하세요."
  }[locale] || "Grid gap (mm)|Auto|Reduce the gap or adjust the column count to fit the slide.").split("|");
  const [columnTitle,rowTitle,splitTitle,joinTitle]=({
    zh:"欄距 (mm)|列距 (mm)|分別設定|統一間距",
    ja:"列間隔 (mm)|行間隔 (mm)|個別設定|間隔を統一",
    ko:"열 간격 (mm)|행 간격 (mm)|개별 설정|간격 통일"
  }[locale] || "Column gap (mm)|Row gap (mm)|Separate gaps|Link gaps").split("|");
  function gapControl(id,title){
    const field=makeElement("label"),input=makeElement("input");
    Object.assign(input,{id,type:"number",min:"0",step:"any",max:String(4294967295/36000),placeholder:autoGap});
    field.append(title,input);
    return {field,input};
  }
  const column=gapControl("object-grid-gap",gapLabel);
  const row=gapControl("object-grid-row-gap",rowTitle);
  const split=makeElement("button");
  split.id="object-grid-split";
  split.type="button";
  let separate=false;
  split.onclick=()=>{
    separate=!separate;
    if(separate)row.input.value=column.input.value;
    update();
  };
  commands.after(match,column.field,row.field,split);
  match.onchange=()=>{
    const key=match.value;
    match.value="";
    if(!key || busy || picked.size<2) return;
    const before=selection(), after=[];
    if(before.length!==picked.size) return;
    if(key.startsWith("spread-")) return arrange(key.slice(7),4);
    if(key.startsWith("mirror-")){
      const axis=key.slice(7);
      const moved=before.map(r=>({...r}));
      for(const [coord,size] of [["x","w"],["y","h"]]){
        if(axis!==coord && axis!=="both") continue;
        const low=Math.min(...before.map(r=>r[coord]));
        const high=Math.max(...before.map(r=>r[coord]+r[size]));
        for(const r of moved) r[coord]=low+high-r[coord]-r[size];
      }
      return positionObject(before,moved);
    }
    if(key.startsWith("grid-")){
      if(!column.input.reportValidity() || (separate && !row.input.reportValidity()))return;
      const gap=control=>control.input.value===""?null:Math.round(control.input.valueAsNumber*36000);
      const dx=gap(column),dy=separate?gap(row):dx;
      const columns=Number(key.slice(5));
      const xs=gridAxis(before,"x","w",geometry.width,i=>i%columns,dx);
      const ys=gridAxis(before,"y","h",geometry.height,i=>Math.floor(i/columns),dy);
      if(!xs || !ys){status(dx===null && dy===null?gridError:gapError);return;}
      return positionObject(before,before.map((r,i)=>({...r,x:xs[i],y:ys[i]})));
    }
    if(anchors.has(key)){
      // 同一軸只計算一次位移，避免各物件四捨五入後間距改變。
      const [horizontal,vertical]=anchors.get(key);
      const offset=(axis,size,limit,index)=>{
        if(index===null) return 0;
        const low=Math.min(...before.map(r=>r[axis]));
        const high=Math.max(...before.map(r=>r[axis]+r[size]));
        return Math.round((limit-(high-low))*index/2)-low;
      };
      const dx=offset("x","w",geometry.width,horizontal);
      const dy=offset("y","h",geometry.height,vertical);
      for(const r of before){
        const x=r.x+dx,y=r.y+dy;
        if(x<0 || y<0 || x+r.w>geometry.width || y+r.h>geometry.height){
          status(invalid);
          return;
        }
        after.push({...r,x,y});
      }
      return positionObject(before,after);
    }
    if(key==="swap"){
      // 每個物件移到下一個選取物件的左上角，最後一個回到第一個位置。
      for(const [i,r] of before.entries()){
        const {x,y}=before[(i+1)%before.length];
        if(x<0 || y<0 || x+r.w>geometry.width || y+r.h>geometry.height){
          status(invalid);
          return;
        }
        after.push({...r,x,y});
      }
      return positionObject(before,after);
    }
    const reference=before[0];
    const locked=new Set(geometry.objects.filter(o=>o.lockAspect).map(o=>o.id));
    for(const r of before){
      let w=key==="h"?r.w:reference.w, h=key==="w"?r.h:reference.h;
      if(locked.has(r.id)){
        if(key==="w") h=Math.round(w*r.h/r.w);
        else if(key==="h") w=Math.round(h*r.w/r.h);
        else if(Math.round(w*r.h/r.w)!==h && Math.round(h*r.w/r.h)!==w){
          status(aspectError);
          return;
        }
      }
      if(w<1 || h<1 || r.x+w>geometry.width || r.y+h>geometry.height){
        status(invalid);
        return;
      }
      after.push({...r,w,h});
    }
    return positionObject(before,after);
  };
  function update(){
    const disabled=busy || !target || !picker.value;
    const grouped=picked.size>1;
    $("slide-objects")?.classList.toggle("grouped",grouped);
    gridOptions(picked.size);
    exchange.text=picked.size>2?cycle:swap;
    split.hidden=column.field.hidden=!grouped;
    split.disabled=column.input.disabled=disabled || !grouped;
    split.textContent=separate?joinTitle:splitTitle;
    column.field.firstChild.nodeValue=separate?columnTitle:gapLabel;
    row.field.hidden=!grouped || !separate;
    row.input.disabled=column.input.disabled || !separate;
    match.hidden=!grouped;
    match.disabled=disabled || !grouped;
    multi.disabled=busy || !geometry || geometry.objects.length<2;
    aria(multi,"pressed",collecting);
    multi.textContent=multiText+(grouped?" · "+picked.size:"");
    commands.dataset.caption=grouped?selectionText:align;
    aria(commands,"label",commands.dataset.caption);
    picker.disabled=busy || !geometry;
    for(const el of actions) el.disabled=disabled || (grouped && dimensions.contains(el));
    for(const b of distribution) b.disabled=disabled || picked.size<3;
    layerButtons.forEach((button,i)=>{
      button.disabled=disabled || grouped || target===geometry.objects[i<2?geometry.objects.length-1:0];
    });
  }
  function select(id,toggle=false){
    resized=null;
    if(!toggle) picked.clear();
    if(toggle && picked.has(id)) picked.delete(id);
    else if(id) picked.add(id);
    if(!picked.has(id)) id=[...picked].at(-1) || "";
    target=geometry?.objects.find(o=>String(o.id)===id);
    picker.value=target?id:"";
    for(const b of document.querySelectorAll("#slide-objects button")){
      const selected=picked.has(b.dataset.object);
      b.classList.toggle("object-selected",selected);
      aria(b,"pressed",selected);
    }
    for(const [key,input] of Object.entries(fields)){
      input.value=input.defaultValue=target?display(target[key]):"";
      input.setCustomValidity("");
    }
    update();
  }
  function reset(next){
    geometry=next;
    collecting=false;
    picker.replaceChildren(new Option(choose,""),...(next?.objects || []).map(o=>new Option(o.id+" · "+o.name,o.id)));
    select("");
  }
  picker.onchange=()=>select(picker.value,collecting && !!picker.value);
  function restore(rects){
    if(!geometry) return;
    picked.clear();
    for(const rect of rects) picked.add(String(rect.id));
    collecting=true;
    const last=String(rects.at(-1).id);
    picked.delete(last);
    select(last,true);
  }
  function selection(){
    const byId=new Map(geometry.objects.map(o=>[String(o.id),o]));
    return [...picked].map(id=>byId.get(id)).filter(Boolean)
      .map(({id,x,y,w,h})=>({part:view.part,id,x,y,w,h}));
  }
  function arrange(axis,index){
    if(busy || picked.size<2) return;
    const size=axis==="x"?"w":"h";
    const before=selection();
    if(before.length!==picked.size) return;
    const low=Math.min(...before.map(r=>r[axis]));
    const high=Math.max(...before.map(r=>r[axis]+r[size]));
    let after;
    if(index===3 || index===4){
      const whole=index===4;
      if(!whole && before.length<3) return;
      const extent=whole?(axis==="x"?geometry.width:geometry.height):high-low;
      const available=extent-before.reduce((sum,r)=>sum+r[size],0);
      if(available<0){status(whole?gridError:noSpace);return;}
      const sorted=[...before].sort((a,b)=>a[axis]-b[axis]);
      let start=whole?0:low;
      const intervals=whole?before.length+1:before.length-1;
      const positions=new Map();
      sorted.forEach((r,i)=>{
        const pos=start+Math.round(available*(whole?i+1:i)/intervals);
        start+=r[size];
        positions.set(r.id,pos);
      });
      after=before.map(r=>({...r,[axis]:positions.get(r.id)}));
    }else{
      after=before.map(r=>({...r,[axis]:low+Math.round((high-low-r[size])*index/2)}));
    }
    return positionObject(before,after);
  }
  async function move(patch){
    if(!target || busy) return;
    const {id,x,y,w,h}=target;
    const before={part:view.part,id,x,y,w,h};
    const next={...before,...patch};
    if(next.x+next.w>geometry.width || next.y+next.h>geometry.height ||
       next.w<1 || next.h<1 || next.x<0 || next.y<0){
      status(invalid);
      return;
    }
    if(samePosition(before,next) || await positionObject(before,next)) select(String(id));
  }
  for(const [i,name] of ["left","center","right","top","middle","bottom"].entries()){
    const button=makeElement("button");
    button.id="object-"+name;
    button.title=labels[i];
    aria(button,"label",button.title);
    const icon=makeElement("span");
    icon.style.setProperty("--axis",["0%","50%","100%"][i%3]);
    if(i>=3) icon.style.transform="rotate(90deg)";
    button.append(icon);
    button.onclick=()=>{
      if(!target) return;
      if(picked.size>1) return arrange(i<3?"x":"y",i%3);
      const limit=i<3?geometry.width-target.w:geometry.height-target.h;
      move({[i<3?"x":"y"]:Math.round(limit*(i%3)/2)});
    };
    commands.append(button);
    actions.push(button);
  }
  const submit=makeElement("button");
  submit.textContent=apply;
  for(const [axis,label] of [["x",horizontal],["y",vertical]]){
    const button=makeElement("button");
    button.id="object-distribute-"+axis;
    button.title=label;
    aria(button,"label",label);
    button.textContent=axis==="x"?"↔":"↕";
    button.onclick=()=>arrange(axis,3);
    commands.append(button);
    distribution.push(button);
  }
  submit.id="object-apply";
  submit.className="primary";
  for(const [i,key] of ["x","y","w","h"].entries()){
    const label=makeElement("label"),input=makeElement("input");
    label.textContent=["X","Y",labels[8],labels[9]][i];
    input.id="object-"+key;
    input.type="number";
    input.min=i<2?0:0.000001;
    input.step="any";
    input.required=true;
    input.title=labels[6+i]+" (cm)";
    aria(input,"label",input.title);
    input.onkeydown=e=>{
      if(e.key==="Enter"){e.preventDefault();submit.click();}
      if(e.key==="Escape") select(picker.value);
    };
    input.oninput=()=>{
      if(!target?.lockAspect || i<2 || !input.validity.valid) return;
      const other=i===2?"h":"w";
      resized=input.value===input.defaultValue?null:key;
      fields[other].value=resized?display(Math.round(Math.round(input.valueAsNumber*unit)*target[other]/target[key])):fields[other].defaultValue;
    };
    fields[key]=input;
    actions.push(input);
    label.append(input);
    dimensions.append(label);
  }
  submit.onclick=()=>{
    const patch={};
    for(const [key,input] of Object.entries(fields)){
      if(!input.reportValidity()) return;
      if(input.value!==input.defaultValue) patch[key]=Math.round(input.valueAsNumber*unit);
    }
    if(resized){
      const other=resized==="w"?"h":"w";
      patch[other]=Math.round(patch[resized]*target[other]/target[resized]);
    }
    move(patch);
  };
  actions.push(submit);
  dimensions.append(submit);
  reset(null);
  return {reset,select,update,restore,selection,
    get collecting(){return collecting;},
    get grouped(){return picked.size>1;}
  };
}
const objectFormat=installObjectFormat();

function drawObjects(preview){
  const placement=$("box-placement");
  if(placement){placement.onblur=null;placement.remove();}
  $("slide-objects")?.remove();
  objectFormat.reset(preview && preview.page===view?.part ? view.slide_geometry : null);
  const geometry=view?.slide_geometry;
  if(!geometry?.objects.length || preview?.page!==view.part) return;
  const layer=makeElement("div");
  layer.id="slide-objects";
  const nodes=new Map();
  // 拖曳只移動選取框，放開後才要求一次投影片預覽。
  function translate(dx,dy,bounds){
    return dx || dy ? "translate("+dx*bounds.width/geometry.width+"px,"+dy*bounds.height/geometry.height+"px)" : "";
  }
  function groupMove(){
    const start=objectFormat.selection();
    let left=0,top=0,right=0,bottom=0;
    for(const [i,r] of start.entries()){
      left=i?Math.min(left,r.x):r.x;
      top=i?Math.min(top,r.y):r.y;
      right=Math.max(right,r.x+r.w);
      bottom=Math.max(bottom,r.y+r.h);
    }
    let dx=0,dy=0;
    function preview(x,y,bounds){
      dx=Math.max(-left,Math.min(geometry.width-right,x));
      dy=Math.max(-top,Math.min(geometry.height-bottom,y));
      const shift=translate(dx,dy,bounds);
      for(const r of start) nodes.get(r.id).style.transform=shift;
    }
    async function finish(id){
      const next=start.map(r=>({...r,x:r.x+dx,y:r.y+dy}));
      if(!await positionObject(start,next)) preview(0,0);
      else $("slide-objects")?.querySelector('[data-object="'+id+'"]')?.focus({preventScroll:true});
    }
    return {preview,finish};
  }
  $("paper").append(layer);
  for(const {id,name,x,y,w,h,lockAspect} of geometry.objects){
    const before={part:view.part,id,x,y,w,h};
    const control=makeElement("button");
    control.type="button";
    control.dataset.object=id;
    nodes.set(id,control);
    let pointerFocus=false;
    control.onfocus=()=>{if(!pointerFocus && !objectFormat.collecting) objectFormat.select(String(id));};
    control.ondblclick=e=>{e.stopPropagation();selectObjectText(id,true);};
    aria(control,"label",name || "#"+id);
    const grip=makeElement("span");
    control.append(grip);
    function place(rect){
      const style=control.style;
      style.left=100*rect.x/geometry.width+"%";
      style.top=100*rect.y/geometry.height+"%";
      style.width=100*rect.w/geometry.width+"%";
      style.height=100*rect.h/geometry.height+"%";
    }
    place(before);
    layer.append(control);
    let drag;
    const clamp=(n,min,max)=>Math.min(max,Math.max(min,n));
    function change(dx,dy,resize,lock){
      const next={...before};
      if(resize){
        const maxWidth=geometry.width-x,maxHeight=geometry.height-y;
        if(lock || lockAspect){
          const ratio=Math.abs(dx/w)>=Math.abs(dy/h)?(w+dx)/w:(h+dy)/h;
          const factor=clamp(ratio,Math.max(1/w,1/h),Math.min(maxWidth/w,maxHeight/h));
          next.w=Math.round(w*factor);
          next.h=Math.round(h*factor);
        }else{
          next.w=clamp(w+dx,Math.min(36000,w),maxWidth);
          next.h=clamp(h+dy,Math.min(36000,h),maxHeight);
        }
      }else{
        next.x=clamp(x+dx,0,geometry.width-w);
        next.y=clamp(y+dy,0,geometry.height-h);
      }
      return next;
    }
    async function apply(next){
      if(!await positionObject(before,next)){
        control.style.transform="";
        place(before);
      }
      else $("slide-objects")?.querySelector('[data-object="'+id+'"]')?.focus({preventScroll:true});
    }
    control.onpointerdown=e=>{
      if(drag || e.button!==0 || !e.isPrimary || busy) return;
      e.preventDefault();
      const toggle=e.ctrlKey || e.metaKey || objectFormat.collecting;
      pointerFocus=true;
      control.focus({preventScroll:true});
      pointerFocus=false;
      if(objectFormat.grouped && control.classList.contains("object-selected") && !e.ctrlKey && !e.metaKey){
        control.setPointerCapture(e.pointerId);
        drag={id:e.pointerId,x:e.clientX,y:e.clientY,bounds:layer.getBoundingClientRect(),group:groupMove(),toggle};
        return;
      }
      objectFormat.select(String(id),toggle);
      if(toggle) return;
      control.setPointerCapture(e.pointerId);
      drag={id:e.pointerId,x:e.clientX,y:e.clientY,resize:e.target===grip,bounds:layer.getBoundingClientRect(),next:before};
    };
    // 同一幀只繪製最新座標。放開時同步套用尚未繪製的最後一次移動。
    function paintDrag(){
      drag.frame=null;
      const {dx,dy,bounds,group,resize,lock}=drag;
      if(group) group.preview(dx,dy,bounds);
      else{
        drag.next=change(dx,dy,resize,lock);
        if(resize) place(drag.next);
        else control.style.transform=translate(drag.next.x-x,drag.next.y-y,bounds);
      }
    }
    control.onpointermove=e=>{
      if(!drag || drag.id!==e.pointerId) return;
      const mx=e.clientX-drag.x,my=e.clientY-drag.y;
      if(drag.group && !drag.moved && Math.hypot(mx,my)<3) return;
      drag.moved=true;
      drag.dx=Math.round(mx*geometry.width/drag.bounds.width);
      drag.dy=Math.round(my*geometry.height/drag.bounds.height);
      drag.lock=e.shiftKey;
      if(drag.frame==null) drag.frame=requestAnimationFrame(paintDrag);
    };
    control.onpointerup=e=>{
      if(!drag || drag.id!==e.pointerId) return;
      if(drag.frame!=null){
        cancelAnimationFrame(drag.frame);
        paintDrag();
      }
      const {next,group,moved,toggle}=drag;
      drag=null;
      if(!group) apply(next);
      else if(moved) group.finish(id);
      else objectFormat.select(String(id),toggle);
    };
    function cancelDrag(){
      if(!drag) return;
      if(drag.frame!=null) cancelAnimationFrame(drag.frame);
      if(drag.group) drag.group.preview(0,0);
      else if(drag.resize) place(before);
      else control.style.transform="";
      drag=null;
    }
    control.onlostpointercapture=cancelDrag;
    control.onkeydown=e=>{
      if(e.key==="Escape"){
        cancelDrag();
        objectFormat.select("");
        control.blur();
        return;
      }
      if(drag || busy) return;
      if(e.key===" " && (objectFormat.collecting || e.ctrlKey || e.metaKey)){
        e.preventDefault();
        objectFormat.select(String(id),true);
        return;
      }
      if(e.ctrlKey || e.metaKey || !control.classList.contains("object-selected")) return;
      const delta={ArrowUp:[0,-1],ArrowDown:[0,1],ArrowLeft:[-1,0],ArrowRight:[1,0]}[e.key];
      if(!delta) return;
      e.preventDefault();
      const step=e.shiftKey?360000:36000;
      if(objectFormat.grouped){
        if(e.altKey) return;
        const group=groupMove();
        group.preview(delta[0]*step,delta[1]*step,layer.getBoundingClientRect());
        group.finish(id);
      }else apply(change(delta[0]*step,delta[1]*step,e.altKey,false));
    };
  }
}

// 標題側欄按需讀取。定位沿用文件引擎回傳的段落位移，表格也佔用編輯區的列數。
function installWordOutline(){
  const [name,filter,all,level,empty,none,more,reload,close]=({
    zh:"導覽窗格|搜尋標題|所有層級|顯示至第 # 層|文件中尚無大綱標題。|已載入的標題中沒有符合項目。|載入更多標題|重新整理|關閉",
    ja:"ナビゲーション|見出しの検索|すべてのレベル|レベル # まで|見出しがありません。|一致する見出しがありません。|さらに読み込む|更新|閉じる",
    ko:"탐색 창|제목 검색|모든 수준|수준 #까지|제목이 없습니다.|일치하는 제목이 없습니다.|더 보기|새로 고침|닫기"
  }[locale] || "Navigation Pane|Search headings|All levels|Through level #|No headings in this document.|No matching headings loaded.|Load more headings|Refresh|Close").split("|");
  function element(tag,id,label){
    const el=makeElement(tag);
    if(id) el.id=id;
    if(label) aria(el,"label",label);
    return el;
  }
  const main=document.querySelector("main");
  const toggle=element("button","word-navigation"),pane=element("nav","word-outline",name);
  const header=element("div"),heading=element("strong"),refresh=element("button","outline-refresh",reload);
  const dismiss=element("button","outline-close",close),input=element("input","outline-filter",filter);
  const depth=element("select","outline-depth",all),list=element("div","outline-list");
  const next=element("button","outline-more"),message=element("small","outline-status");
  toggle.textContent=heading.textContent=name;
  aria(toggle,"controls",pane.id);
  input.type="search";
  input.placeholder=filter;
  depth.add(new Option(all,9));
  for(let i=1;i<=8;i++) depth.add(new Option(level.replace("#",i),i));
  next.textContent=more;
  refresh.textContent="↻";
  refresh.title=reload;
  dismiss.textContent="×";
  dismiss.title=close;
  header.append(heading,refresh,dismiss);
  pane.append(header,input,depth,list,message,next);
  $("edit-panel").before(pane);
  $("view-tools").prepend(toggle);
  let rows=[],cursor=null,stale=false,current=null,matches=0;
  const byId=new Map();
  function reset(){
    rows=[];
    byId.clear();
    current=null;
    matches=0;
    cursor=null;
    list.replaceChildren();
    next.hidden=true;
    message.textContent="";
  }
  function display(open){
    pane.hidden=!open;
    main.classList.toggle("with-outline",open);
    aria(toggle,"pressed",open);
  }
  function sync(){
    toggle.hidden=(view?.format || editorFormat)!=="docx";
    toggle.disabled=busy || view?.format!=="docx";
    refresh.disabled=next.disabled=busy;
    list.inert=busy;
    if(stale && !busy){
      stale=false;
      queueMicrotask(()=>{if(!pane.hidden) load(false);});
    }
  }
  function clear(){
    reset();
    display(false);
    input.value="";
    depth.value="9";
  }
  function highlight(){
    if(pane.hidden || !view) return;
    const offset=view.offset+block.selectedIndex;
    // 大綱依段落位移排列，找到游標之前最接近的標題。
    let low=0,high=rows.length;
    while(low<high){
      const mid=Math.floor((low+high)/2);
      if(rows[mid].offset<=offset) low=mid+1;
      else high=mid;
    }
    const active=rows[low-1] ?? null;
    if(current===active) return;
    current?.button.removeAttribute("aria-current");
    current=active;
    if(current) aria(current.button,"current","location");
  }
  const fold=text=>text.normalize("NFKC").toLocaleLowerCase();
  function setTitle(row){
    const title=changes.get("1:"+row.id)?.text ?? row.text;
    const label=title.slice(0,256)+(title.length>256 || (row.truncated && title===row.text)?"…":"");
    if(row.button.textContent!==label) row.button.textContent=label;
    row.text=title;
    row.searchText=null;
  }
  function filterRows(items){
    const query=fold(input.value.trim()),maxLevel=Number(depth.value);
    for(const row of items){
      const show=row.level<=maxLevel && (!query || (row.searchText??=fold(row.text)).includes(query));
      if(row.visible===show) continue;
      if(row.button.hidden===show) row.button.hidden=!show;
      matches+=Number(show)-Number(row.visible??false);
      row.visible=show;
    }
    const status=matches?"":rows.length?none:empty;
    if(message.textContent!==status) message.textContent=status;
  }
  async function jump(row){
    if(busy || !commit()) return;
    const index=view.blocks.findIndex(b=>b.id===row.id);
    if(index<0){
      if(!await operation("page",{part:1,offset:row.offset},row.id)) return;
    }else{
      block.selectedIndex=index;
      showBlock();
      showPreview(null);
    }
    if(view.blocks[block.selectedIndex]?.id!==row.id) return;
    $("slide-draft").querySelector("[aria-current]")?.scrollIntoView({block:"nearest"});
    editor.focus({preventScroll:true});
    editor.setSelectionRange(0,0);
  }
  async function load(append){
    if(busy || view?.format!=="docx" || !commit()) return;
    busy=true;
    enable();
    message.textContent=t[24];
    try{
      const data=parse(await host.postMessage("page\n"+payload({outline:true,offset:append?cursor:0})));
      if(!Array.isArray(data?.outline)) throw Error(t[26]);
      if(!append) reset();
      cursor=data.next_offset;
      const fragment=document.createDocumentFragment();
      for(const row of data.outline){
        const button=element("button");
        button.dataset.level=row.level;
        button.style.paddingInlineStart=8+Math.min(7,row.level-1)*12+"px";
        button.onclick=()=>jump(row);
        row.button=button;
        setTitle(row);
        byId.set(row.id,row);
        rows.push(row);
        fragment.append(button);
      }
      filterRows(data.outline);
      list.append(fragment);
      next.hidden=cursor==null;
      highlight();
    }catch(error){message.textContent=error.message;}
    finally{busy=false;enable();}
  }
  toggle.onclick=()=>{display(pane.hidden);if(!pane.hidden) load(false);};
  dismiss.onclick=()=>display(false);
  next.onclick=()=>load(true);
  refresh.onclick=()=>load(false);
  input.oninput=depth.onchange=()=>filterRows(rows);
  input.onkeydown=e=>{
    if(e.key==="Enter" && !e.isComposing) list.querySelector("button:not([hidden])")?.click();
  };
  clear();
  return {clear,sync,highlight,edited(item,outlineChanged){
    if(pane.hidden) return;
    if(outlineChanged){
      // 交由文件引擎重算繼承層級，讓復原及移除直接格式都能回到原本的標題。
      stale=true;
      sync();
      return;
    }
    const row=byId.get(item.id);
    if(row && (row.text!==item.text || row.truncated)){
      row.text=item.text;
      row.truncated=false;
      setTitle(row);
      filterRows([row]);
    }
  },changed(){
    if(pane.hidden) return;
    reset();
    stale=true;
  }};
}
const wordOutline=installWordOutline();
listen(editor,"keydown",event=>{
  const select=$("outline-level");
  if(select.disabled || event.isComposing || event.shiftKey || !event.altKey ||
      event.ctrlKey===event.metaKey || !/^Digit[1-9]$/.test(event.code)) return;
  event.preventDefault();
  select.value=event.code.slice(-1);
  select.onchange();
});

const deck=installDeck();
enable();
const runtimeReady = checkRuntime();

// 插入當下的固定值，沿用貼上的文字樣式與復原紀錄。
function officeInsert(name){
  if(busy || !view || editor.readOnly) return;
  const now=new Date();
  insertSelection(name==="number"?String(view.part):name==="date"?
    now.toLocaleDateString(document.documentElement.lang):now.toLocaleTimeString(document.documentElement.lang));
}
