"use strict";

const findDialog = $("office-find");
const findField = $("find-query");
const findList = $("find-results");
const findMessages = JSON.parse($("find-labels").content.textContent);
const [findTitle, closeTitle, moreTitle, looking, noHits, found, paragraph, slide, tooLong] =
  findMessages[locale] || findMessages.en;
for (const id of ["find","find-title","find-submit"]) $(id).textContent = findTitle;
$("find-close").setAttribute("aria-label", closeTitle);
$("find-more").textContent = moreTitle;

const findSheet = !!$("sheet");
const [caseLabel,wordLabel,cellLabel] = ({
  zh:["區分大小寫","全字拼寫須相符","符合整個儲存格"],
  ja:["大文字と小文字を区別","単語単位","セル全体に一致"],
  ko:["대소문자 구분","단어 단위","셀 전체 일치"]
})[locale] || ["Match case","Whole words","Match entire cell"];
const [matchCase,matchWhole] = findDialog.querySelectorAll("input[type=checkbox]");
matchCase.after(caseLabel);
matchWhole.after(findSheet ? cellLabel : wordLabel);
matchCase.onchange = matchWhole.onchange = clearFindResults;
const replaceTools=$("replace-tools"), replacement=$("replacement");
const replaceTitle=({zh:"取代",ja:"置換",ko:"바꾸기"})[locale] || "Replace";
replaceTools.firstElementChild.textContent=replaceTitle+" (Ctrl+H)";
replacement.placeholder=({zh:"取代為（留空會刪除）",ja:"置換後の文字列（空欄で削除）",ko:"바꿀 내용 (빈칸이면 삭제)"})[locale] || "Replace with (empty deletes)";
replacement.setAttribute("aria-label",replaceTitle);
replaceTools.ontoggle=()=>findList.classList.toggle("replace",replaceTools.open);
const [allTitle,allDone,allLimit,allReadonly]=({
  zh:["全部取代","已取代筆數　","超出編輯容量，請縮小搜尋範圍。","符合項目含唯讀文字，未套用取代。"],
  ja:["すべて置換","置換件数　","編集上限を超えました。検索を絞ってください。","読み取り専用の一致があるため置換できません。"],
  ko:["모두 바꾸기","바꾼 횟수　","편집 한도를 초과했습니다. 검색 범위를 좁히세요.","읽기 전용 항목이 있어 바꾸지 않았습니다."]
})[locale] || ["Replace all","Replacements: ","Edit limit exceeded. Narrow the search.","Read-only match found. No changes made."];
const allButton=$("replace-all");
allButton.textContent=allTitle;

let formulas,onlySheet;
if (findSheet) {
  const titles=({zh:["包含公式","只限目前工作表"],ja:["数式を含む","現在のシートのみ"],ko:["수식 포함","현재 시트만"]})[locale] || ["Include formulas","Current sheet only"];
  [formulas,onlySheet]=titles.map((title,index)=>{
    const label=document.createElement("label"), check=document.createElement("input");
    check.type="checkbox";
    check.onchange=clearFindResults;
    label.append(check,title);
    label.style.display="block";
    if (index === 1) matchWhole.closest("label").after(label);
    else allButton.before(label);
    return check;
  });
}
allButton.onclick=()=>replaceMatches();
async function replaceMatches(hit) {
  if (finding || !findField.reportValidity()) return;
  if (Array.from(findField.value).length>256) { $("find-status").textContent=tooLong; return; }
  const generation=findGeneration,value=replacement.value;
  finding=allButton.disabled=true;
  $("find-status").textContent=looking;
  try {
    const options=searchOptions();
    if (hit) options.replace_one={sheet:hit.sheet,row:hit.row,column:hit.column,text:value};
    else options.replace_all=value;
    const plan=await officeSearchPage(options);
    if (!findDialog.open || generation!==findGeneration || replacement.value!==value) return;
    if (!plan.count) { $("find-status").textContent=allDone+"0"; return; }
    await officeReplaceBatch(plan,value,hit);
  } catch(error) {
    const reason=error.message;
    const message=reason.includes("唯讀") ? allReadonly : reason.includes("編輯容量") ? allLimit : reason;
    if (findDialog.open && generation===findGeneration) $("find-status").textContent=message;
    else if (!findDialog.open) status(message);
  } finally { finding=allButton.disabled=false; }
};
function addReplaceAction(row,reveal,hit) {
  const action=document.createElement("button");
  action.textContent=replaceTitle;
  action.disabled=hit.replaceable===false;
  action.onclick=()=>findSheet ? replaceMatches(hit) : reveal(replacement.value);
  row.append(action);
};

let findGeneration = 0;
let findCursor = null;
let finding = false;
let findOpener;

