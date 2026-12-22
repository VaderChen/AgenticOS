"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const strings={
 title:["紀念日與倒數","Occasions & Countdowns","記念日とカウントダウン","기념일과 디데이"],
 add:["新增日期","Add date","日付を追加","날짜 추가"],
 edit:["編輯日期","Edit date","日付を編集","날짜 편집"],
 refresh:["重新整理","Refresh","再読み込み","새로 고침"],
 copy:["複製本頁","Copy page","ページをコピー","페이지 복사"],
 copied:["已複製本頁","Page copied","コピーしました","복사됨"],
 all:["全部","All","すべて","전체"],
 today:["今天","Today","今日","오늘"],
 soon:["未來 30 天","Next 30 days","今後30日間","향후 30일"],
 past:["已過","Past","過去","지난 날짜"],
 kind:["類型","Type","種類","종류"],
 any:["所有類型","All types","すべての種類","모든 유형"],
 once:["單次倒數","One time","一度だけ","한 번"],
 birthday:["生日","Birthday","誕生日","생일"],
 anniversary:["週年紀念","Anniversary","記念日","기념일"],
 name:["名稱","Name","名前","이름"],
 pick:["指定日期","Show date","日付で絞り込む","날짜로 필터링"],
 date:["原始日期","Original date","元の日付","원래 날짜"],
 leap:["平年如何計算","In non-leap years","平年の扱い","평년 날짜"],
 feb28:["2 月 28 日","February 28","2月28日","2월 28일"],
 mar1:["3 月 1 日","March 1","3月1日","3월 1일"],
 skip:["只在閏年顯示","Leap years only","うるう年のみ","윤년에만 표시"],
 note:["私人備註（選填）","Private note (optional)","非公開メモ（任意）","개인 메모 (선택)"],
 share:["顯示在今日總覽","Show in Day Overview","今日の予定に表示","오늘의 일정에 표시"],
 privacy:["總覽只顯示名稱和當次日期。","Only the name and occurrence appear in the overview.","一覧には名前と今回の日付だけを表示します。","일정에는 이름과 해당 날짜만 표시됩니다."],
 legend:["有紀念日或倒數","Dates with events","予定のある日","일정이 있는 날"],
 weekdays:["一二三四五六日","MTWTFSS","月火水木金土日","월화수목금토일"],
 occurrences:["{0} 筆","{0} events","{0} 件","{0}건"],
 age:["滿 {0} 歲","Turns {0}","{0}歳","만 {0}세"],
 years:["{0} 週年","{0} years","{0}周年","{0}주년"],
 elapsed:["起始至今 {0} 天","{0} days since the original date","開始から{0}日","시작 후 {0}일"],
 remaining:["天後","days left","日後","일 후"],
 ago:["天前","days ago","日前","일 전"],
 occur:["當次日期","Occurrence","今回の日付","해당 날짜"],
 days:["剩餘天數","Days left","残り日数","남은 일수"],
 find:["搜尋名稱或備註","Search names or notes","名前・メモを検索","이름 또는 메모 검색"],
 prev:["上一頁","Previous page","前のページ","이전 페이지"],
 next:["下一頁","Next page","次のページ","다음 페이지"],
 save:["儲存","Save","保存","저장"],
 cancel:["取消","Cancel","キャンセル","취소"],
 remove:["刪除日期","Delete date","日付を削除","날짜 삭제"],
 ask:["確定要永久刪除「{0}」嗎？","Permanently delete “{0}”?","「{0}」を完全に削除しますか？","‘{0}’을 영구 삭제할까요?"],
 saved:["已儲存","Saved","保存しました","저장됨"],
 removed:["已刪除","Deleted","削除しました","삭제됨"],
 empty:["記下重要的日子","Keep track of special dates","大切な日を記録","중요한 날을 기록하세요"],
 guide:["選擇生日、週年紀念或單次倒數，查看還有幾天。","Count down to a birthday, anniversary or a one-time event.","誕生日、記念日、予定日までの日数を確認できます。","생일, 기념일, 특별한 날까지 남은 일수를 확인하세요."],
 noMatch:["沒有符合的日期","No matching dates","該当する日付はありません","일치하는 날짜 없음"],
 reset:["顯示全部","Show all","すべて表示","모두 보기"],
 changed:["日期或資料已變更，請重新整理後核對。","Dates or records changed. Refresh to verify.","日付または記録が変わりました。再読み込みしてください。","날짜나 기록이 변경되었습니다. 새로 고침하세요."],
 invalid:["名稱不可空白。名稱最多 160 位元組，備註最多 480 位元組。","Enter a name up to 160 bytes and a note up to 480 bytes.","名前は必須で160バイト、メモは480バイトまでです。","이름은 필수이며 160바이트, 메모는 480바이트 이내입니다."],
 long:["請縮短搜尋文字。","Shorten the search text.","検索語を短くしてください。","검색어를 줄여 주세요."],
 failure:["無法確認結果，請重新整理後核對。","Result unknown. Refresh to verify.","結果を確認できません。再読み込みしてください。","결과를 확인할 수 없습니다. 새로 고침하세요."],
 copyFailed:["未能複製本頁。","Could not copy page.","コピーできませんでした。","복사하지 못했습니다."]
};
const lang=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const t=(key,n)=>lang===1&&n===1&&["remaining","ago","years","occurrences"].includes(key)?
 ({remaining:"day left",ago:"day ago",years:"1 year",occurrences:"1 event"})[key]:
 strings[key][lang<0?1:lang].replace("{0}",()=>n);
