"use strict";
(() => {
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const lang = navigator.language.split("-")[0];
const words = {
 zh:"環境設定比對|載入範例|清除|比對|基準 .env|目標 .env|對調|比對結果|複製本頁報表|每行一筆 KEY=value。重複時採最後一行。點行號定位名稱。輸入以明文顯示，報表不含設定值。|環境變數差異明細|上一頁|下一頁|變數|狀態|基準行號|目標行號|全部|待檢查|缺少|多出|值不同|相同|重複定義|目標空值|尚未比對|查無符合項目|請在 AgenticOS 開啟|請檢查設定格式及大小|已複製本頁報表|無法複製報表|設定已變更，請重新比對|範例資料|設定合計超過 64 KiB|比對中…",
 en:"Compare .env Files|Example|Clear|Compare|Base .env|Target .env|Swap|Results|Copy page report|One KEY=value per line. Last definition wins. Select a line number to locate the key. Inputs are visible. Values are excluded from reports.|Variable differences|Previous|Next|Variable|Status|Base line|Target line|All|Review|Missing|Extra|Changed|Same|Duplicates|Empty target|No comparison yet|No matches|Open in AgenticOS|Check your input format and size|Page report copied|Copy failed|Input changed. Compare again.|Example data|Request exceeds 64 KiB|Comparing…",
 ja:"環境設定の比較|例を読み込む|クリア|比較|基準 .env|対象 .env|入れ替え|比較結果|このページをコピー|1 行に KEY=value を記入。最後の定義を採用します。行番号で移動できます。入力値は画面に表示され、レポートには含まれません。|変数の差分|前へ|次へ|変数|状態|基準行|対象行|すべて|要確認|不足|追加|変更|同じ|重複定義|対象が空|未比較|該当なし|AgenticOS で開いてください|入力の形式とサイズを確認してください|コピーしました|コピーできません|入力を変更しました。再度比較してください。|サンプルデータ|64 KiB を超えています|比較中…",
 ko:"환경 설정 비교|예제 불러오기|지우기|비교|기준 .env|대상 .env|바꾸기|비교 결과|이 페이지 복사|한 줄에 KEY=value 하나씩 입력하세요. 마지막 값이 적용됩니다. 줄 번호로 이동할 수 있습니다. 입력값은 화면에 표시되며 보고서에서는 제외됩니다.|변수 차이|이전|다음|변수|상태|기준 줄|대상 줄|전체|검토|누락|추가|변경|같음|중복 정의|대상 빈 값|비교 전|일치 항목 없음|AgenticOS에서 여세요|입력 형식과 크기를 확인하세요|보고서 복사됨|복사 실패|입력이 변경되었습니다. 다시 비교하세요.|예제 데이터|64 KiB 초과|비교 중…"
};
const t = (words[lang] || words.en).split("|");
document.documentElement.lang = words[lang] ? navigator.language : "en";
document.title = t[0];
["title","demo","clear","run","baseLabel","targetLabel","swap","results","copy","hint","caption","prev","next"]
    .forEach((id,i) => $(id).textContent = (id==="swap"?"⇅ ":"")+t[i]);
const headers = t.slice(13,17);
document.querySelectorAll("thead th").forEach((th,i)=>th.textContent=headers[i]);
const filters = ["all","review","missing","extra","changed","same","duplicates","empty"];
const label = key => t[17+filters.indexOf(key)];
const tbody = document.querySelector("tbody");
const node = (tag,text="") => {
    const e=document.createElement(tag);
    e.textContent=text;
    return e;
};
let revision=0, report=null, busy=false;
for (const key of filters) {
    const button=node("button",label(key));
    button.dataset.filter=key;
    button.append(node("strong","—"));
    button.onclick=()=>run(key);
    $("metrics").append(button);
}
function status(message,error=false) {
    $("status").textContent=message;
    $("status").classList.toggle("error",error);
}
function controls() {
    $("run").disabled=busy;
    $("copy").disabled=busy||!report;
    $("prev").disabled=busy||!report?.offset;
    $("next").disabled=busy||report?.next_offset==null;
    for (const button of $("metrics").children) {
        const key=button.dataset.filter;
        button.disabled=busy||!report;
        button.setAttribute("aria-pressed",String(key===(report?.filter||"all")));
        const value=report?.summary[key==="all"?"total":key];
        const n=button.querySelector("strong");
        n.textContent=value??"—";
        n.classList.toggle("zero",!value);
    }
}
function reset(message) {
    revision++;
    busy=false;
    report=null;
    tbody.replaceChildren();
    $("range").textContent="";
    $("empty").hidden=false;
    $("empty").textContent=t[25];
    status(message);
    controls();
}
function locate(id,line,key) {
    const input=$(id), lines=input.value.split("\n");
    const start=lines.slice(0,line-1).reduce((n,s)=>n+s.length+1,0)+lines[line-1].split("=",1)[0].lastIndexOf(key);
    input.focus();
    input.setSelectionRange(start,start+key.length);
    input.scrollTop=(line-1)*parseFloat(getComputedStyle(input).lineHeight)-input.clientHeight/2;
}
function draw(r) {
    const fragment=document.createDocumentFragment();
    for (const item of r.items) {
        const row=node("tr"), name=node("th",item.name), state=node("td",label(item.status));
        row.dataset.key=item.name;
        row.dataset.state=item.status;
        name.scope="row";
        state.dataset.label=headers[1];
        if(item.duplicate)state.append(node("small",label("duplicates")));
        if(item.target_empty)state.append(node("small",label("empty")));
        row.append(name,state);
        for (const id of ["base","target"]) {
            const cell=node("td"), lines=item[id+"_lines"];
            cell.dataset.label=headers[id==="base"?2:3];
            if (!lines.length) cell.textContent="—";
            lines.forEach((line,i)=>{
                if(i)cell.append(" · ");
                const b=node("button",line);
                b.setAttribute("aria-label",item.name+" · "+cell.dataset.label+" "+line);
                b.onclick=()=>locate(id,line,item.name);
                cell.append(b);
            });
            row.append(cell);
        }
        fragment.append(row);
    }
    tbody.replaceChildren(fragment);
    tbody.closest(".wrap").scrollTop=0;
    $("empty").hidden=!!r.items.length;
    $("empty").textContent=t[26];
    $("range").textContent=r.matched?(r.offset+1)+"–"+(r.offset+r.items.length)+" / "+r.matched:"0 / 0";
}
async function run(filter="all",offset=0,demo=false) {
    if(busy)return;
    if(!host){status(t[27],true);return;}
    const request=JSON.stringify({base:$("base").value,target:$("target").value,filter,offset,limit:12});
    if(new TextEncoder().encode(request).length>65536){status(t[33],true);return;}
    const id=++revision;
    const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"env_compare",arguments:{request}}};
    busy=true;
    controls();
    status(t[34]);
    try {
        const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
        if(id!==revision)return;
        if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent) {
            status(lang==="zh" && reply.result?.content?.[0]?.text || t[28],true);
            return;
        }
        report=reply.result.structuredContent;
        draw(report);
        status((demo?t[32]+" · ":"")+label(report.filter)+" "+$("range").textContent);
    } catch { if(id===revision)status(t[27],true); }
    finally { if(id===revision){busy=false;controls();} }
}
$("run").onclick=()=>run();
$("prev").onclick=()=>run(report.filter,Math.max(0,report.offset-report.page_size));
$("next").onclick=()=>run(report.filter,report.next_offset);
$("clear").onclick=()=>{
    $("base").value=$("target").value="";
    reset("");
    $("base").focus();
};
$("swap").onclick=()=>{
    [$("base").value,$("target").value]=[$("target").value,$("base").value];
    reset("");
    run();
};
$("copy").onclick=async()=>{
    const id=revision;
    try {
        if(await host.postMessage("clip\n"+JSON.stringify(report))!=="OK")throw Error();
        if(id===revision)status(t[29]);
    } catch { if(id===revision)status(t[30],true); }
};
for (const id of ["base","target"]) $(id).oninput=()=>reset(t[31]);
$("demo").onclick=()=>{
    $("base").value="MODE=dev\nPORT=3000\nREGION=west\nCACHE=on";
    $("target").value="MODE=prod\nPORT=8000\nPORT=3000\nCACHE=\nTRACE=1";
    reset("");
    run("all",0,true);
};
$("demo").click();
})();
