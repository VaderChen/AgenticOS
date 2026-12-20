"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const labels={
 title:["待辦事項","Tasks","タスク","할 일"],
 open:["未完成","Open","未完了","미완료"],
 today:["今天","Today","今日","오늘"],
 overdue:["逾期","Overdue","期限切れ","기한 초과"],
 important:["重要","Important","重要","중요"],
 recurring:["重複","Recurring","繰り返し","반복"],
 repeat:["重複週期","Repeat","繰り返し","반복 주기"],
 none:["不重複","Never","なし","안 함"],
 daily:["每天","Daily","毎日","매일"],
 weekdays:["週一至週五","Weekdays","月〜金","월~금"],
 weekly:["每週","Weekly","毎週","매주"],
 biweekly:["每兩週","Every 2 weeks","2 週間ごと","2주마다"],
 monthly:["每月","Monthly","毎月","매월"],
 yearly:["每年","Yearly","毎年","매년"],
 repeatHelp:["重複待辦必填到期日。完成後只排下一期，跳過已錯過的日期。","A due date is required. Completing a task schedules only the next occurrence, skipping missed dates.","期限が必要です。完了すると過ぎた日を飛ばし、次の 1 件だけを作成します。","마감일이 필요합니다. 완료하면 지난 날짜를 건너뛰고 다음 한 건만 생성합니다."],
 needDue:["請指定到期日或選擇不重複。","Set a due date or choose Never.","期限を指定するか、繰り返しをなしにしてください。","마감일을 지정하거나 반복 안 함을 선택하세요."],
 reopenFirst:["請先重開已完成的項目，再設定重複。","Reopen completed tasks before setting a repeat interval.","完了した項目を未完了に戻してから繰り返しを設定してください。","완료한 항목을 미완료로 변경한 뒤 반복을 설정하세요."],
 scheduled:["下次到期","Next due","次の期限","다음 마감일"],
 scheduledCount:["已排入下一期","Follow-up tasks scheduled","次回分を作成しました","다음 항목 생성"],
 done:["已完成","Done","完了","완료"],
 all:["全部","All","すべて","전체"],
 list:["清單","List","リスト","목록"],
 inbox:["未分類","Inbox","未分類","미분류"],
 add:["＋ 新增待辦","＋ Add tasks","＋ 追加","＋ 추가"],
 select:["選取","Select","選択","선택"],
 selectPage:["全選本頁","Select page","ページ全選択","이 페이지 전체 선택"],
 selected:["已選","Selected","選択済み","선택됨"],
 bulk:["批次修改","Edit selected","一括編集","일괄 수정"],
 state:["狀態","Status","状態","상태"],
 keep:["保持原值","No change","変更しない","변경 안 함"],
 star:["標為重要","Mark important","重要にする","중요 표시"],
 unstar:["取消重要","Remove star","重要を解除","중요 해제"],
 setDate:["指定日期","Set date","日付を指定","날짜 지정"],
 move:["移至清單","Move to list","リストに移動","목록으로 이동"],
 limit:["最多選取 24 項，請先取消部分選取。","Select up to 24 tasks. Deselect some first.","24 件まで選択できます。選択を減らしてください。","최대 24개까지 선택할 수 있습니다."],
 reloaded:["清單已變更，已重新載入。請核對後重新選取。","Tasks changed and were reloaded. Review and select again.","変更があったため再読み込みしました。確認して選択し直してください。","변경된 목록을 다시 불러왔습니다. 확인 후 다시 선택하세요."],
 edit:["編輯待辦","Edit task","タスクの編集","할 일 수정"],
 name:["標題","Title","タイトル","제목"],
 titles:["每行一項，最多 24 項","One task per line, up to 24","1 行 1 件、最大 24 件","한 줄에 하나씩 최대 24개"],
 clear:["清除","Clear","クリア","지우기"],
 due:["到期日","Due date","期限","기한"],
 note:["備註","Notes","メモ","메모"],
 filter:["搜尋標題、清單、備註","Search titles, lists and notes","タイトル、リスト、メモを検索","제목, 목록, 메모 검색"],
 refresh:["重新整理","Refresh","更新","새로 고침"],
 copy:["複製本頁","Copy page","ページをコピー","페이지 복사"],
 copied:["已複製","Copied","コピーしました","복사됨"],
 empty:["沒有符合條件的待辦事項","No matching tasks","該当するタスクはありません","해당하는 할 일이 없습니다"],
 prev:["上一頁","Previous","前へ","이전"],
 next:["下一頁","Next","次へ","다음"],
 save:["儲存","Save","保存","저장"],
 saved:["已儲存","Saved","保存しました","저장됨"],
 remove:["刪除","Delete","削除","삭제"],
 confirm:["確定刪除這項待辦？此操作無法復原。","Delete this task permanently?","このタスクを完全に削除しますか？","이 할 일을 영구 삭제할까요?"],
 cancel:["取消","Cancel","キャンセル","취소"],
 failure:["操作失敗，請檢查資料並重試。","Check the fields and retry.","内容を確認して再試行してください。","내용을 확인하고 다시 시도하세요."],
 invalid:["請檢查項目數或縮短文字。","Check the task count or shorten the text.","件数または文字数を減らしてください。","항목 수나 글자 수를 줄이세요."],
 stale:["清單已變更，請重新整理後核對。","Tasks changed. Refresh and review.","変更があります。更新して確認してください。","목록이 변경되었습니다. 새로 고침하세요."],
 unavailable:["請在 AgenticOS 中開啟待辦事項","Open Tasks in AgenticOS","AgenticOS で開いてください","AgenticOS에서 열어 주세요"]
};
const lang=navigator.language.split("-")[0],locale=["zh","en","ja","ko"].indexOf(lang);
const t=k=>labels[k][locale<0?1:locale];
document.documentElement.lang=locale<0?"en":navigator.language;
document.title=t("title");
document.querySelectorAll("[data-t]").forEach(el=>el.textContent=t(el.dataset.t));
$("filter").placeholder=t("filter");
$("filter").setAttribute("aria-label",t("filter"));
const frequencies=["none","daily","weekdays","weekly","biweekly","monthly","yearly"];
for(const id of ["repeat","batchRepeat"]){
 if(id==="batchRepeat")$(id).append(new Option(t("keep"),""));
 for(const value of frequencies)$(id).append(new Option(t(value),value));
}
const icons={
 open:"M4 6h2m4 0h10M4 12h2m4 0h10M4 18h2m4 0h10",
 today:"M3 5h18v16H3zM3 10h18M8 3v4m8-4v4",
 overdue:"M12 3 2 21h20ZM12 10v4m0 3v.2",
 important:"m12 2 3 6 7 1-5 5 1 7-6-3-6 3 1-7-5-5 7-1Z",
 recurring:"M20 10a8 8 0 0 0-14-4L3 9m0-5v5h5M4 14a8 8 0 0 0 14 4l3-3m0 5v-5h-5",
 done:"M3 12l6 6L21 5", all:"M4 5h16M4 12h16M4 19h16"
};
function icon(k){
 const ns="http://www.w3.org/2000/svg",s=document.createElementNS(ns,"svg"),p=document.createElementNS(ns,"path");
 s.setAttribute("viewBox","0 0 24 24");s.setAttribute("aria-hidden","true");p.setAttribute("d",icons[k]);s.append(p);return s;
}
function node(tag,text){
 const el=document.createElement(tag);
 if(text!==undefined)el.textContent=text;
 return el;
}
let closePending=false;
let page,view="open",scope=null,editing=null,busy=false,timer,queued=false;
const editor=$("editor"),bytes=s=>new TextEncoder().encode(s).length;
const batch=$("batch"),chosen=new Map(),limit=24;
let selecting=false,appliedText="";
const modalOpen=()=>editor.open||batch.open;
function status(text="",error=false){
 $("status").textContent=text;
 $("status").classList.toggle("alert",error);
}
function controls(){
 for(const el of document.querySelectorAll("button,select,form input,form textarea,#items input"))el.disabled=busy;
 $("add").disabled=busy||!page;
 $("prev").disabled=busy||!page?.offset;
 $("next").disabled=busy||page?.next_offset==null;
 $("copy").disabled=busy||!page?.tasks.length;
 $("select").disabled=busy||!page?.tasks.length;
 for(const el of document.querySelectorAll("#views button,#scope"))el.disabled=busy||selecting;
 $("selectPage").disabled=busy;
 $("editBatch").disabled=busy||!chosen.size;
 batchControls();
}
async function request(op,fields){
 const data=JSON.stringify({op,...fields});
 if(bytes(data)>4096)throw Error("invalid");
 const reply=JSON.parse(await host.postMessage(data));
 if(reply.error)throw Error(reply.error);
 return reply;
}
async function run(action){
 if(busy)return;
 if(!host){status(t("unavailable"),true);return;}
 clearTimeout(timer);
 busy=true;document.querySelector("main").setAttribute("aria-busy","true");controls();status();$("error").textContent="";$("batchError").textContent="";
 try{await action();}
 catch(e){
   const msg=t(e.message==="tasks_changed"?"stale":e.message==="invalid"?"invalid":"failure");
   if(selecting&&e.message==="tasks_changed"){
     if(batch.open)batch.close();
     setSelecting(false);
     try{await load();status(t("reloaded"),true);}
     catch{status(t("stale"),true);}
   }
   else if(batch.open)$("batchError").textContent=msg;
   else if(editor.open)$("error").textContent=msg;
   else status(msg,true);
 }finally{
   busy=false;document.querySelector("main").removeAttribute("aria-busy");controls();
   if(closePending){closePending=false;host.postMessage("stay");}
   if(queued&&!modalOpen()&&!selecting){queued=false;refresh();}
 }
}
for(const key of Object.keys(icons)){
 const button=node("button");
 button.dataset.view=key;
 button.append(icon(key),node("span",t(key)),node("small"));
 button.onclick=()=>{view=key;refresh()};
 $("views").append(button);
}
function row(task){
 const li=node("li"),mark=node("input"),detail=node(selecting?"label":"button"),star=node("button");
 const done=task.completed_at!==null;
 li.classList.toggle("finished",done);
 mark.type="checkbox";
 detail.className="detail";
 detail.append(node("b",task.title));
 const sub=node("small",[task.list||t("inbox"),task.due,task.repeat&&"↻ "+t(task.repeat)].filter(Boolean).join(" · "));
 if(!done&&task.due&&task.due<page.today)sub.className="late";
 detail.append(sub);
 if(task.note)detail.append(node("small",task.note));
 if(selecting){
   mark.id="pick-"+task.id;detail.htmlFor=mark.id;
   mark.checked=chosen.has(task.id);
   li.classList.toggle("picked",mark.checked);
   mark.onchange=()=>pick([task],mark.checked);
   if(task.important)detail.append(node("small","★ "+t("important")));
   li.append(mark,detail);
   return li;
 }
 mark.checked=done;mark.setAttribute("aria-label",t("done")+" · "+task.title);
 mark.onchange=()=>{mark.checked=done;change("task_update",{id:task.id,task:{done:!done}})};
 detail.onclick=()=>edit(task);
 star.className="star";star.setAttribute("aria-pressed",String(task.important));
 star.setAttribute("aria-label",t("important")+" · "+task.title);
 star.append(icon("important"));
 star.onclick=()=>change("task_update",{id:task.id,task:{important:!task.important}});
 li.append(mark,detail,star);
 return li;
}
function render(){
 $("heading").textContent=t(view);$("date").textContent=page.today;
 for(const button of $("views").children){
   button.setAttribute("aria-pressed",String(button.dataset.view===view));
   button.lastChild.textContent=button.dataset.view==="recurring"?page.recurring_count:page.counts[button.dataset.view];
 }
 $("names").replaceChildren(...page.lists.map(name=>new Option(name,name)));
 const options=[null,"",...page.lists];
 $("scope").replaceChildren(...options.map((name,i)=>new Option(name===null?t("all"):name||t("inbox"),String(i))));
 $("scope").selectedIndex=options.indexOf(scope);
 $("scope").onchange=()=>{scope=options[$("scope").selectedIndex];refresh()};
 $("items").replaceChildren(...page.tasks.map(row));
 if(selecting)syncPicks();
 $("items").scrollTop=0;
 $("items").hidden=!page.total;$("empty").hidden=!!page.total;
 $("range").textContent=page.total?(page.offset+1)+"–"+(page.offset+page.tasks.length)+" / "+page.total:"";
}
async function load(offset=0,anchor_id){
 const fields={view,text:$("filter").value,anchor_id};
 if(scope!==null)fields.list=scope;
 if(offset||selecting)Object.assign(fields,{offset,revision:page.revision});
 const result=await request("task_query",fields);
 if(scope&&!result.lists.includes(scope)){scope=null;return load();}
 appliedText=fields.text;page=result;render();
}
function refresh(offset=0){run(()=>load(offset));}
function change(op,fields){
 run(async()=>{
   const result=await request(op,{revision:page.revision,...fields});
   if(editor.open)editor.close();
   if(batch.open){batch.close();setSelecting(false);}
   if(result.created){
     view="open";scope=fields.tasks[0].list||null;
     $("filter").value="";
   }
   const next=result.scheduled;
   const anchor=next&&view!=="done"?next[0].id:result.created?.[0]||result.task?.id||result.updated?.[0];
   await load(0,anchor);
   status(!next?t("saved"):next.length===1?t("scheduled")+" · "+next[0].due:t("scheduledCount")+" · "+next.length);
 });
}
function setSelecting(active){
 selecting=active;chosen.clear();status();
 $("normal").hidden=$("searchBar").hidden=active;
 $("batchBar").hidden=!active;
 render();controls();
}
function syncPicks(){
 let count=0;
 for(const [i,li] of Array.from($("items").children).entries()){
   const picked=chosen.has(page.tasks[i].id);
   li.firstChild.checked=picked;li.classList.toggle("picked",picked);
   if(picked)count++;
 }
 $("selectPage").checked=count===page.tasks.length;
 $("selectPage").indeterminate=count>0&&count<page.tasks.length;
 $("selected").textContent=t("selected")+" "+chosen.size+" / "+limit;
 $("editBatch").disabled=busy||!chosen.size;
}
function pick(tasks,checked){
 status();
 const additions=tasks.filter(task=>!chosen.has(task.id)).length;
 if(checked&&chosen.size+additions>limit)status(t("limit"),true);
 else for(const task of tasks){
   if(checked)chosen.set(task.id,task);
   else chosen.delete(task.id);
 }
 syncPicks();
}
$("select").onclick=async()=>{
 clearTimeout(timer);
 if(appliedText!==$("filter").value)await run(()=>load());
 if(!busy&&page.tasks.length&&appliedText===$("filter").value){
   setSelecting(true);$("selectPage").focus();
 }
};
$("exitBatch").onclick=()=>{setSelecting(false);$("select").focus();};
$("selectPage").onchange=e=>pick(page.tasks,e.target.checked);
const batchFields=[["dateMode","batchDate","due"],["listMode","batchList","list"]];
function batchControls(){
 for(const [mode,input] of batchFields){
   const show=$(mode).value==="set";
   $(input).parentElement.hidden=!show;
   $(input).required=show;
   $(input).disabled=busy||!show;
 }
 const repeat=$("batchRepeat").value;
 $("batchHint").hidden=repeat?repeat==="none":!Array.from(chosen.values()).some(task=>task.repeat);
 $("saveBatch").disabled=busy||!Array.from($("batchForm").querySelectorAll("select")).some(s=>s.value);
}
$("batchForm").onchange=batchControls;
$("editBatch").onclick=()=>{
 $("batchForm").reset();$("batchError").textContent="";
 $("batchTitle").textContent=t("bulk")+" · "+chosen.size;
 $("review").replaceChildren(...Array.from(chosen.values(),item=>node("li",[item.title,item.list||t("inbox"),item.due,item.repeat&&"↻ "+t(item.repeat)].filter(Boolean).join(" · "))));
 batchControls();batch.showModal();$("review").scrollTop=0;
};
$("backBatch").onclick=()=>batch.close();
batch.oncancel=e=>{if(busy)e.preventDefault()};
batch.onclose=()=>{if(!batch.open)$("review").replaceChildren();};
$("batchForm").onsubmit=e=>{
 e.preventDefault();
 const task={};
 for(const [mode,input,key] of batchFields){
   if(!$(mode).value)continue;
   const value=$(input).value.trim();
   if($(mode).value==="set"&&(!value||bytes(value)>80)){
     $("batchError").textContent=t("invalid");$(input).focus();return;
   }
   task[key]=$(mode).value==="set"?value:"";
 }
 for(const [input,key] of [["completion","done"],["priority","important"]]){
   if($(input).value)task[key]=$(input).value==="yes";
 }
 if($("batchRepeat").value)task.repeat=$("batchRepeat").value;
 for(const item of chosen.values()){
   if((task.repeat??item.repeat??"none")==="none")continue;
   if(item.completed_at&&task.done!==false){
     $("batchError").textContent=t("reopenFirst");$("completion").focus();return;
   }
   if(!(task.due??item.due)){
     $("batchError").textContent=t("needDue");$("dateMode").focus();return;
   }
 }
 if(chosen.size&&Object.keys(task).length)change("task_update",{ids:[...chosen.keys()],task});
};
function confirmDelete(value){
 $("confirm").hidden=!value;$("actions").hidden=value;
 if(value)$("back").focus();
}
// 每次使用新的日期欄位，避免 WebKit 清空值後保留先前的日期片段。
const pristineDate=$("due").cloneNode();
function setDate(value){
 const input=pristineDate.cloneNode();
 if(value)input.value=value;
 $("due").replaceWith(input);
 updateRepeat();
}
function updateRepeat(){
 const required=$("repeat").value!=="none";
 $("due").required=required;
 $("requiredDate").hidden=$("repeatHelp").hidden=!required;
 $("due").setCustomValidity("");
 $("due").oninvalid=()=>{
   if($("due").validity.valueMissing)$("due").setCustomValidity(t("needDue"));
 };
 $("due").oninput=()=>$("due").setCustomValidity("");
}
$("repeat").onchange=updateRepeat;
$("clearDue").onclick=()=>setDate("");
function edit(task){
 editing=task;
 $("caption").textContent=t(task?"edit":"add");
 $("titleLabel").textContent=t(task?"name":"titles");
 $("titles").value=task?.title||"";
 $("titles").rows=task?1:3;
 $("group").value=task?.list??scope??"";
 $("note").value=task?.note||"";
 $("repeatField").hidden=!!task?.completed_at;
 $("repeat").value=task?.repeat||(!task&&view==="recurring"?"weekly":"none");
 setDate(task?.due??(["today","recurring"].includes(view)?page.today:""));
 $("important").checked=task?.important??(view==="important");
 $("remove").hidden=!task;$("error").textContent="";
 confirmDelete(false);editor.showModal();$("titles").focus();
}
$("add").onclick=()=>edit(null);
$("cancel").onclick=()=>editor.close();
editor.oncancel=e=>{if(busy)e.preventDefault()};
$("remove").onclick=()=>confirmDelete(true);
$("back").onclick=()=>confirmDelete(false);
$("delete").onclick=()=>change("task_delete",{id:editing.id});
$("entry").onsubmit=e=>{
 e.preventDefault();
 if(!$("confirm").hidden)return;
 const titles=$("titles").value.split("\n").map(v=>v.trim()).filter(Boolean);
 const fields={list:$("group").value.trim(),note:$("note").value.trim(),due:$("due").value,important:$("important").checked};
 if($("repeat").value!=="none"||editing?.repeat)fields.repeat=$("repeat").value;
 if(!titles.length||titles.length>(editing?1:24)||titles.some(s=>bytes(s)>320)||bytes(fields.list)>80||bytes(fields.note)>640){
   $("error").textContent=t("invalid");return;
 }
 if(editing)change("task_update",{id:editing.id,task:{...fields,title:titles[0]}});
 else change("task_create",{tasks:titles.map(title=>({...fields,title}))});
};
$("prev").onclick=()=>refresh(page.previous_offset);
$("next").onclick=()=>refresh(page.next_offset);
$("refresh").onclick=()=>refresh();
$("filter").oninput=e=>{
 clearTimeout(timer);
 if(!e.isComposing)timer=setTimeout(()=>{if(busy||modalOpen())queued=true;else refresh();},220);
};
$("filter").oncompositionend=()=>$("filter").oninput({});
$("copy").onclick=()=>run(async()=>{
 const text=page.tasks.map(task=>(task.completed_at?"[x] ":"[ ] ")+(task.important?"★ ":"")+task.title+(task.due?" · "+task.due:"")+(task.repeat?" · ↻ "+t(task.repeat):"")).join("\n");
 if(await host.postMessage("clip\n"+text)!=="OK")throw Error();
 status(t("copied"));
});
editor.onclose=()=>{if(!busy&&queued){queued=false;refresh();}};
window.addEventListener("agenticos-editor-close",()=>{
 if(busy){closePending=true;return;}
 host?.postMessage(modalOpen()?"stay":"close");
});
document.addEventListener("keydown",e=>{
 if(modalOpen()||busy)return;
 if(selecting){
   if(e.key==="Escape")$("exitBatch").click();
   else if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==="a"){e.preventDefault();pick(page.tasks,true);}
   return;
 }
 if(!(e.ctrlKey||e.metaKey))return;
 if(e.key.toLowerCase()==="f"){e.preventDefault();$("filter").select();$("filter").focus();}
 if(e.key.toLowerCase()==="n"&&page){e.preventDefault();edit(null);}
});
controls();refresh();
})();
