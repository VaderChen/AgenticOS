"use strict";
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const lang=(navigator.language||"en").split("-")[0];
const labels={
 title:["聯絡人","Contacts","連絡先","연락처"],
 add:["新增聯絡人","New contact","新規連絡先","연락처 추가"],
 search:["搜尋姓名、公司、電話或信箱","Search name, company, phone or email","名前、会社、電話、メールを検索","이름, 회사, 전화, 이메일 검색"],
 all:["全部","All","すべて","전체"], favorites:["常用","Favorites","お気に入り","즐겨찾기"], duplicates:["可能重複","Duplicates","重複候補","중복 후보"],
 favorite:["常用聯絡人","Favorite","お気に入り","즐겨찾기"],
 same:["有其他聯絡人使用相同電話或信箱。","Another contact shares this phone number or email.","同じ電話番号かメールの連絡先があります。","같은 전화번호나 이메일을 가진 연락처가 있습니다."],
 compare:["比較與合併","Compare and merge","比較して統合","비교 및 병합"],
 matchTitle:["選擇要合併的聯絡人","Choose a contact to merge","統合する連絡先を選択","병합할 연락처 선택"],
 matchIntro:["下列聯絡人與「%」共用電話或信箱。","These contacts share a phone number or email with “%”.","「%」と電話番号またはメールが同じ連絡先です。","‘%’ 님과 전화번호 또는 이메일이 같습니다."],
 chooseTitle:["選擇要保留的欄位","Choose which values to keep","残す項目を選択","유지할 항목 선택"],
 chooseIntro:["每一欄都要選一項。另一個值和兩筆原有備註都會保存在備註。","Choose one value per field. The other values and both notes will be saved in Notes.","各項目から1つ選択してください。選ばなかった値と両方のメモはメモ欄に残ります。","항목마다 하나를 선택하세요. 선택하지 않은 값과 두 메모는 메모에 저장됩니다."],
 keepSource:["目前聯絡人","Current contact","現在の連絡先","현재 연락처"],
 otherSource:["併入的聯絡人","Other contact","統合する連絡先","병합할 연락처"],
 previous:["上一步","Back","戻る","이전"],
 review:["預覽結果","Preview","プレビュー","미리보기"],
 reviewTitle:["合併後的聯絡人","Merged contact","統合後の連絡先","병합된 연락처"],
 reviewIntro:["確認後將更新目前的聯絡人並移除「%」的獨立紀錄。此操作無法復原。","Merging updates the current contact and removes the separate record for “%”. This cannot be undone.","現在の連絡先を更新し、「%」の単独の記録を削除します。元には戻せません。","현재 연락처를 업데이트하고 ‘%’의 별도 기록을 삭제합니다. 되돌릴 수 없습니다."],
 mergeSave:["確認合併","Merge","統合する","병합"],
 merged:["已合併聯絡人","Contacts merged","連絡先を統合しました","연락처를 병합했습니다"],
 tooLong:["合併後的備註超過 512 字。請先縮短原本的內容，兩筆資料都尚未變更。","Notes exceed 512 characters. Shorten the originals first. Neither contact has changed.","メモが512文字を超えています。元の内容を短くしてください。どちらの連絡先も未変更です。","메모가 512자를 초과합니다. 원래 내용을 먼저 줄이세요. 두 연락처 모두 변경되지 않았습니다."],
 prev:["上一頁","Previous page","前のページ","이전 페이지"],next:["下一頁","Next page","次のページ","다음 페이지"],
 back:["回到清單","Back to list","一覧に戻る","목록으로"],
 choose:["選擇聯絡人以查看詳細資料","Select a contact to see details","連絡先を選択してください","연락처를 선택하세요"],
 empty:["尚無聯絡人","No contacts yet","連絡先はまだありません","연락처가 없습니다"],
 none:["沒有符合條件的聯絡人","No matching contacts","一致する連絡先はありません","일치하는 연락처가 없습니다"],
 edit:["編輯","Edit","編集","편집"], write:["寫郵件","Write email","メールを作成","메일 쓰기"],
 copyField:["複製","Copy","コピー","복사"],
 copy:["複製聯絡資訊","Copy contact info","連絡先をコピー","연락처 복사"],
 remove:["刪除聯絡人","Delete contact","連絡先を削除","연락처 삭제"],
 confirm:["確定刪除「%」？這項操作無法復原。","Delete “%”? This cannot be undone.","「%」を削除しますか？元には戻せません。","‘%’ 연락처를 삭제할까요? 되돌릴 수 없습니다."],
 refresh:["重新整理","Refresh","更新","새로 고침"],
 name:["姓名","Name","名前","이름"], organization:["公司或組織","Organization","会社・組織","회사 또는 단체"],
 phone:["電話","Phone","電話番号","전화번호"],email:["電子郵件","Email","メール","이메일"],note:["備註","Notes","メモ","메모"],
 save:["儲存","Save","保存","저장"],cancel:["取消","Cancel","キャンセル","취소"],
 local:["本機通訊錄","Local address book","ローカルの連絡先","로컬 주소록"],
 failure:["無法完成，請檢查資料並重試。","Couldn't complete. Check the fields and retry.","内容を確認して再試行してください。","내용을 확인하고 다시 시도하세요."],
 conflict:["通訊錄已變更，請取消編輯並重新整理。","Contacts changed. Cancel edits and refresh.","変更があります。編集を中止して更新してください。","변경된 내용이 있습니다. 편집을 취소하고 새로 고치세요."],
 copied:["已複製","Copied","コピーしました","복사됨"],
 saved:["已儲存","Saved","保存しました","저장됨"],
 deleted:["已刪除","Deleted","削除しました","삭제됨"],
 mailOpened:["已請郵件開啟草稿","Draft requested in Mail","メールに下書きを依頼しました","메일에 초안을 요청했습니다"],
 phoneError:["請輸入有效電話號碼","Enter a valid phone number","電話番号を確認してください","전화번호를 확인하세요"],
 unavailable:["請在 AgenticOS 開啟聯絡人","Open Contacts in AgenticOS","AgenticOS で連絡先を開いてください","AgenticOS에서 연락처를 여세요"]
};
const localeIndex=["zh","en","ja","ko"].indexOf(lang);
const t=key=>labels[key][localeIndex<0?1:localeIndex];
const icons={
 book:"M6 3h13a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2 M2 8h4M2 16h4 M15.5 9a2.5 2.5 0 1 1-5 0 2.5 2.5 0 1 1 5 0 M9 17a4 4 0 0 1 8 0",
 search:"M18 10.5a7.5 7.5 0 1 1-15 0 7.5 7.5 0 1 1 15 0 M16 16l5 5",
 plus:"M12 4v16M4 12h16",prev:"M15 5l-7 7 7 7",next:"M9 5l7 7-7 7",
 star:"M12 2l3 6.5 7 1-5 5 1 7-6-3.5-6 3.5 1-7-5-5 7-1Z",
 edit:"M4 16L17 3l4 4-13 13-5 1zM14 6l4 4M13 21h8",
 mail:"M4 5h16q2 0 2 2v10q0 2-2 2H4q-2 0-2-2V7q0-2 2-2z M3 7l9 6 9-6",
 copy:"M10 8h9q2 0 2 2v9q0 2-2 2h-9q-2 0-2-2v-9q0-2 2-2z M4 16q-2 0-2-2V4q0-2 2-2h10q2 0 2 2",
 trash:"M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7M14 10v7",
 lock:"M5 11h14v10H5zM8 11V7a4 4 0 1 1 8 0v4M12 15v2",
 refresh:"M20 11A8 8 0 1 0 19 16 M20 5v6h-6",
 phone:"M6 3h3l2 5-3 2q2 4 6 6l2-3 5 2v3a3 3 0 0 1-3 3C10 21 3 14 3 6a3 3 0 0 1 3-3z",
 note:"M5 3h14v13l-5 5H5z M14 21v-5h5M9 8h6M9 12h4"
};
function icon(key) {
 const ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),path=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");
 path.setAttribute("d",icons[key]);svg.append(path);return svg;
}
document.documentElement.lang=navigator.language||"en";
document.title=t("title");
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t(el.dataset.t);
for(const el of document.querySelectorAll("[data-icon]"))el.prepend(icon(el.dataset.icon));
for(const el of document.querySelectorAll("[data-label]")){
 el.title=t(el.dataset.label);el.setAttribute("aria-label",el.title);
}
$("search").placeholder=t("search");$("search").setAttribute("aria-label",t("search"));
const main=document.querySelector("main"),editor=$("editor"),form=$("form"),confirmDialog=$("confirm");
const mergeDialog=$("merge"),dialogs=[editor,confirmDialog,mergeDialog];
const activeDialog=()=>dialogs.find(d=>d.open);
const palette=["#306aa3","#267367","#805399","#92592b","#4563a3","#a24767"];
function avatar(node,name){
 let hash=0;
 for(const ch of name)hash=(hash*31+ch.codePointAt(0))>>>0;
 node.style.setProperty("--avatar",palette[hash%palette.length]);
 const words=name.split(/\s+/);
 node.textContent=(Array.from(words[0])[0]+(words.length>1?Array.from(words.at(-1))[0]:"")).toLocaleUpperCase();
 node.setAttribute("aria-hidden","true");
}
function element(tag,text,css){
 const e=document.createElement(tag);if(text)e.textContent=text;if(css)e.className=css;return e;
}
let page, current, filter="all", editing, busy=false, pendingSearch=false, timer;
const status=message=>$("status").textContent=message;
const filters=[...$("filters").children];
function setFilter(key){
 filter=key;
 filters.forEach(b=>b.setAttribute("aria-pressed",String(b.dataset.t===key)));
}
async function request(op,fields={}){
 const result=JSON.parse(await host.postMessage(JSON.stringify({op,...fields})));
 if(result.error)throw Error(result.error);
 return result;
}
async function run(action){
 if(!host){status(t("unavailable"));return}
 if(busy)return;
 busy=true;main.setAttribute("aria-busy","true");
 const problem=activeDialog()?.querySelector('[role="alert"]');
 if(problem)problem.hidden=true;
 try{await action()}
 catch(error){
  const message=t(error.message==="contacts_changed"?"conflict":"failure");
  if(problem&&problem.closest("dialog").open){
   problem.textContent=message;problem.hidden=false;
   if(mergeDialog.open){$("mergeSave").hidden=true;problem.focus()}
  }
  status(message);
 }finally{
  busy=false;main.removeAttribute("aria-busy");
  if(pendingSearch){pendingSearch=false;search()}
 }
}
function send(value,key){
 return run(async()=>{
  if(await host.postMessage(value)!=="OK")throw Error();
  status(t(key));
 });
}
function fillDetail(data,duplicate){
 current=data;
 const c=data.contact;
 $("who").textContent=c.name;$("org").textContent=c.organization;
 avatar($("initial"),c.name);
 $("star").setAttribute("aria-pressed",String(c.favorite));
 $("mail").disabled=!data.uri;$("notice").hidden=!duplicate;
 const fields=$("fields");fields.replaceChildren();
 for(const key of ["phone","email","note"]){
  if(!c[key])continue;
  const row=element("div","","field"),copy=element("button","","flat icon");
  copy.title=t("copyField")+" · "+t(key);
  copy.setAttribute("aria-label",copy.title);
  copy.append(icon("copy"));copy.onclick=()=>send("clip\n"+c[key],"copied");
  row.append(icon(key==="email"?"mail":key),element("dt",t(key)),element("dd",c[key]),copy);
  fields.append(row);
 }
 fields.hidden=!fields.childElementCount;
 $("detail").hidden=false;$("blank").hidden=true;
 for(const b of $("list").children)b.setAttribute("aria-current",String(b.dataset.id===c.id));
}
async function select(row){
 const result=await request("contacts_query",{revision:page.revision,id:row.id});
 fillDetail(result,row.duplicate);
 main.dataset.detail="true";$("panel").scrollTop=0;
 if(matchMedia("(max-width:640px)").matches)$("who").focus();
 status(t("local"));
}
$("list").onkeydown=e=>{
 if(e.isComposing||e.ctrlKey||e.metaKey||e.altKey)return;
 const item=e.target.closest(".rowButton");
 if(!item)return;
 const target={ArrowDown:item.nextElementSibling,ArrowUp:item.previousElementSibling,
  Home:$("list").firstElementChild,End:$("list").lastElementChild}[e.key];
 if(target){e.preventDefault();target.focus()}
};
function paintList(){
 const list=$("list");list.replaceChildren();list.scrollTop=0;
 for(const row of page.contacts){
  const b=element("button","","rowButton"),picture=element("span","","avatar"),info=element("span","","info");
  avatar(picture,row.name);b.dataset.id=row.id;
  info.append(element("b",row.name),element("small",row.organization||row.email||row.phone));
  b.append(picture,info);
  if(row.duplicate)b.append(element("span",t("duplicates"),"badge"));
  if(row.favorite){
   const star=icon("star");star.classList.add("star");b.append(star);
   b.setAttribute("aria-label",row.name+" · "+t("favorite"));
  }
  b.onclick=()=>{clearTimeout(timer);run(()=>select(row))};list.append(b);
 }
 if(!page.total){
  const msg=t(filter==="all"&&!$("search").value.trim()?"empty":"none");
  const empty=element("p",msg);empty.id="noRows";list.append(empty);$("blankText").textContent=msg;
 }else $("blankText").textContent=t("choose");
 $("count").textContent=page.total?(page.offset+1)+"–"+(page.offset+page.contacts.length)+" / "+page.total:"0";
 $("prev").disabled=page.previous_offset==null;$("next").disabled=page.next_offset==null;
}
async function load({offset=0,anchor,keep=false,paging=false}={}){
 const query={text:$("search").value.trim(),favorites:filter==="favorites",duplicates:filter==="duplicates",offset,anchor};
 if(paging)query.revision=page.revision;
 const result=await request("contacts_query",query);
 page=result;current=null;
 $("detail").hidden=true;$("blank").hidden=false;main.dataset.detail="false";
 paintList();
 const row=keep&&anchor&&page.contacts.find(c=>c.id===anchor);
 if(row){
  await select(row);
  $("list").querySelector('[aria-current=true]').scrollIntoView({block:"nearest"});
 }
 status(t("local"));
}
function search(){
 if(activeDialog())return;
 if(busy){pendingSearch=true;return}
 run(()=>load());
}
$("search").oninput=e=>{
 clearTimeout(timer);
 if(!e.isComposing)timer=setTimeout(search,150);
};
$("search").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing){clearTimeout(timer);search()}};
filters.forEach(b=>b.onclick=()=>{if(!busy){clearTimeout(timer);setFilter(b.dataset.t);search()}});
$("refresh").onclick=()=>run(()=>load({anchor:current?.contact.id,keep:true}));
for(const id of ["prev","next"])$(id).onclick=()=>run(()=>load({offset:page[id==="prev"?"previous_offset":"next_offset"],paging:true}));
$("back").onclick=()=>{main.dataset.detail="false";$("list").querySelector('[aria-current=true]')?.focus()};
$("mail").onclick=()=>send(current.uri,"mailOpened");
$("copy").onclick=()=>{
 const {name,organization,phone,email}=current.contact;
 send("clip\n"+[name,organization,phone,email].filter(Boolean).join("\n"),"copied");
};
function openForm(data){
 if(busy)return;
 if(!page){status(t(host?"failure":"unavailable"));return}
 clearTimeout(timer);
 editing=data;form.reset();
 $("problem").hidden=true;$("formTitle").textContent=t(data?"edit":"add");
 if(data){
  for(const key of ["name","organization","email","phone","note"])form.elements[key].value=data[key];
  form.elements.favorite.checked=data.favorite;
 }
 form.elements.phone.setCustomValidity("");
 editor.showModal();
}
$("add").onclick=$("first").onclick=()=>openForm(null);
$("edit").onclick=()=>openForm(current.contact);
$("cancel").onclick=()=>{if(!busy)editor.close()};
$("remove").onclick=()=>{
 if(busy)return;
 $("deleteText").textContent=t("confirm").replace("%",()=>current.contact.name);
 $("deleteProblem").hidden=true;
 confirmDialog.showModal();
};
$("keep").onclick=()=>{if(!busy)confirmDialog.close()};
for(const d of dialogs)d.oncancel=e=>{if(busy)e.preventDefault()};
async function mutate(op,fields){
 const result=await request(op,{revision:page.revision,...fields});
 activeDialog()?.close();
 if(result.created||result.merged){setFilter("all");$("search").value=""}
 await load({anchor:result.deleted?undefined:result.id,keep:!result.deleted});
 status(t(result.deleted?"deleted":result.merged?"merged":"saved"));
}
$("delete").onclick=()=>run(()=>mutate("contacts_delete",{id:current.contact.id}));
$("star").onclick=()=>run(()=>{
 const {id,favorite}=current.contact;
 return mutate("contacts_update",{id,contact:{favorite:!favorite}});
});
form.elements.phone.oninput=e=>e.target.setCustomValidity("");
form.onsubmit=e=>{
 e.preventDefault();
 const contact=Object.fromEntries(new FormData(form));
 contact.favorite=form.elements.favorite.checked;
 if(contact.phone.trim()&&(!/\d/.test(contact.phone)||/[^0-9 +().#*xX-]/.test(contact.phone))){
  form.elements.phone.setCustomValidity(t("phoneError"));form.reportValidity();return;
 }
 run(()=>editing?mutate("contacts_update",{id:editing.id,contact}):mutate("contacts_create",{contact}));
};
// 候選清單與主清單分頁獨立。只在指定兩筆後載入備註，送出時沿用已預覽的版本及欄位來源。
let candidates,comparison,reviewed;
const choicesForm=$("mergeChoices");
function mergeStep(section,title,intro,back){
 $("mergeTitle").textContent=t(title);
 $("mergeIntro").textContent=intro;
 for(const id of ["matches","mergeChoices","mergeResult"])$(id).hidden=id!==section;
 $("mergeReview").hidden=section!=="mergeChoices";
 $("mergeSave").hidden=section!=="mergeResult"||!reviewed;
 $("mergeBack").hidden=!back;
 $("mergeBack").onclick=()=>{if(!busy&&back)back()};
 $("mergeProblem").hidden=true;
 if(!mergeDialog.open)mergeDialog.showModal();
 $("mergeBody").scrollTop=0;
 $(section==="mergeResult"?"mergeCancel":"mergeTitle").focus();
}
function showCandidates(){
 const box=$("matches");
 box.replaceChildren();
 for(const row of candidates.contacts){
  const button=element("button","","rowButton"),info=element("span","","info"),picture=element("span","","avatar");
  avatar(picture,row.name);
  info.append(element("b",row.name),element("small",[row.organization,row.phone,row.email].filter(Boolean).join(" · ")));
  button.append(picture,info,icon("next"));
  button.onclick=()=>run(()=>compare(row.id));
  box.append(button);
 }
 if(candidates.total>candidates.contacts.length){
  const pager=element("div","","row pager");
  for(const [key,offset] of [["prev",candidates.previous_offset],["next",candidates.next_offset]]){
   if(key==="next")pager.append(element("span",(candidates.offset+1)+"–"+(candidates.offset+candidates.contacts.length)+" / "+candidates.total));
   const b=element("button",t(key));
   b.disabled=offset==null;
   b.onclick=()=>run(()=>loadCandidates(offset));
   pager.append(b);
  }
  box.append(pager);
 }
 mergeStep("matches","matchTitle",t("matchIntro").replace("%",()=>current.contact.name));
}
async function loadCandidates(offset){
 candidates=await request("contacts_query",{matches_for:current.contact.id,revision:current.revision,offset});
 if(candidates.total===1)return compare(candidates.contacts[0].id);
 showCandidates();
}
function showChoices(){
 mergeStep("mergeChoices","chooseTitle",t("chooseIntro"),candidates.total>1?showCandidates:null);
}
async function compare(other_id){
 reviewed=null;
 comparison={revision:current.revision,id:current.contact.id,other_id};
 const data=await request("contacts_merge_preview",comparison);
 if(!data.conflicts.length)return showReview(data,comparison);
 const identity=element("div","","pair");
 for(const source of ["keep","other"]){
  const c=data[source],head=element("div","","identity"),picture=element("span","","avatar"),info=element("div");
  avatar(picture,c.name);
  info.append(element("small",t(source+"Source")),element("b",c.name));
  head.append(picture,info);identity.append(head);
 }
 choicesForm.replaceChildren(identity);
 for(const key of data.conflicts){
  const group=element("fieldset"),pair=element("div","","pair");
  group.append(element("legend",t(key)));
  for(const source of ["keep","other"]){
   const cell=element("div","","source"),option=element("input"),label=element("label",data[source][key]);
   option.type="radio";option.name=key;option.value=source;option.required=true;
   option.id="merge-"+key+"-"+source;label.htmlFor=option.id;
   cell.append(option,label);pair.append(cell);
  }
  group.append(pair);choicesForm.append(group);
 }
 showChoices();
}
function showReview(data,fields){
 reviewed=data.ready?fields:null;
 const result=$("mergeResult");
 result.replaceChildren();
 for(const key of ["name","organization","phone","email","note"]){
  const value=data.result[key];
  if(!value)continue;
  const row=element("div","",key);
  const content=element("dd",value);
  if(key==="name"&&data.result.favorite){
   const star=icon("star");star.classList.add("star");star.removeAttribute("aria-hidden");
   star.setAttribute("role","img");star.setAttribute("aria-label",t("favorite"));content.append(star);
  }
  row.append(element("dt",t(key)),content);
  result.append(row);
 }
 mergeStep("mergeResult","reviewTitle",t("reviewIntro").replace("%",()=>data.other.name),
  data.conflicts.length?showChoices:candidates.total>1?showCandidates:null);
 if(data.note_too_long){
  $("mergeProblem").textContent=t("tooLong");$("mergeProblem").hidden=false;
 }
}
$("compare").onclick=()=>{clearTimeout(timer);run(()=>loadCandidates(0))};
choicesForm.onsubmit=e=>{
 e.preventDefault();
 run(async()=>{
  const fields={...comparison,choices:Object.fromEntries(new FormData(choicesForm))};
  const data=await request("contacts_merge_preview",fields);
  showReview(data,fields);
 });
};
$("mergeCancel").onclick=()=>{if(!busy)mergeDialog.close()};
$("mergeSave").onclick=()=>{if(reviewed)run(()=>mutate("contacts_merge",reviewed))};
mergeDialog.onclose=()=>{
 candidates=comparison=reviewed=null;
 $("mergeBack").onclick=null;
 for(const box of [$("matches"),choicesForm,$("mergeResult")])box.replaceChildren();
 $("mergeIntro").textContent="";
};
window.addEventListener("agenticos-editor-close",()=>{
 if(!busy)host?.postMessage(activeDialog()?"stay":"close");
});
document.addEventListener("keydown",e=>{
 if((e.metaKey||e.ctrlKey)&&e.key.toLowerCase()==="f"&&!activeDialog()){
  e.preventDefault();main.dataset.detail="false";$("search").focus();$("search").select();
 }
});
run(()=>load());