function clearFindResults() {
  findGeneration++;
  findCursor = null;
  findList.replaceChildren();
  $("find-status").textContent = "";
  $("find-more").hidden = true;
}
function closeOfficeFind(reset = false) {
  if (findDialog.open) {
    findDialog.close();
    findOpener?.focus();
  }
  if (reset === true) {
    findField.value = replacement.value = "";
    if (findSheet) formulas.checked=onlySheet.checked=false;
  }
  clearFindResults();
}
function openOfficeFind() {
  if (!officeCanFind()) return;
  if (!findDialog.open) {
    clearFindResults();
    const field = document.activeElement;
    findOpener = field;
    if (field instanceof HTMLTextAreaElement && field.selectionEnd > field.selectionStart) {
      const selected = field.value.slice(field.selectionStart, field.selectionEnd);
      if (!/[\r\n]/.test(selected) && Array.from(selected).length <= 256) findField.value = selected;
    }
    findDialog.showModal();
  }
  findField.focus();
  findField.select();
}

function searchOptions() {
  return {query:findField.value,case_sensitive:matchCase.checked,
    ...(findSheet ? {include_formulas:formulas.checked,only_sheet:onlySheet.checked ? view.sheet : undefined} : {}),
    [findSheet ? "whole_cell" : "whole_word"]:matchWhole.checked};
}
async function searchOffice(more) {
  const query = findField.value;
  if (!query || finding) return;
  if (!more) clearFindResults();
  if (Array.from(query).length > 256) {
    $("find-status").textContent = tooLong;
    return;
  }
  const generation = findGeneration;
  finding = true;
  $("find-submit").disabled = $("find-more").disabled = true;
  $("find-status").textContent = looking;
  try {
    const page = await officeSearchPage({...searchOptions(),cursor:more ? findCursor : null});
    if (!findDialog.open || generation !== findGeneration) return;
    const added = document.createDocumentFragment();
    for (const hit of page.matches) {
      const row = document.createElement("li");
      const button = document.createElement("button");
      button.type = "button";
      const position = document.createElement("strong");
      const slides = document.body.dataset.officeFormat === "pptx" || view?.format === "pptx";
      position.textContent = hit.label || (slides ? slide + " " + hit.part + " · " : "") + paragraph + " " + (hit.offset + 1);
      const context = document.createElement("span");
      const mark = document.createElement("mark");
      mark.textContent = hit.snippet.slice(hit.snippet_start, hit.snippet_end);
      context.append(hit.snippet.slice(0, hit.snippet_start), mark, hit.snippet.slice(hit.snippet_end));
      button.append(position, context);
      const reveal = async replacement => {
        if (finding) return;
        closeOfficeFind();
        try { await officeRevealMatch(hit,replacement); }
        catch (error) { status(error.message); }
      };
      button.onclick = () => reveal();
      row.append(button);
      addReplaceAction(row,reveal,hit);
      added.append(row);
    }
    const firstNew = added.querySelector("button");
    findList.append(added);
    findCursor = page.next_cursor;
    $("find-more").hidden = findCursor == null;
    $("find-status").textContent = findList.children.length ? found + findList.children.length : noHits;
    if (more) firstNew?.focus();
  } catch (error) {
    if (findDialog.open && generation === findGeneration) $("find-status").textContent = error.message;
  } finally {
    finding = false;
    $("find-submit").disabled = $("find-more").disabled = false;
  }
}

$("find").onclick = () => { $("find").focus(); openOfficeFind(); };
$("find-close").onclick = closeOfficeFind;
$("find-more").onclick = () => searchOffice(true);
$("find-form").onsubmit = event => { event.preventDefault(); searchOffice(false); };
findField.oninput = clearFindResults;
findDialog.oncancel = event => { event.preventDefault(); closeOfficeFind(); };
findDialog.addEventListener("keydown", event => {
  if (event.isComposing || event.ctrlKey || event.metaKey || event.altKey) return;
  if (event.key === "Escape") {
    event.preventDefault();
    closeOfficeFind();
    return;
  }
  const step = event.key === "ArrowDown" ? 1 : event.key === "ArrowUp" ? -1 : 0;
  if (!step) return;
  const item = event.target.closest("#find-results li");
  if (!item && event.target !== findField) return;
  const next = item ? (step > 0 ? item.nextElementSibling : item.previousElementSibling) :
    (step > 0 ? findList.firstElementChild : findList.lastElementChild);
  if (next) {
    event.preventDefault();
    next.firstElementChild.focus();
  }
});
document.addEventListener("keydown", event => {
  if (event.isComposing || event.altKey || event.ctrlKey === event.metaKey) return;
  const key=event.key.toLowerCase();
  if (!event.shiftKey && (key==="f" || key==="h")) {
    if (findDialog.open || officeCanFind()) {
      event.preventDefault();
      event.stopPropagation();
      if (key==="h") replaceTools.open=true;
      openOfficeFind();
    }
  } else if (findDialog.open) {
    // 對話框內保留文字欄位的複製、貼上與全選等原生操作。
    event.stopPropagation();
  }
}, true);