document.documentElement.lang=lang<0?"en":navigator.language;
document.title=t("title");
document.querySelectorAll("[data-t]").forEach(n=>n.textContent=t(n.dataset.t));
const paths={
 title:"M4 5h16v16H4zM4 9h16M8 3v4m8-4v4M12 18l-3-3a2 2 0 0 1 3-2.5 2 2 0 0 1 3 2.5z",
 anniversary:"M12 21 3 12C-3 5 7-1 12 6 17-1 27 5 21 12Z",
 once:"M5 3h14M5 21h14M7 3V6Q7 9 12 12Q17 9 17 6V3M7 21v-3q0-3 5-6 5 3 5 6v3M8 7h8",
 birthday:"M4 21v-9q0-2 2-2h12q2 0 2 2v9M2 21h20M4 14q2 3 4 0 2 3 4 0 2 3 4 0 2 3 4 0M8 10V6m4 4V6m4 4V6M8 3v.1m4-.1v.1m4-.1v.1",
 all:"M4 5h16M4 12h16M4 19h16",past:"M3 4v6h6M3 10a9 9 0 1 1 1 7M12 7v5l3 2",
 today:"M3 5h18v16H3zM7 3v4m10-4v4M3 10h18M9 14h3v3H9z",soon:"M4 12h16m-7-7 7 7-7 7",
 refresh:"M20 4v6h-6m5.7-.7A8 8 0 1 0 19 16", copy:"M8 8h12v13H8zM4 16V3h12",
 add:"M5 12h14M12 5v14", find:"M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0M15 15l6 6",
 prev:"M15 5l-7 7 7 7",next:"M9 5l7 7-7 7",share:"M12 6Q7 3 2 5v15q5-2 10 1 5-3 10-1V5q-5-2-10 1v15"
};
function icon(key){
 const ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),p=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");
 p.setAttribute("d",paths[key]);svg.append(p);return svg;
}
function node(tag,text,cls){
 const el=document.createElement(tag);
 if(text!=null)el.textContent=text;
 if(cls)el.className=cls;
 return el;
}
function label(el,text){el.title=text;el.setAttribute("aria-label",text)}
const main=document.querySelector("main"),dialog=$("editor"),confirm=$("confirm"),encoder=new TextEncoder();
for(const key of ["add","copy","refresh","prev","next","find"]){
 const b=$(key);label(b,t(key));b.prepend(icon(key));
}
document.querySelector("h1").prepend(icon("title"));
document.querySelector("#empty span").append(icon("title"));
$("query").placeholder=t("find");label($("query"),t("find"));label($("filter"),t("kind"));
const kinds=["once","birthday","anniversary"];
for(const key of ["any",...kinds])$("filter").add(new Option(t(key),key));
for(const key of kinds)$("kind").add(new Option(t(key),key));
for(const key of ["feb28","mar1","skip"])$("leap").add(new Option(t(key),key));

