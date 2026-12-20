"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const node=(tag,text)=>{const el=document.createElement(tag);el.textContent=text;return el;};
const keys="title example copy run swap nowLabel baseLabel minLabel hint heading filterLabel searchLabel viewLabel caption prev next files lines path line baseline current change all uncovered regressed gained new_uncovered missing changed unchanged added uncompared covered pass fail back empty busy exampleNote edited invalid noHost large copied clipError threshold need".split(" ");
const words={
 zh:"測試覆蓋率|載入範例|複製本頁 JSON|分析報告|對調|本次報告|基準報告（選填）|最低行覆蓋率|點檔名查看逐行結果，點行號定位原始紀錄。依路徑與行號比對，無法追蹤搬移。|行覆蓋率|篩選結果|搜尋檔案路徑|顯示方式|程式碼覆蓋明細|上一頁|下一頁|依檔案|逐行|來源檔案|行號|基準|本次|變化|全部|未覆蓋|失去覆蓋|恢復覆蓋|新增未覆蓋|本次缺少|內容變更|相同|新增|無基準|已覆蓋行數|已達標|低於門檻|所有檔案|沒有符合的紀錄|分析中…|範例|已修改，請重新分析|請核對 LCOV 內容和輸入條件|請在 AgenticOS 開啟|輸入超過 64 KiB，請改用命令列|已複製本頁|複製失敗|最低覆蓋率須為 0 到 100 的整數|請貼入本次 LCOV 報告",
 en:"Code Coverage|Load sample|Copy page JSON|Analyze|Swap|Current report|Baseline (optional)|Minimum line coverage|Select a file for line details or a line for its record. Paths and line numbers must match. Moved lines are not tracked.|Line coverage|Filter|Search file paths|View|Coverage details|Previous|Next|Files|Lines|Source file|Line|Baseline|Current|Change|All|Uncovered|Lost|Gained|New gaps|Missing|Changed|Same|Added|No baseline|Covered lines|Met|Below target|All files|No matches|Analyzing…|Sample|Edited. Analyze again.|Check your LCOV input and settings|Open in AgenticOS|Input exceeds 64 KiB. Use the CLI.|Page copied|Copy failed|Use a whole percentage from 0 to 100|Paste the current LCOV report",
 ja:"コードカバレッジ|例を開く|ページの JSON をコピー|分析|入れ替え|今回のレポート|基準（任意）|最低行カバレッジ|ファイル名で行を表示し、行番号で記録に移動します。パスと行番号で照合し、行の移動は追跡しません。|行カバレッジ|絞り込み|パスを検索|表示|カバレッジの詳細|前へ|次へ|ファイル別|行別|ソースファイル|行|基準|今回|変化|すべて|未実行|後退|改善|新規未実行|欠落|内容変更|同じ|追加|基準なし|実行済み行|達成|未達|全ファイル|該当なし|分析中…|サンプル|変更後に再分析してください|LCOV と設定を確認してください|AgenticOS で開いてください|64 KiB を超えました。CLI を使用してください|コピーしました|コピー失敗|0 から 100 の整数を指定してください|今回の LCOV を入力してください",
 ko:"코드 커버리지|예제 열기|페이지 JSON 복사|분석|교체|현재 보고서|기준 보고서(선택)|최소 줄 커버리지|파일을 선택해 줄별 결과를 확인하고 줄 번호로 기록을 찾습니다. 경로와 줄 번호로 비교하며 이동한 줄은 추적하지 않습니다.|줄 커버리지|필터|경로 검색|보기|커버리지 세부 정보|이전|다음|파일별|줄별|소스 파일|줄|기준|현재|변화|전체|미실행|커버리지 손실|개선|신규 미실행|누락|내용 변경|동일|추가|기준 없음|실행한 줄|달성|미달|모든 파일|결과 없음|분석 중…|예제|변경 후 다시 분석하세요|LCOV와 설정을 확인하세요|AgenticOS에서 여세요|64 KiB 초과. CLI를 사용하세요|복사 완료|복사 실패|0에서 100 사이의 정수를 입력하세요|현재 LCOV 보고서를 입력하세요"
};
const lang=navigator.language.split("-")[0],labels=(words[lang]||words.en).split("|");
const t=Object.fromEntries(keys.map((key,i)=>[key,labels[i]]));
document.documentElement.lang=words[lang]?navigator.language:"en";
document.title=t.title;
for(const id of keys.slice(0,16))$(id).textContent=t[id];
$("query").placeholder=t.searchLabel;
const filters=["all","uncovered","regressed","gained","new_uncovered","missing","changed"];
for(const key of filters)$("filter").add(new Option(t[key],key));
for(const key of ["files","lines"])$("view").add(new Option(t[key],key));
const rows=document.querySelector("tbody"),head=document.querySelector("thead tr"),table=document.querySelector(".tablebox");
const metrics=filters.slice(1,5).map(key=>{
 const b=node("button",t[key]);b.dataset.key=key;b.append(node("strong","—"));
 b.onclick=()=>{$("filter").value=$("filter").value===key?"all":key;run();};
 $("metrics").append(b);return b;
});
let revision=0,report=null,stack=[],busy=false,file,delay;
const pct=n=>n==null?"—":n.toFixed(2)+"%";
function status(text,error=false){
 $("status").textContent=text;$("status").classList.toggle("error",error);
}
function controls(){
 const comparing=!!$("baseline").value.trim();
 $("swap").disabled=!comparing||!$("current").value.trim();
 for(const o of $("filter").options)o.disabled=!comparing&&o.index>1;
 for(const b of metrics){
  b.disabled=!report||busy||(!comparing&&b.dataset.key!=="uncovered");
  b.setAttribute("aria-pressed",String($("filter").value===b.dataset.key));
 }
 $("run").disabled=busy;
 $("copy").disabled=busy||!report;
 $("prev").disabled=busy||!stack.length;
 $("next").disabled=busy||report?.next_offset==null;
 $("scope").hidden=!file;
 $("scope").textContent=file?"‹ "+t.back+"  /  "+file:"";
}
function clear(){
 clearTimeout(delay);revision++;report=null;busy=false;stack=[];
 rows.replaceChildren();head.replaceChildren();
 for(const id of ["summary","range","target"])$(id).textContent="";
 $("score").textContent="—";$("meter").style.visibility="hidden";
 for(const b of metrics)b.lastElementChild.textContent="—";
 controls();
}
function locate(item){
 const area=item.record_line?$("current"):$("baseline");
 const n=item.record_line??item.before_record_line;
 const lines=area.value.split("\n");
 let start=0;
 for(let i=0;i<n-1;i++)start+=lines[i].length+1;
 area.focus();area.setSelectionRange(start,start+lines[n-1].length);
 area.scrollTop=Math.max(0,(n-1)*parseFloat(getComputedStyle(area).lineHeight)-area.clientHeight/3);
}
function paint({summary:s,view,matched,offset,items}){
 $("score").textContent=pct(s.percent);$("score").classList.toggle("low",s.below);
 $("summary").textContent=t.covered+" "+s.covered+" / "+s.total+(s.baseline_total==null?"":"  ·  "+t.baseline+" "+pct(s.baseline_percent));
 $("target").textContent=(s.below?t.fail:t.pass)+" · "+s.minimum+"%";
 $("meter").style.visibility="visible";
 $("meter").firstElementChild.style.width=s.percent+"%";
 $("meter").lastElementChild.style.left="calc("+s.minimum+"% - 1px)";
 for(const b of metrics)b.lastElementChild.textContent=s.baseline_total==null&&b.dataset.key!=="uncovered"?"—":s[b.dataset.key];
 const files=view==="files";
 const headers=(files?["path","baseline","current","covered","uncovered"]:["path","line","baseline","current","change"]).map(k=>t[k]);
 head.replaceChildren(...headers.map(text=>{const th=node("th",text);th.scope="col";th.setAttribute("role","columnheader");return th;}));
 const fragment=document.createDocumentFragment();
 for(const item of items){
  const tr=document.createElement("tr"),th=node("th",files?"":item.path);
  tr.setAttribute("role","row");th.scope="row";th.setAttribute("role","rowheader");tr.append(th);
  if(files){
   const button=node("button",item.path);
   button.onclick=()=>{file=item.path;$("view").value="lines";run();$("scope").focus();};
   th.append(button);
  }else tr.dataset.change=item.change;
  const values=files?[pct(item.baseline_percent),pct(item.percent),item.total?item.covered+" / "+item.total:"—",item.total?item.uncovered:"—"]:
    [item.line,item.before_hits??"—",item.hits??"—",t[item.change]];
  values.forEach((text,index)=>{
   const td=node("td",text);td.dataset.label=headers[index+1];td.setAttribute("role","cell");
   if(!files&&index===0){
    const b=node("button",text);b.setAttribute("aria-label",t.line+" "+text+" · "+item.path);
    b.onclick=()=>locate(item);td.replaceChildren(b);
   }
   tr.append(td);
  });
  fragment.append(tr);
 }
 rows.replaceChildren(fragment);table.scrollTop=0;
 $("range").textContent=matched?(offset+1)+"–"+(offset+items.length)+" / "+matched:t.empty;
}
async function run(offset=0,history=[],demo=false){
 clearTimeout(delay);
 const id=++revision;
 const error=text=>{clear();status(text,true);};
 const current=$("current").value,baseline=$("baseline").value;
 if(!host)return error(t.noHost);
 if(!current.trim())return error(t.need);
 if(!$("minimum").validity.valid)return error(t.threshold);
 const request=JSON.stringify({current,baseline:baseline.trim()?baseline:undefined,minimum:$("minimum").valueAsNumber,
    view:$("view").value,file,query:$("query").value,filter:$("filter").value,offset,limit:10});
 if(new TextEncoder().encode(request).length>65536)return error(t.large);
 busy=true;controls();status(t.busy);
 try{
  const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"coverage_report",arguments:{request}}};
  const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
  if(id!==revision)return;
  if(reply.id!==id||!reply.result?.structuredContent||reply.result.isError)
   return error(lang==="zh"&&reply.result?.content?.[0]?.text||t.invalid);
  report=reply.result.structuredContent;stack=history;paint(report);
  status((demo?t.exampleNote+" · ":"")+t[report.filter]+" · "+$("range").textContent);
 }catch{if(id===revision)error(t.invalid);}
 finally{if(id===revision){busy=false;controls();}}
}
function edit(){
 file=undefined;$("filter").value="all";clear();status(t.edited);
}
for(const id of ["current","baseline","minimum"])$(id).oninput=edit;
$("filter").onchange=()=>run();
$("view").onchange=()=>{file=undefined;run();};
$("scope").onclick=()=>{file=undefined;$("view").value="files";run();$("view").focus();};
$("query").oninput=()=>{file=undefined;clear();status(t.busy);delay=setTimeout(()=>run(),240);};
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing&&!e.metaKey&&!e.ctrlKey)run();};
$("prev").onclick=()=>run(stack.at(-1),stack.slice(0,-1));
$("next").onclick=()=>run(report.next_offset,[...stack,report.offset]);
$("run").onclick=()=>run();
$("swap").onclick=()=>{
 const a=$("current"),b=$("baseline");[a.value,b.value]=[b.value,a.value];edit();run();
};
$("copy").onclick=async()=>{
 const id=revision;
 try{if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
  if(id===revision)status(t.copied);
 }catch{if(id===revision)status(t.clipError,true);}
};
document.addEventListener("keydown",e=>{
 if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)&&!e.isComposing&&!e.repeat){e.preventDefault();run();}
});
function example(){
 const sample=entries=>entries.map(([name,counts])=>"SF:src/"+name+".ts\n"+counts.map((n,i)=>"DA:"+(i+7)+","+n+"\n").join("")+"end_of_record\n").join("");
 $("baseline").value=sample([["cart",[4,3,2]],["checkout",[4,0]],["search",[2,0,1]],["legacy",[1]]]);
 $("current").value=sample([["cart",[5,0,3]],["checkout",[6,2,0]],["search",[2,0,5]],["login",[2]]]);
 $("query").value="";$("minimum").value="80";$("view").value="files";edit();run(0,[],true);
}
$("example").onclick=example;
example();
})();
