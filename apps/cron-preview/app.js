"use strict";
(() => {
const strings = {
  zh: [
    "排程預覽", "依鐘面時間計算，不套用夏令時間，也不會執行工作。",
    "常用排程", "Cron 運算式", "起點（不含）", "預覽筆數（1–32）", "現在", "預覽", "後續執行時間", "複製清單",
    "分鐘　小時　日期　月份　星期", "填寫方式",
    "用 * 表示每個值，逗號分隔多個值，連字號指定範圍。*/15 表示每隔 15 個單位。\n星期日用 0 或 7。日期和星期都指定時，符合任一條件即列出。\n可使用英文月份和星期的前三個字母。只填排程，不含指令。",
    "自訂|每 15 分鐘|每小時整點|每天午夜|週一至週五早上 9 點|每週一早上 9 點|每月 1 日早上 9 點|每年元旦",
    "請輸入五欄排程或常用別名。", "請檢查欄位", "請輸入有效的日期和時間。", "請輸入 1 至 32 的整數。", "沒有更多符合的日期。", "設定已變更，請重新預覽。", "已複製", "請手動複製下方清單。"
  ],
  en: [
    "Cron Preview", "Uses wall time without daylight saving adjustments. No jobs run.",
    "Presets", "Cron expression", "Start after", "Occurrences (1–32)", "Now", "Preview", "Upcoming runs", "Copy list",
    "Minute · Hour · Day · Month · Weekday", "Syntax",
    "Use * for every value, commas for lists and hyphens for ranges. */15 means every 15 units.\nSunday is 0 or 7. When both day and weekday are restricted, either can match.\nUse three-letter English names for months and weekdays. Omit the command.",
    "Custom|Every 15 minutes|Every hour|Daily at midnight|Weekdays at 09:00|Mondays at 09:00|First of the month at 09:00|New Year’s Day",
    "Enter five fields or a supported alias.", "Check field", "Enter a valid date and time.", "Enter a whole number from 1 to 32.", "No further dates match.", "Settings changed. Preview again.", "Copied", "Copy the list below manually."
  ],
  ja: [
    "Cron 実行予定", "夏時間を考慮せず、時計の表示に基づき計算します。ジョブは実行されません。",
    "プリセット", "Cron 式", "起点（含まない）", "表示件数（1–32）", "現在", "プレビュー", "次回の実行予定", "一覧をコピー",
    "分　時　日　月　曜日", "入力方法",
    "* は全ての値、カンマは複数の値、ハイフンは範囲を表します。*/15 は 15 単位ごとです。\n日曜は 0 または 7。日と曜日の両方を指定すると、どちらか一方の一致で表示します。\n月と曜日は英語の先頭 3 文字も使用可能です。コマンドは含めません。",
    "カスタム|15 分ごと|毎時 0 分|毎日 0 時|平日 9 時|毎週月曜 9 時|毎月 1 日 9 時|毎年元日",
    "5 列の式か別名を入力してください。", "項目を確認してください", "正しい日時を入力してください。", "1 から 32 の整数を入力してください。", "これ以上一致する日付はありません。", "変更をプレビューしてください。", "コピーしました", "下の一覧を手動でコピーしてください。"
  ],
  ko: [
    "Cron 실행 일정", "일광 절약 시간은 반영하지 않습니다. 작업을 실행하지 않습니다.",
    "프리셋", "Cron 표현식", "시작 시각 이후", "표시할 횟수 (1–32)", "현재", "미리 보기", "다음 실행 시각", "목록 복사",
    "분 · 시 · 일 · 월 · 요일", "입력 방법",
    "*는 모든 값, 쉼표는 목록, 하이픈은 범위입니다. */15는 15 단위 간격입니다.\n일요일은 0 또는 7입니다. 일과 요일을 모두 지정하면 한 조건만 일치해도 표시합니다.\n월과 요일은 영어 첫 세 글자도 지원합니다. 명령은 제외하세요.",
    "사용자 지정|15분마다|매시간 정각|매일 자정|평일 오전 9시|월요일 오전 9시|매월 1일 오전 9시|매년 1월 1일",
    "다섯 필드 또는 별칭을 입력하세요.", "필드를 확인하세요", "올바른 날짜와 시간을 입력하세요.", "1~32 사이 정수를 입력하세요.", "일치하는 날짜가 더 없습니다.", "설정이 변경되었습니다. 다시 미리 보세요.", "복사됨", "아래 목록을 직접 복사하세요."
  ]
};
const lang = navigator.language.split("-")[0], t = strings[lang] || strings.en;
document.documentElement.lang = lang==="zh" ? "zh-Hant" : strings[lang] ? lang : "en";
document.title=t[0];
const $=selector=>document.querySelector(selector);
["#title","#subtitle","label[for=preset]","label[for=expression]","label[for=after]","label[for=count]","#now","#preview","#heading","#copy","#hint","summary","#rules"]
  .forEach((selector,i)=>$(selector).textContent=t[i]);

const preset=$("#preset"), expression=$("#expression"), after=$("#after"), count=$("#count");
const list=$("ol"), status=$("#status"), copy=$("#copy"), fallback=$("#fallback");
const direction=$("#direction"),pages=$("#pages");
const labels=({
  zh:["方向","往後","往前","先前排程時刻","基準時間（不含）","上一頁","下一頁"],
  en:["Direction","Forward","Backward","Earlier scheduled times","Reference time (excluded)","Previous","Next"],
  ja:["方向","未来","過去","過去の予定時刻","基準日時（含まない）","前へ","次へ"],
  ko:["방향","이후","이전","이전 예약 시각","기준 시각 (제외)","이전 페이지","다음 페이지"]
})[strings[lang]?lang:"en"];
$("label[for=direction]").textContent=labels[0];
$("label[for=after]").textContent=labels[4];
direction.add(new Option(labels[1],"next"));
direction.add(new Option(labels[2],"previous"));
$("#back").textContent=labels[5]; $("#more").textContent=labels[6];
const presets=["","*/15 * * * *","0 * * * *","0 0 * * *","0 9 * * MON-FRI","0 9 * * MON","0 9 1 * *","0 0 1 1 *"];
const aliases={"@hourly":presets[2],"@daily":presets[3],"@midnight":presets[3],"@weekly":"0 0 * * 0","@monthly":"0 0 1 * *","@yearly":presets[7],"@annually":presets[7]};
t[13].split("|").forEach((name,i)=>preset.add(new Option(name,presets[i])));
const pad=n=>String(n).padStart(2,"0");
function now(){
  const d=new Date();
  after.value=d.getFullYear()+"-"+pad(d.getMonth()+1)+"-"+pad(d.getDate())+"T"+pad(d.getHours())+":"+pad(d.getMinutes());
}

const limits=[
  [0,59],[0,23],[1,31],[1,12,"JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC"],[0,7,"SUN MON TUE WED THU FRI SAT"]
];
function field(text,index){
  const [min,max,words]=limits[index], names=words?.split(" ")||[];
  function check(ok){ if(!ok)throw new Error(t[15]+" "+(index+1)+" ("+min+"–"+max+")"); }
  function value(token){
    const n=/^[0-9]+$/.test(token)?Number(token):names.indexOf(token.toUpperCase())+min;
    check(n>=min && n<=max);
    return n;
  }
  const set=new Set();
  for(const part of text.split(",")){
    const split=part.split("/"), range=split[0];
    check(split.length===1 || (split.length===2 && /^[0-9]+$/.test(split[1]) && (range==="*" || range.includes("-"))));
    const step=split.length===2?Number(split[1]):1;
    const bounds=range==="*"?[min,max]:range.split("-").map(value);
    const [a,b=a]=bounds;
    check(bounds.length<=2 && a<=b && step>0 && step<=max-min+1);
    for(let n=a;n<=b;n+=step)set.add(n);
  }
  return [...set].sort((a,b)=>a-b);
}
function occurrences(source,start,limit,previous){
  if(/[^\x00-\x7f]/.test(source) || source.length>256)throw new Error(t[14]);
  const rule=source.trim(), parts=(Object.hasOwn(aliases,rule)?aliases[rule]:rule).split(/\s+/);
  if(parts.length!==5)throw new Error(t[14]);
  const [minutes,hours,dates,months,days]=parts.map(field);
  if(previous){hours.reverse();minutes.reverse()}
  const either=!parts[2].startsWith("*") && !parts[4].startsWith("*");
  const runs=[], date=new Date(start.slice(0,10)+"T00:00:00Z");
  // 只使用 UTC 欄位推進公曆日期，避免瀏覽器自動調整夏令時間。
  for(let i=0;i<146097 && date.getUTCFullYear()>=1 && date.getUTCFullYear()<=9999;i++,date.setUTCDate(date.getUTCDate()+(previous?-1:1))){
    if(!months.includes(date.getUTCMonth()+1))continue;
    const weekday=date.getUTCDay(), w=days.includes(weekday)||(weekday===0&&days.includes(7)), d=dates.includes(date.getUTCDate());
    if(!(either?d||w:d&&w))continue;
    const day=date.toISOString().slice(0,10);
    for(const h of hours)for(const m of minutes){
      const run=day+"T"+pad(h)+":"+pad(m);
      if(previous?run<start:run>start)runs.push(run);
      if(runs.length===limit)return runs;
    }
  }
  return runs;
}

let report="",anchors=[],nextAnchor="";
function clear(){
  anchors=[]; nextAnchor=""; pages.hidden=true;
  $("#heading").textContent=direction.value==="previous"?labels[3]:t[8];
  for(const input of [expression,after,count]){
    input.setCustomValidity("");
    input.setAttribute("aria-invalid","false");
    input.removeAttribute("aria-describedby");
  }
  expression.setAttribute("aria-describedby","hint");
  $("#error").textContent="";
  fallback.hidden=true;
  list.replaceChildren(); report=""; copy.disabled=true;
  status.textContent=t[19];
}
function invalid(input,message){
  input.setCustomValidity(message);
  input.setAttribute("aria-invalid","true");
  input.setAttribute("aria-describedby",input===expression?"hint error":"error");
  $("#error").textContent=message; input.focus();
}
const dayName=new Intl.DateTimeFormat(document.documentElement.lang,{weekday:"short",timeZone:"UTC"});
function preview(){
  clear(); status.textContent="";
  if(!expression.validity.valid)return invalid(expression,t[14]);
  if(!after.validity.valid || after.value.length!==16)return invalid(after,t[16]);
  if(!count.validity.valid)return invalid(count,t[17]);
  anchors.push(after.value);
  showPage();
}
function showPage(){
  const limit=count.valueAsNumber;
  let runs;
  try { runs=occurrences(expression.value,anchors.at(-1),limit+1,direction.value==="previous"); }
  catch(e){return invalid(expression,e.message)}
  list.replaceChildren(); fallback.hidden=true; status.textContent="";
  const more=runs.length>limit;
  if(more)runs.pop();
  nextAnchor=more?runs.at(-1):"";
  pages.hidden=!more && anchors.length===1;
  $("#back").disabled=anchors.length===1;
  $("#more").disabled=!more;
  $("#page").textContent=String(anchors.length);
  report=runs.join("\n");
  copy.disabled=!report;
  runs.forEach((time,i)=>{
    const li=document.createElement("li"), n=document.createElement("span"), day=document.createElement("time"), clock=document.createElement("strong");
    n.textContent=pad((anchors.length-1)*limit+i+1);
    day.dateTime=time;
    day.textContent=time.slice(0,10)+" "+dayName.format(new Date(time+"Z"));
    clock.textContent=time.slice(11);
    li.append(n,day,clock); list.append(li);
  });
  if(runs.length<count.valueAsNumber)status.textContent=t[18];
}
$("#more").onclick=()=>{if(nextAnchor){anchors.push(nextAnchor);showPage()}};
$("#back").onclick=()=>{if(anchors.length>1){anchors.pop();showPage()}};
$("form").onsubmit=e=>{e.preventDefault();preview()};
$("form").oninput=clear;
expression.oninput=()=>preset.value=presets.includes(expression.value)?expression.value:"";
preset.onchange=()=>{clear();if(preset.value)expression.value=preset.value;else expression.focus()};
$("#now").onclick=()=>{now();clear()};
copy.onclick=async()=>{
  const text=report,host=window.webkit?.messageHandlers?.documentEditor;
  try{
    if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
    else await navigator.clipboard.writeText(text);
    if(report===text)status.textContent=t[20];
  } catch {
    if(report!==text)return;
    fallback.hidden=false; fallback.value=text; fallback.select(); status.textContent=t[21];
  }
};
preset.value=expression.value=presets[4];
now(); preview();
})();