let busy=false,blocked=false,page=null,editing=null,view="all",on="",text="";
for(const key of ["all","today","soon","past"]){
 const b=node("button");b.dataset.view=key;b.append(icon(key),node("span",t(key)),node("b"));
 b.onclick=()=>run(()=>{view=key;on="";return read()});
 $("views").append(b);
}

function setBusy(value){
 busy=value;
 if(value)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const n of document.querySelectorAll("main button,main input,main select,#entry input,#entry select,#entry button"))n.disabled=value;
 if(value)return;
 for(const b of $("days").querySelectorAll("button"))b.disabled=!b.dataset.count;
 $("prev").disabled=blocked||page?.prev_offset==null;
 $("next").disabled=blocked||page?.next_offset==null;
 $("copy").disabled=blocked||!page?.items.length;
 for(const k of ["start","add","save","remove"])$(k).disabled=blocked||!page;
 if(blocked)document.querySelectorAll(".row").forEach(b=>b.disabled=true);
}
async function run(work){
 if(busy)return;
 setBusy(true);
 $("invalid").textContent=$("message").textContent="";
 try{await work()}
 catch(e){
  const key=["changed","copyFailed"].includes(e.message)?e.message:"failure";
  if(key!=="copyFailed")blocked=true;
  $(dialog.open?"invalid":"message").textContent=t(key);
 }finally{setBusy(false)}
}
async function request(op,params){
 const result=JSON.parse(await host.postMessage(JSON.stringify({op:"occasion_"+op,...params})));
 if(result.error==="occasions_changed")throw Error("changed");
 if(!result.revision||!result.today||result.error)throw Error("failure");
 return result;
}
function calendar(){
 const start=page.today.slice(5,7);
 const md=s=>s.slice(5).replace("-","/");
 $("range").textContent=md(page.today)+" – "+md(page.calendar.at(-1).date);
 const dates=Array.from(t("weekdays"),d=>node("span",d));
 for(const [i,{date,count}] of page.calendar.entries()){
  const b=node("button",Number(date.slice(-2)),date.slice(5,7)===start?"":"later");
  b.dataset.date=date;
  if(count)b.dataset.count=count;
  if(!i)b.style.gridColumnStart=page.weekday;
  b.setAttribute("aria-pressed",String(on===date));label(b,date+" · "+t("occurrences",count));
  b.onclick=()=>run(()=>{on=on===date?"":date;view="all";return read()});
  dates.push(b);
 }
 $("days").replaceChildren(...dates);
}
function row(item){
 const li=node("li"),b=node("button",null,"row "+item.kind),info=node("span",null,"info");
 const emblem=node("span",null,"emblem");emblem.append(icon(item.kind));
 const meta=node("span",null,"meta");
 const about=[t(item.kind),item.occurrence];
 if(item.years)about.push(t(item.kind==="birthday"?"age":"years",item.years));
 meta.append(node("span",about.join(" · ")));
 if(item.daybook){
  const shared=icon("share");shared.removeAttribute("aria-hidden");shared.setAttribute("role","img");
  shared.setAttribute("aria-label",t("share"));meta.append(shared);
 }
 info.append(node("span",item.name,"name"),meta);
 const n=Math.abs(item.days);
 const left=node("span",null,"left"+(item.days<0?" past":n?"":" now"));
 if(n)left.append(node("b",n),t(item.days<0?"ago":"remaining",n));else left.textContent=t("today");
 b.dataset.id=item.id;b.append(emblem,info,left,icon("next"));
 b.onclick=()=>edit(item);li.append(b);return li;
}
function render(note){
 $("on").value=on;
 $("today").dateTime=page.today;$("today").textContent=t("today")+" · "+page.today;
 for(const b of $("views").children){
  b.setAttribute("aria-pressed",String(!on&&view===b.dataset.view));
  b.querySelector("b").textContent=page.counts[b.dataset.view];
 }
 calendar();
 $("items").replaceChildren(...page.items.map(row));
 $("items").hidden=!page.items.length;$("empty").hidden=!!page.items.length;
 const filtered=!!(text||on||view!=="all"||$("filter").value!=="any");
 $("empty").querySelector("h2").textContent=t(filtered?"noMatch":"empty");
 $("empty").querySelector("p").textContent=filtered?"":t("guide");
 $("start").textContent=t(filtered?"reset":"add");$("start").onclick=filtered?()=>run(()=>reset()):()=>edit(null);
 $("status").textContent=[on,note&&t(note)].filter(Boolean).join(" · ");
 $("pages").textContent=page.total?(page.offset+1)+"–"+(page.offset+page.items.length)+" / "+page.total:"";
 document.querySelector("section").scrollTop=0;
}
async function read(extra={},note=""){
 const params={view,text,calendar:true,...extra};
 if($("filter").value!=="any")params.kind=$("filter").value;
 if(on)params.on=on;
 page=await request("query",params);
 blocked=false;render(note);
}
function reset(extra={},note=""){
 text=on=$("query").value="";view="all";$("filter").value="any";return read(extra,note);
}
function leap(){
 $("leapRow").hidden=$("kind").value==="once"||!$("date").value.endsWith("-02-29");
}
function edit(item){
 if(busy||blocked||!page)return;
 editing=item;
 $("caption").textContent=t(item?"edit":"add");
 $("name").value=item?.name||"";$("note").value=item?.note||"";
 $("date").value=item?.date||on||page.today;
 $("kind").value=item?.kind||($("filter").value==="any"?"once":$("filter").value);
 $("leap").value=item?.leap||"feb28";$("daybook").checked=!!item?.daybook;
 $("remove").hidden=!item;$("invalid").textContent="";
 $("summary").textContent=item?.elapsed_days!=null?t("elapsed",item.elapsed_days):"";
 leap();dialog.showModal();
}
$("date").oninput=$("kind").onchange=()=>{leap();$("summary").textContent=""};
$("add").onclick=()=>edit(null);
$("cancel").onclick=()=>dialog.close();
dialog.oncancel=e=>{if(busy)e.preventDefault()};
dialog.onclose=()=>{if(blocked&&$("invalid").textContent)$("message").textContent=$("invalid").textContent};
async function save(op,fields){
 const result=await request(op,{revision:page.revision,...fields});
 dialog.close();
 if(op==="delete")await read({},"removed");
 else await reset({anchor_id:result.item.id},"saved");
}
$("entry").onsubmit=e=>{
 e.preventDefault();
 const item={name:$("name").value.trim(),kind:$("kind").value,date:$("date").value,note:$("note").value.trim(),daybook:$("daybook").checked,leap:$("leap").value};
 if(!item.name||encoder.encode(item.name).length>160||encoder.encode(item.note).length>480){
  $("invalid").textContent=t("invalid");return;
 }
 run(()=>editing?save("update",{id:editing.id,item}):save("create",{item}));
};
$("remove").onclick=()=>{$("question").textContent=t("ask",editing.name);confirm.showModal()};
confirm.onclose=()=>{
 const answer=confirm.returnValue;confirm.returnValue="";
 if(answer==="delete"&&dialog.open)run(()=>save("delete",{id:editing.id}));
};
$("filter").onchange=$("refresh").onclick=()=>run(()=>read());
$("on").onchange=()=>run(()=>{on=$("on").value;view="all";return read()});
for(const k of ["prev","next"])$(k).onclick=()=>run(()=>read({revision:page.revision,today:page.today,offset:page[k+"_offset"]}));
function search(){
 const value=$("query").value.trim();
 if(encoder.encode(value).length>160){$("message").textContent=t("long");return}
 run(()=>{text=value;return read()});
}
$("find").onclick=search;
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing)search()};
$("query").oninput=()=>{if(!$("query").value&&text)search()};
$("copy").onclick=()=>run(async()=>{
 const lines=[[t("name"),t("kind"),t("occur"),t("days")],...page.items.map(i=>["'"+i.name,t(i.kind),i.occurrence,i.days])];
 if(await host.postMessage("clip\n"+lines.map(r=>r.join("\t")).join("\n"))!=="OK")throw Error("copyFailed");
 $("status").textContent=[on,t("copied")].filter(Boolean).join(" · ");
});
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||dialog.open?"stay":"close"));
window.addEventListener("keydown",e=>{
 if(busy||dialog.open||e.isComposing||e.altKey||!(e.ctrlKey||e.metaKey))return;
 if(e.key.toLowerCase()==="n"){e.preventDefault();edit(null)}
 if(e.key.toLowerCase()==="f"){e.preventDefault();$("query").focus();$("query").select()}
});
run(()=>read());
})();
