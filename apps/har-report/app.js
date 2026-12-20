"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const make=(tag,text,cls)=>{
 const el=document.createElement(tag);
 if(text!=null)el.textContent=text;
 if(cls)el.className=cls;
 return el;
};
const lang=navigator.language.split("-")[0];
const keys="title sample import close copy now baseline threshold increase paths privacy example clear swap run requests endpoints filter search prev next all total slow failed ai regressed missing p95 span untimed skipped blocked dns connect send wait receive tls name code start waterfall elapsed count before after change times bytes unknown noItems back need large busy invalid saved copyFailed edited openRow group show notice".split(" ");
const words={
 zh:"網路效能分析|示範資料|匯入 HAR|收起輸入|複製本頁 JSON|本次 HAR|基準 HAR（選填）|慢請求門檻 (ms)|P95 增幅門檻 (ms)|顯示主機與路徑（複製時也會包含）|貼上 HAR JSON。僅在本機分析。請先移除敏感資料，網址路徑可能包含私人資訊。|載入範例|清除|對調|分析|請求時間軸|端點比較|篩選|搜尋方法或類型|上一頁|下一頁|全部|請求數|慢請求|失敗|AI 與 MCP|P95 變慢|本次缺少|P95 耗時|時間跨度|未計時|略過|排隊|DNS|連線|送出|等待|接收|其中 TLS|端點|狀態|開始|時間軸|耗時|筆數|基準 P95|本次 P95|增減|計時筆數|回應本文|未知|沒有符合的紀錄|返回全部端點|請貼上本次報告|資料過大。可改用 agenticos --har-report --current 檔名|分析中…|請核對 HAR 格式與欄位|本頁已複製|複製失敗|輸入已變更，請重新分析|展開分段計時|端點編號|查看請求|點擊端點可查看分段計時",
 en:"Network Performance|Sample|Import HAR|Hide input|Copy page JSON|Current HAR|Baseline HAR (optional)|Slow request (ms)|P95 increase (ms)|Show host and path in report and copies|Paste HAR JSON for local analysis. Remove sensitive data first. Paths may contain private information.|Load sample|Clear|Swap|Analyze|Waterfall|Endpoints|Filter|Search method or type|Previous|Next|All|Requests|Slow|Failed|AI & MCP|P95 slower|Missing|P95 duration|Time span|Not timed|Skipped|Queued|DNS|Connect|Send|Wait|Receive|Incl. TLS|Endpoint|Status|Start|Timeline|Duration|Count|Base P95|New P95|Change|Timed|Response body|Unknown|No matching records|All endpoints|Paste the current report|Too large. Use agenticos --har-report --current FILE|Analyzing…|Check HAR format and fields|Page copied|Copy failed|Input changed. Analyze again.|Show timing details|Endpoint ID|View requests|Select an endpoint for timing details",
 ja:"ネットワーク性能分析|サンプル|HAR を読み込む|入力を隠す|ページ JSON をコピー|今回の HAR|基準 HAR（任意）|遅いリクエスト (ms)|P95 増加 (ms)|ホストとパスを表示しコピーにも含める|HAR JSON を貼り付けてローカルで分析します。パスを含め機密情報を削除してください。|例を開く|クリア|入れ替え|分析|時間軸|エンドポイント|絞り込み|メソッドや種類を検索|前へ|次へ|すべて|リクエスト|遅い|失敗|AI と MCP|P95 悪化|欠落|P95 時間|全体時間|未計測|除外|待機列|DNS|接続|送信|応答待ち|受信|うち TLS|エンドポイント|状態|開始|時間軸|所要時間|件数|基準 P95|今回 P95|変化|計測数|応答本文|不明|該当する記録なし|全エンドポイントへ|今回の HAR を貼り付けてください|大きすぎます。agenticos --har-report --current ファイル名 を使用してください|分析中…|HAR 形式と項目を確認してください|コピーしました|コピー失敗|変更を分析してください|内訳を表示|番号|リクエストを確認|エンドポイントを選んで時間の内訳を確認",
 ko:"네트워크 성능 분석|예시|HAR 가져오기|입력 닫기|페이지 JSON 복사|현재 HAR|기준 HAR (선택)|느린 요청 (ms)|P95 증가 (ms)|보고서 및 복사본에 호스트와 경로 표시|HAR JSON을 붙여넣어 로컬에서 분석합니다. 경로 등 민감한 정보를 먼저 제거하세요.|예시 열기|지우기|맞바꾸기|분석|요청 시간표|엔드포인트|필터|메서드 또는 유형 검색|이전|다음|전체|요청|느린 요청|실패|AI 및 MCP|P95 증가|누락|P95 시간|전체 시간|시간 없음|제외|대기열|DNS|연결|전송|응답 대기|수신|포함된 TLS|엔드포인트|상태|시작|시간표|소요 시간|횟수|기준 P95|현재 P95|변화|측정 수|응답 본문|알 수 없음|일치하는 기록 없음|모든 엔드포인트|현재 HAR를 붙여넣으세요|너무 큽니다. agenticos --har-report --current 파일명 사용|분석 중…|HAR 형식과 필드를 확인하세요|복사 완료|복사 실패|입력이 변경되었습니다. 다시 분석하세요.|세부 시간 표시|엔드포인트 번호|요청 확인|엔드포인트를 선택하여 세부 시간 확인"
};
const labels=(words[lang]||words.en).split("|"),t=Object.fromEntries(keys.map((k,i)=>[k,labels[i]]));
document.documentElement.lang=words[lang]?navigator.language:"en";document.title=t.title;
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t[el.dataset.t];
$("query").placeholder=t.search;$("query").setAttribute("aria-label",t.search);
$("tabs").setAttribute("aria-label",t.title);
const phases=["blocked","dns","connect","send","wait","receive"];
for(const k of phases){
 const label=make("span",t[k]);label.prepend(make("i",null,k));$("legend").append(label);
}
for(const k of ["all","slow","failed","ai","regressed","missing"])$("filter").add(new Option(t[k],k));
for(const k of ["all","slow","failed","ai","regressed"]){
 const b=make("button",null,"stat");b.dataset.filter=k;
 b.append(make("small",t[k==="all"?"total":k]),make("strong","—"));$("metrics").append(b);
 b.onclick=()=>select(b.getAttribute("aria-pressed")==="true"?"all":k);
}
const rows=document.querySelector("tbody"),head=document.querySelector("thead tr");
const number=new Intl.NumberFormat(navigator.language,{maximumFractionDigits:3});
const format=n=>n==null?"—":number.format(n);
const ms=n=>n==null?"—":format(n)+" ms";
let data=null,report=null,view="requests",endpoint,demo=false,revision=0,pending=false,job,timer,copyTimer;
function notice(text,error=false){
 clearTimeout(copyTimer);$("notice").textContent=text;$("notice").classList.toggle("error",error);
}
function controls(){
 const active=!!data,compared=!!data?.baseline;
 $("sample").hidden=!demo;
 for(const b of $("metrics").children){
  b.disabled=!active||b.dataset.filter==="regressed"&&!compared;
  b.setAttribute("aria-pressed",String($("filter").value===b.dataset.filter));
 }
 for(const b of $("tabs").children){
  b.disabled=!active;b.setAttribute("aria-pressed",String(b.dataset.view===view));
 }
 for(const o of $("filter").options)o.disabled=!compared&&["regressed","missing"].includes(o.value);
 $("filter").disabled=$("query").disabled=!active;
 $("copy").disabled=!report||pending;
 $("prev").disabled=pending||!report?.offset;
 $("next").disabled=pending||report?.next_offset==null;
 $("scope").hidden=!endpoint;$("scope").textContent="‹ "+t.back+" · #"+(endpoint||"");
 $("swap").disabled=!$("current").value.trim()||!$("baseline").value.trim();
 $("legend").hidden=view!=="requests";
 document.querySelector("main").setAttribute("aria-busy",String(pending));
}
function select(filter){
 if(filter==="missing"||filter==="regressed")view="endpoints";
 $("filter").value=filter;endpoint=undefined;run();
}
function changeView(v){
 if(v==="requests"&&$("filter").value==="missing")$("filter").value="all";
 view=v;endpoint=undefined;run();
}
function plot(r,span){
 const axis=make("div",null,"axis");axis.setAttribute("aria-hidden","true");
 if(!span||r.ms==null)return axis;
 const band=make("div",null,"band");
 band.style.left=100*r.start_ms/span+"%";band.style.width=100*r.ms/span+"%";
 // TLS 已含在 connect。各階段合計因捨入超過總時間時，只縮小圖形，保留原讀值。
 const measured=phases.reduce((n,k)=>n+(r.timings[k]||0),0);
 for(const k of phases){
  if(!r.timings[k])continue;
  const piece=make("i",null,k);piece.style.width=100*r.timings[k]/Math.max(measured,r.ms)+"%";band.append(piece);
 }
 axis.append(band);return axis;
}
function detail(b,tr,r){
 const open=b.getAttribute("aria-expanded")==="true";
 b.setAttribute("aria-expanded",String(!open));
 if(open){tr.nextElementSibling.remove();return}
 const extra=make("tr",null,"extra"),cell=make("td"),dl=make("dl");
 extra.setAttribute("role","row");cell.setAttribute("role","cell");cell.colSpan=head.children.length;
 for(const k of [...phases,"tls","bytes"]){
  const text=k==="bytes"?r.body_bytes==null?t.unknown:format(BigInt(r.body_bytes))+" B":ms(r.timings[k]);
  const block=make("div");block.append(make("dt",t[k]),make("dd",text));dl.append(block);
 }
 cell.append(dl);extra.append(cell);tr.after(extra);
}
function summary(o){
 const s=o.summary;
 return [s.timed<s.total?t.untimed+" "+(s.total-s.timed):"",s.ignored?t.skipped+" "+s.ignored:"",
  view==="requests"?t.notice:t.regressed+" ≥ "+ms(o.increase_ms)].filter(Boolean).join(" · ");
}
function paint(o){
 const requests=o.view==="requests",s=o.summary;
 const columns=requests?["name","code","start","waterfall","elapsed"]:["name","count","failed","before","after","change"];
 $("caption").textContent=t[o.view];
 head.replaceChildren(...columns.map(k=>{
  const th=make("th",t[k],k==="waterfall"?"plot":"");th.scope="col";th.setAttribute("role","columnheader");return th;
 }));
 const fragment=document.createDocumentFragment();
 for(const r of o.items){
  const tr=make("tr"),th=make("th"),b=make("button");
  th.scope="row";tr.setAttribute("role","row");th.setAttribute("role","rowheader");
  b.append(make("small","#"+r.endpoint),make("code",r.method),make("span",r.kind==="http"?"HTTP":r.kind));
  b.setAttribute("aria-label",[r.method,r.kind,t.group,r.endpoint,requests?t.openRow:t.show,requests?r.index:""].join(" "));
  th.append(b);
  if(r.target)th.append(make("div",r.target+(r.truncated?"…":""),"target"));
  tr.append(th);
  const cell=(key,text,cls)=>{
   const td=make("td",text,cls);td.setAttribute("role","cell");td.dataset.label=t[key];tr.append(td);return td;
  };
  if(requests){
   b.setAttribute("aria-expanded","false");b.onclick=()=>detail(b,tr,r);
   cell("code",r.status>0?r.status:t.failed,r.failed?"bad":"");
   cell("start",ms(r.start_ms));
   const axis=cell("waterfall",null,"plot");axis.append(plot(r,s.span_ms));
   cell("elapsed",ms(r.ms),r.slow?"bad":"");
  }else{
   b.disabled=!r.total;
   b.onclick=()=>{endpoint=r.endpoint;view="requests";$("filter").value="all";run();$("scope").focus()};
   cell("count",r.total);cell("failed",r.failed,r.failed?"bad":"");
   cell("before",r.baseline_total?ms(r.baseline_p95_ms)+" ("+r.baseline_timed+"/"+r.baseline_total+")":"—");
   cell("after",r.total?ms(r.p95_ms)+" ("+r.timed+"/"+r.total+")":"—");
   cell("change",r.total?(r.delta_ms>0?"+":"")+ms(r.delta_ms):t.missing,r.regressed?"bad":"");
  }
  fragment.append(tr);
 }
 rows.replaceChildren(fragment);document.querySelector(".tablebox").scrollTop=0;
 $("range").textContent=o.matched?(o.offset+1)+"–"+(o.offset+o.items.length)+" / "+o.matched:t.noItems;
 for(const b of $("metrics").children)b.lastElementChild.textContent=format(s[b.dataset.filter==="all"?"total":b.dataset.filter]);
 $("p95").textContent=t.p95+" "+ms(s.p95_ms)+"  ·  "+t.span+" "+(s.span_partial?"≥ ":"")+ms(s.span_ms);
 notice(summary(o));
}
function reset(){
 revision++;clearTimeout(timer);pending=false;data=report=job=null;
 demo=false;view="requests";endpoint=undefined;$("query").value="";$("filter").value="all";
 head.replaceChildren();rows.replaceChildren();$("range").textContent=$("p95").textContent="";
 for(const b of $("metrics").children)b.lastElementChild.textContent="—";
 controls();
}
// 桌面橋接一次只接受一個工作。保留最後的搜尋條件，忽略過期結果。
let sending=false;
async function drain(){
 if(sending)return;
 sending=true;
 try{
  while(job){
   const {id,request}=job;job=null;
   try{
    const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"har_report",arguments:{request}}};
    const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
    if(id!==revision)continue;
    if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent)throw Error();
    report=reply.result.structuredContent;paint(report);
   }catch{
    if(id===revision){reset();notice(t.invalid,true);open(true)}
   }finally{if(id===revision){pending=false;controls()}}
  }
 }finally{sending=false}
}
function run(offset=0){
 clearTimeout(timer);
 if(!data)return;
 const request=JSON.stringify({...data,view,endpoint,offset,limit:10,query:$("query").value,filter:$("filter").value});
 if(new TextEncoder().encode(request).length>65536){reset();notice(t.large,true);open(true);return}
 job={id:++revision,request};pending=true;controls();notice(t.busy);drain();
}
function open(show){
 $("open").textContent=show?t.close:t.import;$("open").setAttribute("aria-expanded",String(show));
 $("editor").hidden=!show;
 if(show)$("current").focus();else $("open").focus({preventScroll:true});
}
function compact(source){
 // 保留計時與比對需要的欄位。大型 HAR 的標頭與回應本文不經桌面通道。
 const raw=JSON.parse(source.trim());
 const entries=raw.log.entries.map(({startedDateTime,time,request,response,timings={}})=>{
  const {method,url}=request,{status,bodySize}=response;
  const {blocked,dns,connect,ssl,send,wait,receive}=timings;
  if(typeof url!=="string")throw Error();
  const u=new URL(url);
  const clean=["http:","https:"].includes(u.protocol)?u.origin+u.pathname:u.protocol;
  return {startedDateTime,time,request:{method,url:clean},response:{status,bodySize},timings:{blocked,dns,connect,ssl,send,wait,receive}};
 });
 return JSON.stringify({log:{entries}});
}
function analyze(){
 reset();
 const now=$("current").value,base=$("baseline").value;
 if(!now.trim())return notice(t.need,true);
 if([now,base].some(s=>s.length>8388608||new TextEncoder().encode(s).length>8388608))return notice(t.large,true);
 try{
  data={current:compact(now),baseline:base.trim()?compact(base):undefined,slow_ms:$("slow").valueAsNumber,
   increase_ms:$("increase").valueAsNumber,show_paths:$("paths").checked};
 }catch{return notice(t.invalid,true)}
 open(false);run();
}
function example(){
 const archive=spec=>JSON.stringify({log:{entries:spec.map(([path,start,time,status=200,connect=0,wait=.65])=>({
  startedDateTime:new Date(Date.UTC(2026,0,1)+start).toISOString(),time,
  request:{method:path.includes("models")||!path.startsWith("/v1")&&path!=="/mcp"?"GET":"POST",url:"https://example.test"+path},
  response:{status,bodySize:status===304?0:time*8},
  timings:{blocked:6,dns:connect?7:-1,connect:connect||-1,ssl:connect?11:-1,send:4,wait:Math.round((time-connect-(connect?17:10))*wait),
   receive:time-connect-(connect?17:10)-Math.round((time-connect-(connect?17:10))*wait)}
 }))}});
 reset();demo=true;
 data={current:archive([["/v1/models",0,105,200,35],["/v1/chat/completions",70,1480,200,48,.74],["/v1/embeddings",205,510,200,32],
  ["/assets/app.css",230,90,304],["/v1/responses",410,430,429,0,.89],["/v1/chat/completions",640,950,200,0,.29],
  ["/api/catalog",750,240,200,0,.52],["/mcp",960,345]]),
  baseline:archive([["/v1/models",0,142],["/v1/chat/completions",60,820],["/v1/responses",90,500],["/v1/embeddings",150,470],
  ["/assets/app.css",200,100],["/mcp",350,305],["/legacy",490,163]]),slow_ms:1000,increase_ms:100,show_paths:false};
 if(!$("editor").hidden)open(false);run();
}
$("open").onclick=()=>open($("editor").hidden);
$("editor").onsubmit=e=>{e.preventDefault();analyze()};
$("editor").oninput=()=>{reset();notice(t.edited)};
$("clear").onclick=()=>{$("editor").reset();reset();notice(t.need);$("current").focus()};
$("example").onclick=example;
$("swap").onclick=()=>{
 const a=$("current"),b=$("baseline");[a.value,b.value]=[b.value,a.value];$("editor").requestSubmit();
};
$("filter").onchange=()=>select($("filter").value);
for(const b of $("tabs").children)b.onclick=()=>changeView(b.dataset.view);
$("scope").onclick=()=>{changeView("endpoints");$("tabs").lastElementChild.focus()};
$("query").oninput=()=>{
 clearTimeout(timer);revision++;job=null;pending=true;controls();
 timer=setTimeout(()=>run(),230);
};
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing)run()};
$("prev").onclick=()=>run(Math.max(0,report.offset-10));
$("next").onclick=()=>run(report.next_offset);
$("copy").onclick=async()=>{
 const id=revision;
 try{
  if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
  if(id===revision)notice(t.saved);
 }catch{if(id===revision)notice(t.copyFailed,true)}
 if(id===revision)copyTimer=setTimeout(()=>notice(summary(report)),2400);
};
$("editor").onkeydown=e=>{
 if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)&&!e.isComposing&&!e.repeat){e.preventDefault();$("editor").requestSubmit()}
};
example();
})();
