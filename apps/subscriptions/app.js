"use strict";
(() => {
const host = window.webkit?.messageHandlers?.documentEditor;
const $ = id => document.getElementById(id);
const language = navigator.language.split("-")[0];
const labels = {
 zh:"訂閱行事曆|複製設定|更新試算|訂閱清單|年度|服務名稱|金額|週期|首次扣款|截止日（選填）|每週|每月|每季|每年|移除|＋ 新增訂閱|匯入與保存|關閉視窗後不保留輸入。請複製設定自行保存，下次可貼回載入。|訂閱設定 JSON|載入並取代|全年合計|全年|扣款明細|上一頁|下一頁|點月份查看明細。短月取月底，下次仍按原始日期扣款。|已複製設定|請從 AgenticOS 開啟並重試。|清單已變更，請更新試算。|請檢查 JSON 欄位與內容。|請輸入 1 至 48 個可見字元。|請填正額，最多九位整數、兩位小數。|請輸入有效日期，截止日不可早於首次扣款。|請輸入 1 至 9999 的年份。|這段期間沒有扣款|雲端空間|音樂|雜誌|範例，可直接修改。|計算中…|筆",
 en:"Subscription Calendar|Copy settings|Update forecast|Subscriptions|Year|Service|Amount|Cycle|First charge|Through (optional)|Weekly|Monthly|Quarterly|Yearly|Remove|+ Add subscription|Import and save|Copy settings to keep a list before closing. Paste it here to restore it.|Settings JSON|Load and replace|Annual total|Full year|Charges|Previous|Next|Select a month for details. Short months use the last day, then return to the original date.|Settings copied|Open in AgenticOS and try again.|List changed. Update the forecast.|Check the JSON fields and values.|Enter 1 to 48 visible characters.|Use a positive amount with up to 9 digits and 2 decimals.|Enter valid dates in order.|Enter a year from 1 to 9999.|No charges in this period|Cloud storage|Music|Magazine|Edit these examples to begin.|Calculating…|charges",
 ja:"サブスクカレンダー|設定をコピー|再計算|サブスク一覧|年|サービス|金額|周期|初回支払日|終了日（任意）|毎週|毎月|3か月ごと|毎年|削除|＋ 追加|読み込みと保存|閉じる前に設定をコピーして保存し、次回ここに貼り付けます。|設定 JSON|読み込んで置換|年間合計|年間|支払い明細|前へ|次へ|月を選ぶと明細を表示します。該当日がない月は月末に調整し、次は元の日付を使います。|コピーしました|AgenticOS で開いて再試行してください。|再計算してください。|JSON の項目と内容を確認してください。|1～48 文字で入力してください。|整数 9 桁、小数 2 桁までの正の金額を入力してください。|日付と順序を確認してください。|1～9999 年を入力してください。|支払いはありません|クラウド|音楽|雑誌|例を編集できます。|計算中…|件",
 ko:"구독 달력|설정 복사|다시 계산|구독 목록|연도|서비스|금액|주기|첫 결제일|종료일 (선택)|매주|매월|분기별|매년|삭제|＋ 구독 추가|가져오기 및 저장|창을 닫기 전에 설정을 복사해 두고 다음에 여기에 붙여 넣으세요.|설정 JSON|불러와서 바꾸기|연간 합계|연간|결제 내역|이전|다음|월을 선택하면 내역을 볼 수 있습니다. 짧은 달은 말일에 결제하고 다음은 원래 날짜를 사용합니다.|복사했습니다|AgenticOS에서 다시 시도하세요.|목록이 바뀌었습니다. 다시 계산하세요.|JSON 형식과 값을 확인하세요.|1~48자로 입력하세요.|정수 9자리와 소수 2자리 이내의 양수를 입력하세요.|날짜와 순서를 확인하세요.|1~9999년을 입력하세요.|결제 없음|클라우드|음악|잡지|예시를 수정하세요.|계산 중…|건"
};
const t = (labels[language] || labels.en).split("|");
document.documentElement.lang = labels[language] ? navigator.language : "en";
document.title = t[0];
for (const [selector,index] of Object.entries({
 "#title":0,"#copy":1,"#run":2,"#apply":2,"#plans":3,"[for=year]":4,"#add":15,"summary":16,
 "#note":17,"[for=json]":18,"#load":19,"#calendar":20,"#all":21,"#prev":23,"#next":24,"#hint":25
})) document.querySelector(selector).textContent = t[index];

const cycles = ["weekly","monthly","quarterly","yearly"];
const rows = $("rows"), plan = $("plan"), limit = 6;
const money = new Intl.NumberFormat(document.documentElement.lang,{minimumFractionDigits:2,maximumFractionDigits:2});
const monthName = n => language==="en" || !labels[language] ?
    ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"][n-1] : n + (language==="ko"?"월":"月");
let serial = 0, revision = 0, active = null, busy = false;
function make(tag,text="") {
    const node = document.createElement(tag);
    node.textContent = text;
    return node;
}
function status(text,bad=false) {
    $("status").textContent = text;
    $("status").classList.toggle("bad",bad);
}
function controls() {
    $("add").disabled = rows.childElementCount >= 24;
    $("count").textContent = rows.childElementCount + " / 24";
    rows.querySelectorAll(".remove").forEach(b=>b.disabled = rows.childElementCount===1);
    $("copy").disabled = !active || busy;
    $("forecast").setAttribute("aria-busy",String(busy));
    $("run").disabled = $("apply").disabled = $("load").disabled = busy;
}
function edit() {
    revision++;
    active = null;
    $("forecast").hidden = true;
    status(t[28]);
    controls();
}
function linkError(field, message) {
    const error = $(field.id+"-error");
    field.setAttribute("aria-invalid",String(!!message));
    if (message) field.setAttribute("aria-describedby",error.id);
    else field.removeAttribute("aria-describedby");
    error.textContent = message;
}
function validate(field,show) {
    let message = "";
    const value = field.value.trim();
    if (field.name==="year" && (!value || Number(value)<1 || !field.validity.valid)) message=t[33];
    if (field.name==="name" && (!value || [...value].length>48 || /[\u0000-\u001f\u007f-\u009f]/.test(field.value))) message=t[30];
    if (field.name==="amount" && (!field.validity.valid || !(Number(value)>0))) message=t[31];
    if (field.type==="date" && !field.validity.valid) message=t[32];
    if (show || !message) linkError(field,message);
    return !message;
}
function errorsFor(field) {
    const error = make("div");
    error.className="error";
    error.id=field.id+"-error";
    field.after(error);
    field.setAttribute("aria-invalid","false");
    let edited=false;
    field.addEventListener("input",()=>{edited=true});
    field.addEventListener("blur",()=>{if(edited)validate(field,true)});
    field.addEventListener("invalid",()=>validate(field,true));
}
errorsFor($("year"));
function add(item) {
    const group = make("fieldset");
    group.className="entry";
    const id = "entry-"+(++serial)+"-";
    const legend = make("legend");
    group.append(legend);
    const fields = {};
    for (const [i,key] of ["name","amount","cycle","start","through"].entries()) {
        const box = make("div"), label = make("label",t[5+i]+(key==="through"?"":" *"));
        const field = fields[key] = make(key==="cycle"?"select":"input");
        field.id=label.htmlFor=id+key;
        field.name=key;
        field.required=key!=="through";
        if(key==="cycle") cycles.forEach((v,n)=>field.add(new Option(t[10+n],v)));
        if(key==="amount") { field.inputMode="decimal";field.pattern="[0-9]{1,9}([.][0-9]{1,2})?" }
        if(key==="start" || key==="through") { field.type="date";field.min="0001-01-01";field.max="9999-12-31" }
        field.value=item[key]??"";
        box.append(label,field);
        errorsFor(field);
        if(key==="name") {
            const line=make("div"), remove=make("button","×");
            line.className="service";
            remove.className="remove";remove.type="button";remove.title=t[14];
            remove.onclick=()=>{
                const target=group.nextElementSibling||group.previousElementSibling;
                group.remove();renumber();edit();
                target?.querySelector("input").focus();
            };
            line.append(box,remove);
            group.append(line);
        } else group.append(box);
    }
    const constrain=()=>{fields.through.min=fields.start.value||"0001-01-01";validate(fields.through,false)};
    rows.append(group);
    constrain();
    fields.start.addEventListener("input",constrain);
    return fields.name;
}
function renumber() {
    [...rows.children].forEach((g,i)=>{
        g.querySelector("legend").textContent=t[3]+" "+(i+1);
        g.querySelector(".remove").setAttribute("aria-label",t[14]+" "+(i+1));
    });
}
function populate(data) {
    $("year").value=data.year;
    rows.replaceChildren();
    data.items.forEach(add);
    renumber();controls();
}
function read() {
    const items=[...rows.children].map(g=>Object.fromEntries(
        [...g.elements].filter(el=>el.name && el.value).map(el=>[el.name,el.value.trim()])));
    return {year:Number($("year").value),items};
}
function render(r) {
    const focus = document.activeElement?.dataset.month;
    $("annual").textContent=money.format(r.annual_total);
    $("all").setAttribute("aria-pressed",String(!r.month));
    const peak = Math.max(...r.months.map(m=>Number(m.amount)));
    const buttons = r.months.map(m=>{
        const b=make("button"), bar=make("span"), ink=make("i");
        b.type="button"; b.dataset.month=m.month;
        b.title=monthName(m.month)+" · "+money.format(m.amount)+" · "+m.count+" "+t[40];
        b.setAttribute("aria-label",b.title);
        b.setAttribute("aria-pressed",String(m.month===r.month));
        bar.className="bar";bar.setAttribute("aria-hidden","true");
        ink.style.blockSize=Number(m.amount)?Math.max(3,100*Number(m.amount)/peak)+"%":"0";
        bar.append(ink); b.append(bar,monthName(m.month));
        b.onclick=()=>run(active,m.month);
        return b;
    });
    $("months").replaceChildren(...buttons);
    if(focus) buttons[Number(focus)-1].focus({preventScroll:true});
    $("period").textContent=(r.month?monthName(r.month):t[21])+" · "+r.groups+" "+t[40];
    $("subtotal").textContent=money.format(r.subtotal);
    $("events").replaceChildren(...r.items.map(item=>{
        const li=make("li"), date=make("time",item.date);
        date.dateTime=item.date;
        li.append(date,make("span",item.name),make("b",money.format(item.amount)));
        return li;
    }));
    if(!r.groups) $("events").append(make("li",t[34]));
    $("pages").hidden=r.groups<=limit;
    $("position").textContent=(r.offset+1)+"–"+(r.offset+r.items.length)+" / "+r.groups;
    $("prev").disabled=!r.offset;
    $("next").disabled=r.next_offset===null;
    $("prev").onclick=()=>run(active,r.month,Math.max(0,r.offset-limit));
    $("next").onclick=()=>run(active,r.month,r.next_offset);
    $("forecast").hidden=false;
}
async function run(data,month=null,offset=0,replace=false,example=false) {
    if(busy || !data) return;
    const id=++revision;
    busy=true;controls();status(t[39]);
    try {
        const request=JSON.stringify({...data,month,offset,limit});
        const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"subscription_calendar",arguments:{request}}};
        const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify(rpc)));
        if(id!==revision) return;
        if(reply.id!==id || reply.result?.isError || !reply.result?.structuredContent) {
            status(language==="zh" && reply.result?.content?.[0]?.text || t[29],true);return;
        }
        if(replace) {populate(data);$("json").value=""}
        active=data;
        busy=false;controls();
        render(reply.result.structuredContent);
        status(example?t[38]:"");
    } catch { if(id===revision)status(t[27],true) }
    finally { busy=false;controls() }
}
plan.addEventListener("input",e=>{
    if(e.target===$("json")){ revision++;status("");return }
    validate(e.target,false);
    edit();
});
plan.onsubmit=e=>{
    e.preventDefault();
    const bad=[...plan.querySelectorAll("input,select")].filter(el=>!validate(el,true));
    if(bad.length) {bad[0].focus();return}
    run(read());
};
$("all").onclick=()=>run(active);
$("add").onclick=()=>{
    const year=String($("year").value).padStart(4,"0");
    const field=add({cycle:"monthly",start:year+"-01-01"});
    renumber();edit();field.focus();
};
$("load").onclick=()=>{
    try {
        const data=JSON.parse($("json").value);
        if(!data || !Array.isArray(data.items) || Object.keys(data).some(k=>!["items","year"].includes(k)) ||
           data.items.some(i=>!i || typeof i.name!=="string" || /[\r\n]/.test(i.name) ||
             typeof i.amount!=="string" || i.amount.trim()!==i.amount)) throw Error();
        run(data,null,0,true);
    } catch {status(t[29],true)}
};
$("copy").onclick=async()=>{
    const id=revision;
    try {
        if(await host.postMessage("clip\n"+JSON.stringify(active))!=="OK")throw Error();
        if(id===revision)status(t[26]);
    } catch {if(id===revision)status(t[27],true)}
};
const year=globalThis.Temporal?.Now.plainDateISO().year ?? new Date().getFullYear();
const sample={year,items:[
    {name:t[35],amount:"90",cycle:"monthly",start:year+"-01-31"},
    {name:t[36],amount:"149",cycle:"monthly",start:year+"-01-05"},
    {name:t[37],amount:"320",cycle:"quarterly",start:year+"-03-12"}
]};
populate(sample);edit();run(sample,null,0,false,true);
})();
