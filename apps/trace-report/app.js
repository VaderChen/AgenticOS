"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const lang=navigator.language.split("-")[0],locale={zh:0,en:1,ja:2,ko:3}[lang]??1;
const labels={
 title:"執行時間軸|Execution Timeline|実行タイムライン|실행 타임라인",
 sample:"示範資料|Sample|サンプル|예시",copy:"複製本頁 JSON|Copy page JSON|ページの JSON をコピー|페이지 JSON 복사",
 open:"匯入追蹤|Import trace|トレースを読み込む|트레이스 가져오기",close:"收起輸入|Close input|入力を閉じる|입력 닫기",
 privacy:"貼上 Chrome Trace JSON 或含 profile 的流程結果。只在本機分析。名稱可能包含私人資料，請先移除。|Paste Chrome Trace JSON or a flow with profile. Local analysis only. Remove private data from names first.|Chrome Trace JSON または profile 付きのフロー結果を貼り付けてください。端末内で分析します。名前から個人情報を除いてください。|Chrome Trace JSON 또는 profile이 있는 흐름 결과를 붙여넣으세요. 로컬에서만 분석합니다. 이름에서 개인 정보를 먼저 삭제하세요.",
 current:"本次追蹤|Current trace|今回のトレース|현재 트레이스",base:"基準追蹤（選填）|Baseline (optional)|基準（任意）|기준 (선택)",
 slowThreshold:"長事件門檻 (µs)|Long event (µs)|長いイベント (µs)|긴 이벤트 (µs)",increase:"P95 增幅 (µs)|P95 rise (µs)|P95 増加 (µs)|P95 증가 (µs)",
 redact:"隱藏名稱與分類|Hide names and categories|名前と分類を隠す|이름 및 분류 숨기기",
 example:"檢視示範|View sample|サンプルを表示|예시 보기",clear:"清除|Clear|消去|지우기",swap:"對調|Swap|入れ替え|바꾸기",run:"分析|Analyze|分析|분석",
 span:"時間跨度|Elapsed|経過時間|경과 시간",busyTime:"活動時間|Active time|稼働時間|활성 시간",total:"全部事件|All events|全イベント|전체 이벤트",
 slow:"長事件|Long events|長いイベント|긴 이벤트",regressed:"P95 變慢|P95 slower|P95 悪化|P95 증가",
 events:"時間軸|Timeline|タイムライン|타임라인",groups:"群組比較|Compare groups|グループ比較|그룹 비교",threads:"執行緒|Threads|スレッド|스레드",
 filter:"篩選|Filter|絞り込み|필터",all:"全部|All|すべて|전체",missing:"本次缺少|Missing|今回なし|현재 누락",
 search:"搜尋名稱或分類|Name or category|名前または分類|이름 또는 분류",empty:"沒有符合的事件|No matches|一致なし|일치 항목 없음",
 prev:"上一頁|Previous|前へ|이전",next:"下一頁|Next|次へ|다음",
 name:"事件|Event|イベント|이벤트",category:"分類|Category|分類|분류",track:"執行緒|Thread|スレッド|스레드",
 start:"起始|Start|開始|시작",duration:"耗時|Duration|所要時間|소요 시간",own:"自身|Self|自身|자체",parent:"父事件|Parent|親イベント|상위 이벤트",depth:"深度|Depth|深さ|깊이",
 baseline:"基準|Baseline|基準|기준",
 base95:"基準 P95|Base P95|基準 P95|기준 P95",change:"P95 增減|P95 change|P95 増減|P95 변화",
 count:"次數|Count|回数|횟수",sum:"累計自身|Total self|自身の合計|자체 합계",busy:"活動占比|Active share|稼働率|활성 비율",
 problems:"未配對事件|Unpaired|未対応|짝 없음",cross:"交錯的執行緒|Ambiguous threads|交差スレッド|교차 스레드",ignored:"已略過|Ignored|スキップ|건너뜀",
 eventHelp:"點事件查看父子關係。自身耗時已扣除子事件，交錯時顯示 —。|Select an event for details. Self excludes children and is — for ambiguous nesting.|イベントを選択して詳細を確認。自身は子を除き、交差する場合は —。|이벤트를 선택해 세부 정보를 확인하세요. 자체 시간은 하위 이벤트를 제외하며 교차 시 —로 표시됩니다.",
 groupHelp:"按分類及名稱比對。選擇群組查看本次事件。括號內為樣本數。|Compared by category and name. Select a group for events. Counts in parentheses.|分類と名前で比較。グループを選ぶと詳細を表示。括弧内は件数。|분류 및 이름별 비교입니다. 그룹을 선택하면 이벤트가 표시됩니다. 괄호 안은 표본 수입니다.",
 threadHelp:"活動占比以時間跨度為分母。各執行緒可同時工作，合計活動時間|Shares use elapsed time. Threads may overlap. Combined active time|経過時間に対する比率。同時実行を含む合計稼働時間|경과 시간 대비 비율입니다. 동시 실행을 포함한 총 활성 시간",
 profile:"流程按步驟計時依序排列，未記錄步驟間的空檔。|Flow steps use consecutive measured durations. Gaps are unknown.|計測した順に表示。ステップ間の空白は未記録。|단계별 시간을 이어서 표시하며 단계 간 공백은 알 수 없습니다.",
 working:"分析中…|Analyzing…|分析中…|분석 중…",invalid:"請核對 JSON 格式、事件時間、pid 和 tid。至少需一筆完整事件。|Check JSON, times, pid and tid. Include one complete event.|JSON、時刻、pid、tid を確認してください。完了イベントが必要です。|JSON 형식, 시간, pid, tid를 확인하세요. 완료된 이벤트가 필요합니다.",
 large:"資料過大。請改用 agenticos --trace-report --current。|Input too large. Use agenticos --trace-report --current.|入力が大きすぎます。agenticos --trace-report --current を使ってください。|입력이 너무 큽니다. agenticos --trace-report --current를 사용하세요.",
 copied:"已複製本頁|Page copied|コピーしました|페이지 복사됨",failed:"無法複製|Copy failed|コピー失敗|복사 실패"
};
const t=Object.fromEntries(Object.entries(labels).map(([key,line])=>[key,line.split("|")[locale]]));
document.documentElement.lang=["zh-Hant","en","ja","ko"][locale];document.title=t.title;
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t[el.dataset.t];
$("query").placeholder=t.search;
const make=(tag,text,cls)=>{
 const el=document.createElement(tag);
 if(text!=null)el.textContent=text;
 if(cls)el.className=cls;
 return el;
};
const rows=document.querySelector("tbody"),head=document.querySelector("thead tr");
const number=new Intl.NumberFormat(navigator.language,{maximumFractionDigits:3});
function time(u){
 if(u==null)return "—";
 const n=Math.abs(u);
 return n>=1000000?number.format(u/1000000)+" s":n>=1000?number.format(u/1000)+" ms":number.format(u)+" µs";
}
const colors=["#1874bb","#168579","#885aac","#bc6935","#4864a4"];
let data,report,view="events",track,group,revision=0,job,sending=false,pending=false,timer,pages=[];
function notice(msg="",error=false){$("notice").textContent=msg;$("notice").classList.toggle("error",error)}
function sync(){
 $("copy").disabled=pending||!report;
 $("prev").disabled=pending||!pages.length;
 $("next").disabled=pending||report?.next_offset==null;
 $("query").disabled=!data||data.redact||view==="threads";
 $("filter").disabled=!data;
 for(const id of ["events","groups","threads"]){
  $(id).setAttribute("aria-pressed",String(id===view));$(id).disabled=!data;
 }
 for(const button of document.querySelectorAll("[data-filter]")){
  button.disabled=!data||button.dataset.filter==="regressed"&&!data.baseline;
  button.setAttribute("aria-pressed",String(button.dataset.filter===($("filter").value||"all")&&!group&&!track));
 }
 document.querySelector("main").setAttribute("aria-busy",String(pending));
}
function choose(mode,filter="all",scope={}){
 view=mode;group=scope.group;track=scope.track;
 const choices=["all","slow"];
 if(data?.baseline&&mode!=="threads")choices.push("regressed");
 if(data?.baseline&&mode==="groups")choices.push("missing");
 $("filter").replaceChildren(...choices.map(k=>new Option(t[k],k)));
 $("filter").value=filter;$("query").value="";
 $("scope").hidden=!track&&!group;
 $("scope").textContent="‹ "+(group?t.groups+" / G"+group:t.threads+" / T"+track);
}
function reset(){
 clearTimeout(timer);job=data=report=undefined;pending=false;revision++;pages=[];
 choose("events");head.replaceChildren();rows.replaceChildren();
 for(const el of document.querySelectorAll(".stat strong"))el.textContent="—";
 $("range").textContent=$("help").textContent="";
 $("warn").hidden=$("sample").hidden=$("empty").hidden=true;
 sync();notice();
}
function open(show){
 $("open").textContent=show?t.close:t.open;$("open").setAttribute("aria-expanded",String(show));
 $("editor").hidden=!show;(show?$("current"):$("open")).focus({preventScroll:true});
}
function plot(start,width){
 const box=make("div",null,"plot"),piece=make("span",null,"piece");
 box.setAttribute("aria-hidden","true");
 piece.style.marginInlineStart=Math.min(99.4,100*start)+"%";
 piece.style.width=100*width+"%";if(width>0)box.append(piece);return box;
}
function details(button,tr,x,count){
 const expanded=button.getAttribute("aria-expanded")==="true";
 button.setAttribute("aria-expanded",String(!expanded));
 if(expanded){tr.nextElementSibling.remove();return}
 const row=make("tr",null,"detail"),cell=make("td"),list=make("dl");
 cell.colSpan=count;
 for(const [label,value] of [[t.name,x.name??"G"+x.group],[t.category,x.category||"—"],[t.track,"T"+x.track],[t.start,time(x.start_us)],[t.parent,x.parent?"#"+x.parent:"—"],[t.depth,x.depth??"—"]]){
  const box=make("div");box.append(make("dt",label),make("dd",value));list.append(box);
 }
 cell.append(list);row.append(cell);tr.after(row);
}
function paint(){
 const r=report,s=r.summary;
 for(const [id,value] of [["span",time(s.span_us)],["busy",time(s.busy_us)],["total",s.total],["long",s.slow],["regress",s.regressed??"—"]])$(id).textContent=value;
 $("regress").classList.toggle("alert",s.regressed>0);
 const problems=[[t.problems,s.unpaired],[t.cross,s.ambiguous_threads],[t.ignored,s.ignored],[t.baseline+" · "+t.problems,s.baseline_unpaired],[t.baseline+" · "+t.cross,s.baseline_ambiguous_threads]].filter(([,n])=>n);
 $("warn").hidden=!problems.length;$("warn").textContent=problems.map(([key,n])=>key+" "+n).join("　");
 $("caption").textContent=t[view];
 const events=view==="events",groups=view==="groups";
 $("help").textContent=(s.format==="profile"?t.profile+" ":"")+(events?t.eventHelp:groups?t.groupHelp:t.threadHelp+" "+time(s.thread_us));
 const columns=events?[t.name,t.track,t.start,t.events,t.duration,t.own]:groups?[t.name,t.count,t.sum,"P95",t.base95,t.change]:[t.track,"PID / TID",t.count,t.busy,t.busyTime,t.slow];
 head.replaceChildren();
 for(const [i,key] of columns.entries()){
  const h=make("th",key);h.scope="col";
  if(i===3&&!groups){
   h.className="chart";
   const scale=make("div",null,"scale");
   for(const part of [0,.5,1])scale.append(make("span",events?time(part*s.span_us):100*part+"%"));
   h.replaceChildren(scale);
  }
  head.append(h);
 }
 const fragment=document.createDocumentFragment();
 for(const x of r.items){
  const tr=make("tr"),h=make("th"),button=make("button",null,"name");
  h.scope="row";tr.style.setProperty("--tone",colors[((x.track||x.group)-1)%colors.length]);
  let name=x.name??(groups||events?"G"+x.group:"T"+x.track);
  if(!events&&!groups&&x.ambiguous)name+=" ⚠";
  if(x.truncated)name+="…";
  if(events){
   button.setAttribute("aria-expanded","false");
   button.onclick=()=>details(button,tr,x,columns.length);
   button.style.marginInlineStart=Math.min(x.depth??0,5)*9+"px";
   button.style.maxWidth="calc(100% - "+button.style.marginInlineStart+")";
  }else{
   button.disabled=!x.total;
   button.onclick=()=>{choose("events","all",groups?{group:x.group}:{track:x.track});run();$("scope").focus()};
  }
  const dot=make("i",null,"dot");dot.setAttribute("aria-hidden","true");
  button.append(dot,make("span",name));h.append(button);tr.append(h);
  function cell(v,cls){
   const td=make("td",null,cls);
   if(typeof v==="object"&&v){td.className="chart";td.append(v)}
   else{td.textContent=v;td.dataset.label=columns[tr.children.length]}
   tr.append(td);
  }
  const span=s.span_us||1;
  if(events){
   cell("T"+x.track);cell(time(x.start_us));cell(plot(x.start_us/span,x.duration_us/span));
   cell(time(x.duration_us),x.duration_us>=r.slow_us?"alert":"");cell(time(x.self_us));
  }else if(groups){
   cell(x.total);cell(time(x.self_us));cell(time(x.p95_us));
   cell(x.baseline_p95_us==null?"—":time(x.baseline_p95_us)+" ("+x.baseline_total+")");
   cell((x.delta_us>0?"+":"")+time(x.delta_us),x.delta_us>=r.increase_us?"alert":"");
  }else{
   cell(x.pid+" / "+x.tid);cell(x.total);cell(plot(0,x.busy_us/span));
   cell(time(x.busy_us));cell(x.slow);
  }
  fragment.append(tr);
 }
 rows.replaceChildren(fragment);document.querySelector(".tablebox").scrollTop=0;
 $("empty").hidden=!!r.items.length;
 $("range").textContent=r.matched?(r.offset+1)+"–"+(r.offset+r.items.length)+" / "+r.matched:"0 / 0";
 notice();
}
// 桌面通道依序處理工作。輸入更改時只套用最後一次查詢。
async function drain(){
 if(sending)return;
 sending=true;
 try{
  while(job){
   const {id,request}=job;job=null;
   try{
    const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"trace_report",arguments:{request}}};
    const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
    if(id!==revision)continue;
    if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent)throw Error();
    report=reply.result.structuredContent;paint();
   }catch{
    if(id===revision){reset();notice(t.invalid,true);open(true)}
   }finally{if(id===revision){pending=false;sync()}}
  }
 }finally{sending=false}
}
const bytes=value=>new TextEncoder().encode(value).length;
function run(offset=0){
 clearTimeout(timer);
 if(!data)return;
 if(!offset)pages=[];
 const request=JSON.stringify({...data,view,group,track,filter:$("filter").value,query:$("query").value,offset,limit:12});
 if(bytes(request)>65536){reset();notice(t.large,true);open(true);return}
 job={id:++revision,request};pending=true;sync();notice(t.working);drain();
}
function compact(text){
 const obj=JSON.parse(text.trim());
 if(obj.profile&&obj.traceEvents==null&&!Array.isArray(obj)){
  if(obj.profile.length>65536)throw Error();
  return JSON.stringify({profile:obj.profile.map(({elapsed_us})=>{
   if(!Number.isSafeInteger(elapsed_us)||elapsed_us<0)throw Error();
   return {elapsed_us};
  })});
 }
 const events=Array.isArray(obj)?obj:obj.traceEvents;
 if(events.length>65536)throw Error();
 // 桌面通道不傳事件引數、程式碼或網址參數等附加欄位。
 return JSON.stringify(events.map(({ph,pid,tid,name,cat,ts,dur})=>{
  if(typeof ph!=="string")throw Error();
  if(!["X","B","E"].includes(ph))return {ph:"I"};
  if(!Number.isSafeInteger(pid)||!Number.isSafeInteger(tid)||!Number.isFinite(ts))throw Error();
  if(ph==="E")return {ph,pid,tid,ts};
  if(typeof name!=="string"||(cat!=null&&typeof cat!=="string")||(ph==="X"&&!Number.isFinite(dur)))throw Error();
  return {ph,pid,tid,name,cat,ts,dur:ph==="X"?dur:undefined};
 }));
}
function analyze(){
 reset();
 const now=$("current").value,base=$("base").value;
 if([now,base].some(x=>x.length>8388608||bytes(x)>8388608)){notice(t.large,true);return}
 try{
  data={current:compact(now),baseline:base.trim()?compact(base):undefined,slow_us:$("slow").valueAsNumber,
   increase_us:$("increase").valueAsNumber,redact:$("redact").checked};
 }catch{notice(t.invalid,true);return}
 choose("events");open(false);run();
}
function example(){
 reset();$("sample").hidden=false;
 const fixture=base=>JSON.stringify({traceEvents:[
  ["Frame",1,0,base?23:28],["Layout",1,2,6],["Paint",1,9,base?10:17],["Upload",3,11,10],
  ["Decode",2,5,12],["Frame",1,32,base?24:32],["Layout",1,33,5],["Paint",1,40,base?12:21],
  ["Decode",2,34,14],["Upload",3,48,11]
 ].map(([name,tid,ts,dur])=>({ph:"X",name,cat:["","UI","Media","GPU"][tid],pid:1,tid,ts:ts*1000,dur:dur*1000}))});
 data={current:fixture(false),baseline:fixture(true)};
 choose("events");open(false);run();
}
$("editor").onsubmit=e=>{e.preventDefault();analyze()};
$("editor").onkeydown=e=>{if(e.key==="Enter"&&(e.metaKey||e.ctrlKey)){e.preventDefault();$("editor").requestSubmit()}};
$("open").onclick=()=>open($("editor").hidden);
$("example").onclick=example;
$("clear").onclick=()=>{reset();$("current").value=$("base").value="";$("current").focus()};
$("swap").onclick=()=>{const a=$("current"),b=$("base");[a.value,b.value]=[b.value,a.value];a.focus()};
for(const id of ["events","groups","threads"])$(id).onclick=()=>{choose(id);run()};
for(const el of document.querySelectorAll("[data-filter]"))el.onclick=()=>{
 const mode=el.dataset.filter;choose(mode==="regressed"?"groups":"events",mode);run();
};
$("scope").onclick=()=>{choose(group?"groups":"threads");run();$(view).focus()};
$("query").oninput=()=>{
 clearTimeout(timer);job=null;revision++;pending=true;sync();timer=setTimeout(()=>run(),200);
};
$("filter").onchange=()=>run();
$("prev").onclick=()=>run(pages.pop());
$("next").onclick=()=>{pages.push(report.offset);run(report.next_offset)};
$("copy").onclick=async()=>{
 const current=report;
 try{
  if(await host.postMessage("clip\n"+JSON.stringify(current))!=="OK")throw Error();
  if(current===report)notice(t.copied);
 }catch{if(current===report)notice(t.failed,true)}
};
example();
})();
