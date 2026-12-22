"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const lang=navigator.language.split("-")[0],i=({zh:0,en:1,ja:2,ko:3})[lang]??1;
document.documentElement.lang=i===1?"en":navigator.language;
const text={
 title:"測試穩定度|Test Stability|テストの安定性|테스트 안정성",
 copy:"複製本頁 JSON|Copy page JSON|ページの JSON をコピー|이 페이지 JSON 복사",
 file:"開啟 XML…|Open XML…|XML を開く…|XML 열기…",fileError:"無法讀取報告|Cannot read the report|読み込み失敗|보고서 읽기 실패",
 edit:"編輯報告|Edit runs|レポートを編集|실행 편집",
 filterLabel:"篩選|Filter|絞り込み|필터",queryLabel:"搜尋|Find|検索|검색",
 queryHint:"案例、類別或套件|Test, class or suite|テスト、クラス、スイート|사례, 클래스, 모음",
 caption:"各輪測試結果與失敗率|Test outcomes and failure rates|各回の結果と失敗率|실행 결과 및 실패율",
 prev:"上一頁|Previous|前へ|이전",next:"下一頁|Next|次へ|다음",
 all:"全部|All|すべて|전체",unstable:"反覆變化|Fluctuating|結果が不安定|반복 변동",
 streak:"連續失敗|Failure streak|連続失敗|연속 실패",failed:"本次失敗|Latest failures|今回失敗|최근 실패",
 regressed:"新失敗|New failures|新規失敗|신규 실패",recovered:"恢復通過|Recovered|回復|통과 전환",
 missing:"本次缺少|Missing now|今回なし|최근 누락",skipped:"本次略過|Skipped now|今回スキップ|최근 건너뜀",
 insufficient:"實測不足兩輪|Under two results|実測が2回未満|실행 2회 미만",
 passed:"通過|Pass|成功|통과",fail:"失敗|Fail|失敗|실패",error:"錯誤|Error|エラー|오류",
 skip:"略過|Skipped|スキップ|건너뜀",absent:"缺少|Missing|なし|누락",
 name:"測試案例|Test case|テストケース|테스트 사례",history:"由舊到新|Oldest to latest|古い順|오래된 순",
 rate:"失敗率|Failure rate|失敗率|실패율",switches:"切換次數|Changes|反転数|변동 횟수",current:"目前連敗|Streak|連敗|연속 실패",
 empty:"沒有符合的案例|No matching cases|該当するケースはありません|일치하는 사례 없음",
 note:"點選符號查看該輪原文。通過與失敗之間切換兩次以上列為反覆變化。略過與缺少不計入失敗率，並會中斷連敗。|Select a symbol to inspect its XML. Two or more changes between pass and failure count as fluctuating. Skipped and missing runs break streaks and do not affect failure rates.|記号で元の XML を確認できます。成否が2回以上変わると不安定と表示します。スキップと欠測は連敗を中断し、失敗率に含めません。|기호를 선택하여 XML을 확인하세요. 통과와 실패가 두 번 이상 바뀌면 반복 변동으로 표시합니다. 건너뜀과 누락은 연속 실패를 끊고 실패율에서 제외합니다.",
 editorTitle:"編輯測試報告|Edit test reports|テストレポートの編集|테스트 보고서 편집",
 example:"載入範例|Load sample|例を読み込む|예제 불러오기",clear:"清空重填|Start fresh|新しく入力|새로 입력",
 hint:"依時間由舊到新貼入 2 至 16 份 JUnit XML。每輪一份，請確認版本與測試環境。|Paste 2–16 JUnit XML reports, oldest first. Use one per run and check versions and environments.|JUnit XML を古い順に 2～16 件入力してください。各回のバージョンと環境も確認してください。|실행별 JUnit XML을 오래된 순으로 2~16개 입력하세요. 버전과 환경을 확인하세요.",
 round:"輪次|Run|回|실행",earlier:"往前移|Earlier|前に移動|앞으로",later:"往後移|Later|後に移動|뒤로",
 add:"新增一輪|Add run|追加|실행 추가",remove:"移除|Remove|削除|삭제",cancel:"取消|Cancel|キャンセル|취소",
 run:"分析|Analyze|分析|분석",sample:"範例|Sample|例|예제",cases:"案例數|Cases|ケース数|사례 수",
 invalid:"請核對 XML 格式及參數|Check the XML and settings|XML と設定を確認してください|XML 및 설정을 확인하세요",
 paste:"請貼上這一輪的 XML|Paste XML for this run|この回の XML を入力してください|이 실행의 XML을 입력하세요",
 large:"合計超過 64 KiB，請改用 CLI 檔案模式|Over 64 KiB. Use CLI file mode.|64 KiB 超過。CLI をご利用ください|64 KiB 초과. CLI 파일 모드를 사용하세요",
 open:"請從應用程式庫開啟|Open from the app library|アプリ一覧から開いてください|앱 보관함에서 여세요",
 copied:"已複製本頁|Page copied|コピーしました|복사 완료",copyError:"無法複製|Could not copy|コピー失敗|복사 실패",
 line:"行號|Line|行|행"
};
for(const key in text)text[key]=text[key].split("|")[i];
document.title=text.title;
$("open").textContent=text.file;
for(const key of ["title","copy","edit","filterLabel","queryLabel","prev","next","caption","empty","note",
 "editorTitle","example","clear","hint","round","earlier","later","add","remove","cancel","run"])$(key).textContent=text[key];
