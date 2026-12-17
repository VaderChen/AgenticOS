"use strict";
(()=>{
const texts={
 zh:"家電用電估算|載入範例|複製表格|估算天數|每度電價|預估電費|總用電量|待機電費|家電名稱|台數|使用 W|每日小時|待機 W|移除|＋ 新增家電|請檢查標示欄位|已複製|請選取下方表格複製|使用天數留白代表每天。未使用的日子與時段按待機功率計算，斷電填 0。未計階梯費率及固定費用。|螢幕|電風扇|待機用電|合計",
 en:"Appliance Energy|Load example|Copy table|Days|Price per kWh|Estimated cost|Total energy|Standby cost|Appliance|Units|Active W|Hours/day|Standby W|Remove|+ Add appliance|Check highlighted fields|Copied|Select and copy below|Blank active days means every day. Standby applies outside use, including idle days. Enter 0 W if unplugged. Excludes fixed charges and tiers.|Monitor|Fan|Standby energy|Total",
 ja:"家電の電気代|例を読み込む|表をコピー|日数|1 kWh の単価|推定料金|総電力量|待機料金|家電名|台数|使用時 W|時間/日|待機時 W|削除|＋ 家電を追加|入力を確認してください|コピーしました|下の表を選択してコピー|使用日数が空欄なら毎日。未使用日も含め、使用時間外は待機電力で計算します。電源を切る場合は 0 を入力。段階料金や固定費は含みません。例の数値は変更できます。|モニター|扇風機|待機電力量|合計",
 ko:"가전 전기 요금|예시 불러오기|표 복사|일수|kWh당 단가|예상 요금|총 사용량|대기 요금|가전 이름|대수|사용 W|시간/일|대기 W|삭제|＋ 가전 추가|표시된 값을 확인하세요|복사됨|아래 표를 선택하여 복사하세요|사용 일수를 비우면 매일 사용합니다. 미사용일을 포함해 사용 시간 외에는 대기 전력을 적용합니다. 전원을 끄면 0을 입력하세요. 기본료와 누진제는 제외합니다. 예시 값은 변경할 수 있습니다.|모니터|선풍기|대기 사용량|합계"
};
const lang=navigator.language.split("-")[0],t=(texts[lang]||texts.en).split("|");
document.documentElement.lang=texts[lang]?lang:"en";
const $=s=>document.querySelector(s),items=$("#items"),copy=$("#copy"),fallback=$("textarea");
document.title=$("h1").textContent=t[0];
["#reset","#copy","#options label:first-child span","#options label:nth-child(2) span","#summary div:first-child span","#summary div:nth-child(2) span","#summary div:last-child span","#add","#note"].forEach((s,i)=>$(s).textContent=t[[1,2,3,4,5,6,7,14,18][i]]);
const pricing={
 zh:"比較分時電價|每日尖峰總時數|尖峰每度|離峰每度|分時電費|節省金額|尖峰 / 離峰 (kWh)|尖峰使用時數|尖峰度數|離峰度數|分時待機費|單一費率電費",
 en:"Compare time of use|Peak hours/day|Peak price/kWh|Off-peak price/kWh|Time-of-use cost|Savings|Peak / off-peak (kWh)|Peak use (h)|Peak kWh|Off-peak kWh|Standby (timed)|Flat-rate cost",
 ja:"時間帯別料金を比較|ピーク時間枠/日|ピーク単価|オフピーク単価|時間帯別料金|節約額|ピーク / その他 (kWh)|ピーク使用時間|ピーク kWh|その他 kWh|時間帯別待機料金|一律料金",
 ko:"시간대별 요금 비교|하루 피크 시간|피크 단가|비피크 단가|시간대별 요금|절약 금액|피크 / 비피크 (kWh)|피크 사용 시간|피크 kWh|비피크 kWh|시간대별 대기 요금|단일 요금"
};
const labels=(pricing[lang]||pricing.en).split("|");
document.querySelectorAll("#options label:last-child span,#tariff span,#comparison span").forEach((el,i)=>el.textContent=labels[i]);
const daysLabel=({zh:"使用天數",ja:"使用日数",ko:"사용 일수"})[lang]||"Active days";
function add(values){
 values.splice(5,0,"");

 const row=document.createElement("div"); row.className="row";
 values.forEach((v,i)=>{
   const label=document.createElement("label"),input=document.createElement("input");
   label.textContent=i===6?labels[7]:i===5?daysLabel:t[8+i];input.value=v;
   if(i)input.inputMode=(i===1||i===5)?"numeric":"decimal";
   label.append(input);row.append(label);
 });
 const remove=document.createElement("button");
 remove.textContent="×";remove.title=t[13];remove.setAttribute("aria-label",t[13]);
 remove.onclick=()=>{row.remove();refresh()};
 row.append(remove,document.createElement("output"));
 const track=document.createElement("div");track.className="track";track.append(document.createElement("i"));row.append(track);
 items.append(row);
}
let report="";
function refresh(){
 let valid=true;
 const check=(el,ok)=>{el.setAttribute("aria-invalid",String(!ok));if(!ok)valid=false};
 function number(el,places,min=0n,max){
   const text=el.value.trim(),[a,b=""]=text.split(".");
   const syntax=/^\d{1,9}(?:\.\d+)?$/.test(text)&&b.length<=places;
   const n=syntax?BigInt(a+b.padEnd(places,"0")):0n;
   check(el,syntax&&n>=min&&(max===undefined||n<=max));return n;
 }
 const days=number($("#days"),0,1n,366n),rate=number($("#rate"),4);
 const fixed=(n,scale,digits)=>{
   const s=((n+scale/2n)/scale).toString().padStart(digits+1,"0");
   return s.slice(0,-digits)+"."+s.slice(-digits);
 };
 const timed=$("#compare").checked;
 $("#tariff").hidden=$("#comparison").hidden=!timed;
 $("#summary span").textContent=timed?labels[11]:t[5];
 $("#summary div:last-child span").textContent=timed?labels[10]:t[7];
 items.classList.toggle("timed",timed);
 const duration=timed?number($("#duration"),2,0n,2400n):0n;
 const high=timed?number($("#high"),4):0n,low=timed?number($("#low"),4):0n;
 const kwh=n=>fixed(n,10000n,3),money=n=>fixed(n,1000000000n,2),cost=n=>money(n*rate);
 function comparison(n,off,peak,peakIdle){
   if(!valid||!timed)return [];
   const bill=peak*high+(n-peak)*low,diff=n*rate-bill;
   const savings=(diff<=-500000000n?"-":"")+money(diff<0n?-diff:diff);
   return [kwh(peak),kwh(n-peak),money(bill),savings,money(peakIdle*high+(off-peakIdle)*low)];
 }
 let total=0n,idle=0n,peakTotal=0n,peakStandby=0n;
 const rows=Array.from(items.children,row=>{
   const [name,q,w,h,s,d,p]=row.querySelectorAll("input");
   const text=name.value.trim();
   check(name,!!text&&[...text].length<=48&&!/[\p{Cc}]/u.test(text));
   d.placeholder=String(days);
   const activeDays=d.value.trim()?number(d,0,0n,days):days;
   if(!d.value.trim())check(d,true);
   const units=number(q,0,1n,999n),hours=number(h,2,0n,2400n);
   p.parentElement.hidden=!timed;
   const standby=number(s,2)*units,watts=number(w,2)*units;
   const off=standby*(2400n*days-hours*activeDays),n=watts*hours*activeDays+off;
   const used=timed?number(p,2,hours+duration-2400n>0n?hours+duration-2400n:0n,hours<duration?hours:duration):0n;
   const peakIdle=standby*(duration*days-used*activeDays),peak=watts*used*activeDays+peakIdle;
   peakTotal+=peak;peakStandby+=peakIdle;
   total+=n;idle+=off;
   row.querySelector("button").disabled=items.children.length===1;
   return {row,n,off,peak,peakIdle,activeDays,text:/^[=+@-]/.test(text)?"'"+text:text};
 });
 $("#add").disabled=rows.length>=24;copy.disabled=!valid;
 $("#status").textContent=valid?"":t[15];fallback.hidden=true;report="";
 const totals=comparison(total,idle,peakTotal,peakStandby);
 document.querySelectorAll("strong").forEach((el,i)=>el.textContent=valid?[cost(total),kwh(total)+" kWh",timed?totals[4]:cost(idle)][i]:"—");
 const table=[[t[3],String(days),t[4],$("#rate").value.trim()],[...t.slice(8,13),daysLabel,t[6]+" (kWh)",t[21]+" (kWh)",timed?labels[11]:t[5],t[7]]];
 if(timed){
   document.querySelectorAll("#comparison b").forEach((el,i)=>el.textContent=valid?[totals[2],totals[3],totals[0]+" / "+totals[1]][i]:"—");
   table[0].push(...["#duration","#high","#low"].flatMap((id,i)=>[labels[i+1],$(id).value.trim()]));
   table[1].push(...[7,8,9,4,5,10].map(i=>labels[i]));
 }
 if(!valid){
   for(const {row} of rows){row.querySelector("i").style.width="0%";row.querySelector("output").textContent="—"}
   return;
 }
 for(const {row,n,off,peak,peakIdle,activeDays,text} of rows){
   const share=total?fixed((n*1000n+total/2n)/total,1n,1):"0.0";
   row.querySelector("i").style.width=share+"%";
   row.querySelector("output").textContent=share+"% · "+kwh(n)+" kWh · "+(timed?labels[11]:t[5])+" "+cost(n);
   const values=Array.from(row.querySelectorAll("input"),el=>el.value.trim());
   const line=[text,...values.slice(1,5),String(activeDays),kwh(n),kwh(off),cost(n),cost(off)];
   if(timed){
     const detail=comparison(n,off,peak,peakIdle);
     row.querySelector("output").textContent+=" · "+labels[4]+" "+detail[2];
     line.push(values[6],...detail);
   }
   table.push(line);
 }
 table.push([t[22],"","","","","",kwh(total),kwh(idle),cost(total),cost(idle)]);
 if(timed)table.at(-1).push("",...totals);
 report=table.map(line=>line.join("\t")).join("\n");
}
function example(){
 $("#compare").checked=false;$("#duration").value="8";$("#high").value="5";$("#low").value="2";
 items.replaceChildren();$("#days").value="30";$("#rate").value="3.5";
 add([t[19],"2","40","8","0.5","4"]);add([t[20],"1","50","6","0","2"]);
 refresh();
}
$("#reset").onclick=example;
$("#add").onclick=()=>{add(["","1","0","1","0","0"]);refresh();items.lastElementChild.querySelector("input").focus()};
$("main").oninput=refresh;
copy.onclick=async()=>{
 const text=report,host=window.webkit?.messageHandlers?.documentEditor;
 if(!text)return;
 try{
  if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
  else await navigator.clipboard.writeText(text);
  if(text===report)$("#status").textContent=t[16];
 }catch{
  if(text!==report)return;
  $("#status").textContent=t[17];fallback.hidden=false;fallback.value=text;fallback.select();
 }
};
example();
})();
