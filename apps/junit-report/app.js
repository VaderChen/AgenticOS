"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const words={
 zh:"測試報告|載入範例|複製本頁 JSON|分析報告|對調|本次報告|基準報告（選填）|變慢門檻|顯示診斷訊息|點案例名稱可回到 XML。診斷訊息可能包含敏感內容。|測試結果|篩選|搜尋案例、類別或套件|測試案例與耗時|上一頁|下一頁|案例|基準|本次|變化|全部|失敗|新失敗|已修復|缺少|變慢|新增|略過|通過|錯誤|相同|已變更|無基準|分析中…|請檢查 XML 及輸入條件|請從應用程式庫開啟測試報告|請先分析修改後的報告|已複製本頁|複製失敗|請求限 64 KiB，大型報告請用 CLI|沒有符合的案例|範例|筆|請貼入本次 XML|耗時差|請輸入正整數門檻",
 en:"JUnit Test Report|Load sample|Copy page JSON|Analyze|Swap|Current report|Baseline (optional)|Slowdown threshold|Show diagnostics|Select a case to locate its XML. Diagnostics may contain sensitive text.|Results|Filter|Search case, class or suite|Test cases and durations|Previous|Next|Case|Baseline|Current|Change|All|Failed|Regressed|Fixed|Missing|Slower|Added|Skipped|Passed|Error|Same|Changed|No baseline|Analyzing…|Check the XML and input options|Open Test Report from the app library|Analyze the edited report to refresh|Page copied|Copy failed|64 KiB limit. Use CLI for larger reports.|No matching cases|Sample|cases|Paste the current XML|Time change|Enter a positive integer",
 ja:"JUnit テストレポート|例を開く|ページの JSON をコピー|分析|入れ替え|今回|基準（任意）|遅延のしきい値|診断を表示|ケース名で XML に移動します。診断に機密情報が含まれる場合があります。|結果|絞り込み|ケース、クラス、スイートを検索|テストケースと所要時間|前へ|次へ|ケース|基準|今回|変化|すべて|失敗|新規失敗|修正済み|不足|遅延|追加|スキップ|成功|エラー|同じ|変更|基準なし|分析中…|XML と条件を確認してください|アプリ一覧から開いてください|変更後に再分析してください|コピーしました|コピー失敗|上限は 64 KiB です。大きい場合は CLI を使ってください。|該当なし|例|件|今回の XML を入力してください|時間差|正の整数を入力してください",
 ko:"JUnit 테스트 보고서|예제 열기|페이지 JSON 복사|분석|교체|현재 보고서|기준 보고서 (선택)|지연 기준|진단 메시지 표시|사례를 선택하면 XML로 이동합니다. 진단에 민감한 정보가 포함될 수 있습니다.|결과|필터|사례, 클래스, 모음 검색|테스트 사례 및 소요 시간|이전|다음|사례|기준|현재|변화|전체|실패|새 실패|수정됨|누락|느려짐|추가|건너뜀|통과|오류|동일|변경|기준 없음|분석 중…|XML과 조건을 확인하세요|앱 보관함에서 열어 주세요|수정한 보고서를 다시 분석하세요|복사됨|복사 실패|최대 64 KiB입니다. 큰 보고서는 CLI를 사용하세요.|결과 없음|예제|건|현재 XML을 입력하세요|시간 차이|양의 정수를 입력하세요"
};
const lang=navigator.language.split("-")[0],t=(words[lang]||words.en).split("|");
document.documentElement.lang=words[lang]?navigator.language:"en";
document.title=t[0];
["title","example","copy","run","swap","nowLabel","baseLabel","slowLabel","detailLabel","hint","heading","filterLabel","searchLabel","caption","prev","next"]
 .forEach((id,i)=>$(id).textContent=t[i]);