$("query").placeholder=text.queryHint;
const node=(tag,value)=>{const el=document.createElement(tag);el.textContent=value;return el;};
const symbols={passed:"✓",failed:"×",error:"!",skipped:"↷",missing:"–"};
const stateLabel=s=>text[({failed:"fail",missing:"absent",skipped:"skip"})[s]||s];
for(const state in symbols){
 const label=node("span",stateLabel(state)),mark=node("b",symbols[state]);
 mark.dataset.state=state;mark.setAttribute("aria-hidden","true");label.prepend(mark);
 document.querySelector(".legend").append(label);
}
const headers=["name","history","rate","switches","current"].map(k=>text[k]);
for(const h of headers){const th=node("th",h);th.scope="col";document.querySelector("thead tr").append(th);}
for(const key of ["all","unstable","streak","failed","regressed","recovered","missing","skipped","insufficient"])
 $("filter").add(new Option(text[key],key));
const metrics=["unstable","streak","failed","missing"].map(k=>{
 const button=node("button",text[k]);button.dataset.filter=k;button.append(node("strong","—"));
 button.onclick=()=>{$("filter").value=$("filter").value===k?"all":k;analyze();};
 $("metrics").append(button);return button;
});
function sample(){
 const cases={checkout:"PFPFPP",sync:"PF-SPE",refund:"PPPFEF",cart:"FFFFFP",search:"PPPPPP",receipt:"PPPSP-",coupon:"----PS"};
 return Array.from({length:6},(_,index)=>{
  const xml=['<testsuite name="Store">'];
  for(const [name,steps] of Object.entries(cases)){
   const status=steps[index];if(status==="-")continue;
   const issue={P:"",E:"<error/>",S:"<skipped/>",F:"<failure/>"}[status];
   xml.push('  <testcase classname="'+(["sync","search"].includes(name)?"Catalog":"Order")+'" name="'+name+'" time="'+((index+1)*name.length/100).toFixed(2)+'">'+issue+'</testcase>');
  }
  return xml.concat("</testsuite>").join("\n");
 });
}
let runs=sample(),demo=true,report=null,revision=0,past=[],timer,busy=false;
let drafts=[],draftDemo=false,index=0;
const editor=$("editor"),xml=$("xml"),which=$("which"),tbody=document.querySelector("tbody");
function status(message,error=false){
 $("status").textContent=message;$("status").classList.toggle("error",error);
}
function controls(){
 for(const button of metrics){
  button.disabled=!report||busy;
  button.setAttribute("aria-pressed",String(button.dataset.filter===$("filter").value));
 }
 $("copy").disabled=busy||!report;
 $("next").disabled=busy||report?.next_offset==null;
 $("prev").disabled=busy||!past.length;
 $("run").disabled=$("open").disabled=busy;
 $("edit").disabled=busy;
 $("add").disabled=drafts.length>=16;
 $("remove").disabled=drafts.length<=2;
 $("earlier").disabled=index===0;
 $("later").disabled=index===drafts.length-1;
}
function reset(){
 report=null;past=[];tbody.replaceChildren();$("summary").textContent="";$("empty").hidden=true;
 for(const button of metrics)button.lastChild.textContent="—";
 status("");controls();
}
function render(){
 const {summary:s,items,matched,offset}=report;
 $("summary").textContent=[demo?text.sample:null,text.round+" "+s.runs,text.cases+" "+s.total].filter(Boolean).join(" · ");
 for(const button of metrics)button.lastChild.textContent=s[button.dataset.filter];
 const fragment=document.createDocumentFragment();
 for(const item of items){
  const tr=document.createElement("tr");
  const name=item.name+(item.occurrence>1?" #"+item.occurrence:"");
  const th=node("th",name);th.scope="row";
  th.append(node("small",[...item.suite,item.class].filter(Boolean).join(" / ")));tr.append(th);
  function cell(value){
   const td=node("td",value);td.dataset.label=headers[tr.children.length];tr.append(td);return td;
  }
  const track=node("div","");track.className="history";
  item.history.forEach((state,n)=>{
   const ms=item.duration_ms[n],button=node("button",symbols[state]);
   button.dataset.state=state;
   button.title=[name,text.round+" "+(n+1),stateLabel(state),ms==null?null:ms+" ms"].filter(Boolean).join(" · ");
   button.setAttribute("aria-label",button.title);
   button.disabled=state==="missing";
   button.onclick=()=>openEditor(n,item);
   track.append(button);
  });
  cell("").append(track);
  const rate=cell(item.failure_rate_bps==null?"—":(item.failure_rate_bps/100)+"%");
  rate.append(node("small",item.failed+" / "+item.executed));
  cell(item.switches).classList.toggle("mark",item.unstable);
  cell(item.streak).classList.toggle("mark",item.streak>1);
  fragment.append(tr);
 }
 tbody.replaceChildren(fragment);document.querySelector(".grid").scrollTop=0;
 $("empty").hidden=matched!==0;
 status(text[report.filter]+" · "+(matched?(offset+1)+"–"+(offset+items.length)+" / "+matched:text.empty));
}
// 編輯時保留上一份結果。只有目前請求通過解析才取代舊資料。
function invalidate(){
 revision++;clearTimeout(timer);busy=false;controls();
}
function loadRound(n){
 index=n;which.replaceChildren();
 drafts.forEach((_,j)=>which.add(new Option((j+1)+" / "+drafts.length,String(j))));
 which.value=String(n);xml.value=drafts[n];xml.scrollTop=0;xml.scrollLeft=0;
 $("message").textContent=$("location").textContent="";controls();
}
function openEditor(n,item){
 invalidate();drafts=runs.slice();draftDemo=demo;loadRound(n);
 editor.showModal();xml.focus();
 if(!item)return;
 const line=item.lines[n],parts=xml.value.split("\n"),before=parts.slice(0,line-1).join("\n").length+(line>1?1:0);
 const from=parts[line-1]||"";
 xml.setSelectionRange(before,before+from.length);
 xml.scrollTop=Math.max(0,(line-1)*parseFloat(getComputedStyle(xml).lineHeight)-xml.clientHeight/2);
 $("location").textContent=[item.name,text.line+" "+line,stateLabel(item.history[n]),item.duration_ms[n]==null?null:item.duration_ms[n]+" ms"].filter(Boolean).join(" · ");
}
function changed(){
 invalidate();draftDemo=false;$("location").textContent=$("message").textContent="";
}
xml.oninput=()=>{changed();drafts[index]=xml.value;};
which.onchange=()=>{invalidate();loadRound(Number(which.value));};
$("edit").onclick=()=>openEditor(runs.length-1);
$("clear").onclick=()=>{changed();drafts=["",""];loadRound(0);xml.focus();};
$("example").onclick=()=>{invalidate();drafts=sample();draftDemo=true;loadRound(0);};
$("add").onclick=()=>{changed();drafts.push("");loadRound(drafts.length-1);xml.focus();};
$("remove").onclick=()=>{changed();drafts.splice(index,1);loadRound(Math.min(index,drafts.length-1));};
$("open").onclick=async()=>{
 invalidate();
 const id=revision;
 busy=true;controls();
 try{
  const reply=await host.postMessage("report-open");
  if(id!==revision||!editor.open||reply==="C")return;
  const end=reply.indexOf("\n");
  if(!reply.startsWith("D\t")||end<3)throw Error();
  const body=reply.slice(end+1);
  if(new TextEncoder().encode(body).length>65536){$("message").textContent=text.large;return;}
  changed();xml.value=body;drafts[index]=xml.value;xml.scrollTop=0;
  $("location").textContent=reply.slice(2,end);xml.focus();
 }catch{if(id===revision)$("message").textContent=text.fileError;}
 finally{if(id===revision){busy=false;controls();}}
};
function move(to){
 changed();[drafts[index],drafts[to]]=[drafts[to],drafts[index]];loadRound(to);
}
$("earlier").onclick=()=>move(index-1);
$("later").onclick=()=>move(index+1);
// close 事件排在後面的工作才送達。取消時同步撤銷舊請求，避免錯殺下一個篩選。
function dismiss(){
 invalidate();editor.close();
 if(!report)analyze();
}
$("cancel").onclick=dismiss;
editor.addEventListener("cancel",event=>{event.preventDefault();dismiss();});
editor.addEventListener("close",()=>{if(!editor.open){drafts=[];xml.value="";}});
async function analyze(offset=0,history=[],apply=false){
 invalidate();
 const id=revision;
 const current=apply?drafts.slice():runs;
 const fail=message=>{
  if(apply){$("message").textContent=message;return;}
  reset();status(message,true);
 };
 if(!host)return fail(text.open);
 const blank=current.findIndex(v=>!v.trim());
 if(blank!==-1){loadRound(blank);xml.focus();return fail(text.paste);}
 const request=JSON.stringify({runs:current,query:apply?"":$("query").value,filter:apply?"all":$("filter").value,offset,limit:10});
 if(new TextEncoder().encode(request).length>65536)return fail(text.large);
 busy=true;controls();
 try{
  const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"test_stability",arguments:{request}}};
  const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
  if(revision!==id||(apply&&!editor.open))return;
  if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
   const error=reply.result?.content?.[0]?.text||"",round=Number(error.match(/第 (\d+) 輪/)?.[1]);
   if(apply&&round>=1&&round<=current.length)loadRound(round-1);
   return fail(lang==="zh"&&error||text.invalid);
  }
  if(apply){
   runs=current;demo=draftDemo;$("query").value="";$("filter").value="all";editor.close();
  }
  report=reply.result.structuredContent;past=history;render();
 }catch{if(revision===id)fail(text.invalid);}
 finally{if(revision===id){busy=false;controls();}}
}
$("run").onclick=()=>analyze(0,[],true);
editor.onkeydown=e=>{
 if((e.metaKey||e.ctrlKey)&&e.key==="Enter"&&!e.isComposing&&!busy){e.preventDefault();analyze(0,[],true);}
};
$("filter").onchange=()=>analyze();
$("query").oninput=()=>{
 invalidate();reset();timer=setTimeout(()=>analyze(),220);
};
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing)analyze();};
$("prev").onclick=()=>analyze(past.at(-1),past.slice(0,-1));
$("next").onclick=()=>analyze(report.next_offset,[...past,report.offset]);
$("copy").onclick=async()=>{
 const id=revision;
 try{
  if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
  if(revision===id)status(text.copied);
 }catch{if(revision===id)status(text.copyError,true);}
};
analyze();
})();
