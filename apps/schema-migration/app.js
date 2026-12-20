"use strict";
(() => {
const host = window.webkit?.messageHandlers?.documentEditor;
const $ = id => document.getElementById(id);
const lang = navigator.language.split("-")[0];
const labels = {
 zh:"規格遷移測試|載入範例|複製本頁 JSON|執行測試|原規格|新規格|樣本 JSONL（每行一筆）|⇅ 對調|驗證結果|全部|新拒絕|新通過|皆通過|皆拒絕|行號|狀態|原規格問題|新規格問題|按數字篩選，按行號選取樣本。僅列首個問題。結果只適用這批樣本。|上一頁|下一頁|樣本|原通過|現通過|根節點|路徑過長|測試中…|請在 AgenticOS 內開啟並重試。|已變更，請重新測試。|請檢查規格及樣本的 JSON 格式。|已複製本頁報告。|無符合資料|範例資料|明細|請求超過 64 KiB。|無法複製，請縮小報告。",
 en:"Schema Migration Test|Load example|Copy page JSON|Run test|Original schema|New schema|Samples · one JSON value per line|⇅ Swap|Results|All|Newly rejected|Newly accepted|Pass both|Fail both|Line|Status|Original issue|New issue|Filter with counts or select a line to locate a sample. Only the first issue is shown. Results apply to these samples only.|Previous|Next|Samples|Passed before|Passed now|Root|Path too long|Testing…|Open in AgenticOS and try again.|Inputs changed. Run again.|Check the schemas and JSON samples.|Page report copied.|No matches|Example data|Details|Request exceeds 64 KiB.|Could not copy. Reduce the report size.",
 ja:"スキーマ移行テスト|例を読み込む|このページの JSON をコピー|テストを実行|元のスキーマ|新しいスキーマ|サンプル JSONL（1 行 1 件）|⇅ 入れ替え|検証結果|すべて|新たに失敗|新たに成功|両方成功|両方失敗|行番号|状態|元の問題|新しい問題|件数で絞り込み、行番号でサンプルを選択。最初の問題のみ表示します。結果はこのサンプルだけに適用されます。|前へ|次へ|サンプル|以前の成功|現在の成功|ルート|パスが長すぎます|テスト中…|AgenticOS で開き直してください。|入力を変更しました。再実行してください。|スキーマと JSON を確認してください。|ページをコピーしました。|一致なし|サンプルデータ|詳細|リクエストは 64 KiB までです。|コピーできません。レポートを小さくしてください。",
 ko:"스키마 이전 테스트|예제 불러오기|현재 페이지 JSON 복사|테스트 실행|이전 스키마|새 스키마|JSONL 샘플 (한 줄에 하나)|⇅ 바꾸기|검증 결과|전체|새로 거부|새로 통과|모두 통과|모두 거부|줄 번호|상태|이전 문제|새 문제|숫자로 필터링하고 줄 번호로 샘플을 선택합니다. 첫 번째 문제만 표시합니다. 이 샘플에만 적용됩니다.|이전|다음|샘플|이전 통과|현재 통과|루트|경로가 너무 깁니다|테스트 중…|AgenticOS에서 다시 여세요.|입력이 변경되었습니다. 다시 실행하세요.|스키마와 JSON을 확인하세요.|페이지를 복사했습니다.|일치 항목 없음|예제 데이터|상세 정보|요청이 64 KiB를 초과했습니다.|복사할 수 없습니다. 보고서 크기를 줄이세요."
};
const t = (labels[lang] || labels.en).split("|");
document.documentElement.lang = labels[lang] ? navigator.language : "en";
document.title = t[0];
for (const [id,i] of Object.entries({title:0,example:1,copy:2,run:3,beforeLabel:4,swap:7,heading:8,all:9,hint:18,prev:19,next:20,caption:33})) $(id).textContent = t[i];
document.querySelector('[for="after"]').textContent = t[5];
document.querySelector('[for="samples"]').textContent = t[6];
const states = ["regressed","accepted","passed","rejected"];
const filters = {all:$("all")};
const rows = document.querySelector("tbody");
const samples = $("samples");
let revision=0, report=null, previous=[], busy=false;
function node(tag,text="") {
    const n=document.createElement(tag);
    n.textContent=text;
    return n;
}
function status(text,error=false) {
    $("status").textContent=text;
    $("status").classList.toggle("error",error);
}
for (let i=14;i<=17;i++) {
    const th=node("th",t[i]);
    th.scope="col";
    th.setAttribute("role","columnheader");
    document.querySelector("thead tr").append(th);
}
states.forEach((key,i)=>{
    const b=node("button",t[i+10]);
    b.dataset.state=key;
    b.append(node("strong","—"));
    filters[key]=b;
    document.querySelector(".metrics").append(b);
});
for (const [key,b] of Object.entries(filters)) b.onclick=()=>run(report?.filter===key?"all":key);
function controls() {
    $("copy").disabled=busy || !report;
    $("prev").disabled=busy || !previous.length;
    $("next").disabled=busy || report?.next_offset==null;
    $("run").disabled=busy;
    for (const [key,b] of Object.entries(filters)) {
        b.setAttribute("aria-pressed",String(key===(report?.filter || "all")));
        b.disabled=busy || !report;
    }
}
function edit() {
    revision++;
    busy=false;report=null;previous=[];
    rows.replaceChildren();
    $("summary").textContent=$("range").textContent="";
    for (const key of states) filters[key].lastChild.textContent="—";
    controls();
    status(t[28]);
}
function locate(line) {
    const list=samples.value.split("\n");
    const start=list.slice(0,line-1).reduce((n,s)=>n+s.length+1,0);
    samples.focus();
    samples.setSelectionRange(start,start+list[line-1].length);
    samples.scrollTop=(line-1)*parseFloat(getComputedStyle(samples).lineHeight);
}
function render(data) {
    const s=data.summary;
    $("summary").textContent=t[21]+" "+s.total+"  ·  "+t[22]+" "+s.before_passed+"  →  "+t[23]+" "+s.after_passed;
    for(const key of states) filters[key].lastChild.textContent=s[key];
    const fragment=document.createDocumentFragment();
    for(const item of data.items) {
        const tr=node("tr"),th=node("th"),button=node("button",item.line);
        tr.setAttribute("role","row");
        th.scope="row";th.setAttribute("role","rowheader");
        button.setAttribute("aria-label",t[14]+" "+item.line);
        button.onclick=()=>locate(item.line);
        th.append(button);
        const state=node("td",t[10+states.indexOf(item.status)]);
        state.dataset.state=item.status;
        tr.append(th,state);
        for(const issue of [item.before,item.after]) {
            const td=node("td",issue?.keyword ?? "—");
            if(issue) td.append(node("code",issue.pointer===null?t[25]:issue.pointer || t[24]));
            tr.append(td);
        }
        Array.from(tr.children).forEach((cell,i)=>{
            cell.dataset.label=t[i+14];
            if(i)cell.setAttribute("role","cell");
        });
        fragment.append(tr);
    }
    rows.replaceChildren(fragment);
    document.querySelector(".tablebox").scrollTop=0;
    $("range").textContent=data.matched ? [data.offset+1,data.offset+data.items.length].join("–")+" / "+data.matched : t[31];
}
async function run(filter="all",offset=0,history=[],demo=false) {
    if(busy)return;
    if(!host){status(t[27],true);return;}
    const before=$("before").value, after=$("after").value;
    // 只檢查各份文件是否完整，將數字與重複鍵原樣送至共用驗證器。
    try { JSON.parse(before);JSON.parse(after); } catch { status(t[29],true);return; }
    const body=JSON.stringify({samples_jsonl:samples.value,filter,offset,limit:8});
    const request='{"before":'+before+',"after":'+after+','+body.slice(1);
    if(new TextEncoder().encode(request).length>65536){status(t[34],true);return;}
    const id=++revision;
    const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"schema_migration",arguments:{request}}};
    busy=true;controls();status(t[26]);
    try {
        const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
        if(revision!==id)return;
        if(reply.id!==id || !reply.result?.structuredContent || reply.result.isError){
            status(lang==="zh" && reply.result?.content?.[0]?.text || t[29],true);return;
        }
        report=reply.result.structuredContent;
        previous=history;
        render(report);
        status((demo?t[32]+" · ":"")+t[10]+" "+report.summary.regressed+" · "+t[11]+" "+report.summary.accepted+" · "+$("range").textContent);
    } catch { if(id===revision)status(t[27],true); }
    finally { if(id===revision){ busy=false;controls(); } }
}
$("run").onclick=()=>run();
$("prev").onclick=()=>run(report.filter,previous.at(-1),previous.slice(0,-1));
$("next").onclick=()=>run(report.filter,report.next_offset,[...previous,report.offset]);
$("copy").onclick=async()=>{
    const id=revision;
    try {
        if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
        if(id===revision)status(t[30]);
    } catch {if(id===revision)status(t[35],true);}
};
$("swap").onclick=()=>{
    const a=$("before"),b=$("after");
    [a.value,b.value]=[b.value,a.value];
    edit();run();
};
for(const id of ["before","after","samples"]) $(id).addEventListener("input",edit);
document.addEventListener("keydown",e=>{
    if((e.ctrlKey||e.metaKey) && e.key==="Enter" && !e.isComposing && !e.repeat){e.preventDefault();run();}
});
function example() {
    const schema=(min,max)=>'{"type":"object",\n "required":["qty"],\n "properties":{"qty":{\n   "type":"integer",\n   "minimum":'+min+',"maximum":'+max+'}}}';
    $("before").value=schema(0,10);
    $("after").value=schema(1,20);
    samples.value='{"qty":5}\n{"qty":0}\n{"qty":12}\n{"qty":"1"}\n{}\n{"qty":10}';
    edit();run("all",0,[],true);
}
$("example").onclick=example;
example();
})();