$("query").placeholder=t[12];
const states=["all","failed","regressed","fixed","missing","slower","added","skipped","passed","error","unchanged","changed","uncompared"];
const label=name=>name?t[20+states.indexOf(name)]:"—";
const metricKeys=["regressed","fixed","missing","slower"];
const node=(tag,text)=>{const el=document.createElement(tag);el.textContent=text;return el;};
const rows=document.querySelector("tbody"),box=document.querySelector(".tablebox");
const headings=[t[16],t[17],t[18],t[19],t[44]];
for(const title of headings){
 const th=node("th",title);th.scope="col";th.setAttribute("role","columnheader");
 document.querySelector("thead tr").append(th);
}
for(const key of states.slice(0,8))$("filter").add(new Option(label(key),key));
const metrics=metricKeys.map(key=>{
 const button=node("button",label(key));button.dataset.key=key;
 button.append(node("strong","—"));
 button.onclick=()=>{$("filter").value=$("filter").value===key?"all":key;run();};
 $("metrics").append(button);
 return button;
});
let revision=0,report=null,previous=[],busy=false,debounce;
function status(text,error=false){
 $("status").textContent=text;$("status").classList.toggle("error",error);
}
function controls(){
 $("copy").disabled=busy||!report;
 $("prev").disabled=busy||!report||!previous.length;
 $("next").disabled=busy||report?.next_offset==null;
 $("swap").disabled=!$("baseline").value.trim()||!$("current").value.trim();
 $("run").disabled=busy;
 for(const b of metrics){
  b.disabled=busy||!report||report.summary.baseline_total===null;
  b.setAttribute("aria-pressed",String(b.dataset.key===$("filter").value));
 }
}
function reset(){
 clearTimeout(debounce);revision++;busy=false;previous=[];report=null;
 rows.replaceChildren();$("track").replaceChildren();$("summary").textContent=$("range").textContent="";
 for(const b of metrics)b.querySelector("strong").textContent="—";
 controls();
}
function locate(item){
 const source=$(item.line?"current":"baseline"),[first,end]=item.source_bytes;
 // Rust 以 UTF-8 位元組定位。文字區以 UTF-16 計數，並保留開頭的 BOM。
 const bytes=new TextEncoder().encode(source.value),decode=new TextDecoder("utf-8",{ignoreBOM:true});
 const prefix=decode.decode(bytes.subarray(0,first)),selected=decode.decode(bytes.subarray(first,end));
 source.focus();source.setSelectionRange(prefix.length,prefix.length+selected.length);
 // 以相同寬度量測自動換行後的位置，不更動原文或復原紀錄。
 const probe=source.cloneNode(false);
 probe.removeAttribute("id");probe.setAttribute("aria-hidden","true");
 Object.assign(probe.style,{position:"absolute",visibility:"hidden",minHeight:"0",height:"0",
  overflow:"hidden",width:source.offsetWidth+"px"});
 probe.value=prefix+"X";source.after(probe);
 source.scrollTop=Math.max(0,probe.scrollHeight-source.clientHeight/2);
 probe.remove();
}
function render(data){
 const s=data.summary;
 $("summary").textContent=[s.total+" "+t[42],...["passed","failed","skipped"].map(k=>label(k)+" "+s[k])].join(" · ");
 const bar=$("track");bar.replaceChildren();
 for(const k of ["passed","failed","skipped"])if(s[k]){
  const part=node("span","");part.className=k;part.style.flexGrow=s[k];bar.append(part);
 }
 for(const b of metrics)b.querySelector("strong").textContent=s.baseline_total===null?"—":s[b.dataset.key];
 const fragment=document.createDocumentFragment();
 for(const item of data.items){
  const tr=document.createElement("tr");tr.dataset.change=item.change;tr.setAttribute("role","row");
  const th=document.createElement("th");th.scope="row";th.setAttribute("role","rowheader");
  const link=node("button",item.name+(item.occurrence>1?" #"+item.occurrence:""));link.onclick=()=>locate(item);
  th.append(link,node("small",[...item.suite,item.class].filter(Boolean).join(" / ")));
  if(item.message)th.append(node("small",item.message));
  tr.append(th);
  for(const [state,ms] of [[item.before,item.before_ms],[item.status,item.ms],[item.slower?"slower":item.change,null]]){
   const td=node("td",label(state));td.dataset.state=state||"";
   if(ms!=null)td.append(node("small",ms+" ms"));
   tr.append(td);
  }
  tr.append(node("td",item.delta_ms==null?"—":(item.delta_ms>0?"+":"")+item.delta_ms+" ms"));
  Array.from(tr.children).forEach((c,i)=>{if(i){c.dataset.label=headings[i];c.setAttribute("role","cell");}});
  fragment.append(tr);
 }
 rows.replaceChildren(fragment);box.scrollTop=0;
 $("range").textContent=data.matched?(data.offset+1)+"–"+(data.offset+data.items.length)+" / "+data.matched:t[40];
}
async function run(offset=0,history=[],demo=false){
 clearTimeout(debounce);
 const id=++revision;
 const current=$("current").value,baseline=$("baseline").value,slow_ms=$("slow").valueAsNumber;
 const error=msg=>{reset();status(msg,true);};
 if(!host)return error(t[35]);
 if(!current.trim())return error(t[43]);
 if(!$("slow").validity.valid)return error(t[45]);
 const request=JSON.stringify({current,baseline:baseline.trim()?baseline:undefined,filter:$("filter").value,
    query:$("query").value,slow_ms,details:$("details").checked,offset,limit:8});
 if(new TextEncoder().encode(request).length>65536)return error(t[39]);
 busy=true;controls();status(t[33]);
 try{
  const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"junit_report",arguments:{request}}};
  const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
  if(revision!==id)return;
  if(reply.id!==id||!reply.result?.structuredContent||reply.result.isError)
   return error(lang==="zh"&&reply.result?.content?.[0]?.text||t[34]);
  report=reply.result.structuredContent;previous=history;render(report);
  status((demo?t[41]+" · ":"")+label(report.filter)+" · "+$("range").textContent);
 }catch{if(revision===id)error(t[34]);}
 finally{if(revision===id){busy=false;controls();}}
}
function edit(){
 $("filter").value="all";reset();status(t[36]);
}
for(const key of ["baseline","current","slow","details"])$(key).oninput=edit;
$("filter").onchange=()=>run();
$("query").oninput=()=>{reset();status(t[33]);debounce=setTimeout(()=>run(),240);};
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing&&!e.ctrlKey&&!e.metaKey)run();};
$("run").onclick=()=>run();
$("prev").onclick=()=>run(previous.at(-1),previous.slice(0,-1));
$("next").onclick=()=>run(report.next_offset,[...previous,report.offset]);
$("copy").onclick=async()=>{
 const id=revision;
 try{if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
  if(id===revision)status(t[37]);
 }catch{if(id===revision)status(t[38],true);}
};
$("swap").onclick=()=>{
 const a=$("current"),b=$("baseline");[a.value,b.value]=[b.value,a.value];edit();run();
};
document.addEventListener("keydown",e=>{
 if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)&&!e.isComposing&&!e.repeat){e.preventDefault();run();}
});
function example(){
 const suite=cases=>'<testsuite name="Store">\n'+cases.map(([name,time,issue])=>
  '  <testcase name="'+name+'" time="'+time+'"'+(issue?'>'+issue+'</testcase>':'/>')).join("\n")+'\n</testsuite>';
 $("baseline").value=suite([["checkout","0.15"],["cart","0.08","<failure/>"],["search","0.04"],["coupon","0.03"],["receipt","0.11"]]);
 $("current").value=suite([["checkout","0.21",'<failure message="Expected 201, got 409"/>'],["cart","0.07"],["search","0.28"],["coupon","0","<skipped/>"],["returns","0.16"]]);
 $("query").value="";$("slow").value="100";$("details").checked=false;edit();run(0,[],true);
}
$("example").onclick=example;
example();
})();
