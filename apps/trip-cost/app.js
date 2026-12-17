"use strict";
(()=>{
const $=s=>document.querySelector(s),lang=navigator.language.split("-")[0];
const t=({
 zh:"行車費用|範例|重設|行程|來回|單程公里|人數（含駕駛）|全程過路費|全程停車費|車輛|比較另一台車|耗用單位|油耗|電耗|每公升單價|每度電價|全程費用|能源用量|能源費用|過路費與停車費|每公里費用|每人分攤|人|省下|費用相同|複製明細|已複製|請手動複製明細|請填入里程、耗用率與單價。|請檢查標示欄位。人數 1–99，費用最多兩位小數，其他最多三位。",
 en:"Trip cost|Example|Reset|Trip|Round trip|One way (km)|People incl. driver|Total tolls|Total parking|Vehicle|Compare vehicles|Efficiency unit|Fuel efficiency|Consumption|Price per litre|Price per kWh|Trip total|Energy used|Energy cost|Tolls and parking|Cost per km|Per person|people|saves|Same cost|Copy breakdown|Copied|Copy manually below|Enter distance, efficiency and unit price.|Check highlighted fields. Use 1–99 people, two decimals for fees and three for other values.",
 ja:"ドライブ費用|入力例|リセット|行程|往復|片道距離 (km)|人数（運転者含む）|通行料合計|駐車料合計|車両|別の車と比較|単位|燃費|電費|1 L あたり|1 kWh あたり|総費用|使用量|エネルギー費|通行料と駐車料|1 km あたり|1 人あたり|人|節約額|同額|明細をコピー|コピーしました|下の明細をコピーしてください|距離、燃費または電費、単価を入力してください。|人数は 1～99、料金は小数 2 桁、その他は小数 3 桁までです。",
 ko:"주행 비용|예시|초기화|경로|왕복|편도 거리 (km)|인원 (운전자 포함)|총 통행료|총 주차비|차량|차량 비교|단위|연비|전비|리터당 가격|kWh당 가격|총 비용|에너지 사용량|에너지 비용|통행료 및 주차비|km당 비용|인당 분담액|명|절약액|동일 비용|내역 복사|복사됨|아래 내역을 직접 복사하세요|거리, 연비 또는 전비와 단가를 입력하세요.|인원 1–99명, 요금은 소수점 2자리, 나머지는 3자리까지 입력하세요."
});
const [title,example,reset,route,round,km,people,tolls,parking,cars,compare,unit,fuel,power,litre,kwh,total,used,energy,fees,per,split,persons,saves,tie,copy,copied,manual,incomplete,invalid]=(t[lang]||t.en).split("|");
document.title=title;document.documentElement.lang=lang==="zh"?"zh-TW":t[lang]?lang:"en";
const second=$("#a").cloneNode(true);second.id="b";second.querySelector("b").textContent="B";$("#a").after(second);
for(const [sel,text] of Object.entries({h1:title,"#example":example,"#reset":reset,"#route":route,"#round + span":round,"#cars":cars,"#compare + span":compare,"#copy":copy}))$(sel).textContent=text;
const [meterLabel,startLabel,endLabel,readingError]=({
 zh:["里程表","出發讀數 (km)","抵達讀數 (km)","抵達讀數須大於出發讀數。"],
 en:["Odometer","Start (km)","End (km)","End reading must exceed start reading."],
 ja:["走行距離計","出発時 (km)","到着時 (km)","到着時の値は出発時より大きくしてください。"],
 ko:["주행 거리계","출발 (km)","도착 (km)","도착 값은 출발 값보다 커야 합니다."]
})[t[lang]?lang:"en"];
$("#meter + span").textContent=meterLabel;
const [transit,fare,transfer,tickets,transitName]=({
 zh:["比較大眾運輸","每人全程票價","全員接駁費","全員票價","大眾運輸"],
 en:["Compare transit","Full fare per person","Shared transfers","All tickets","Transit"],
 ja:["公共交通と比較","全行程の運賃（1人）","送迎費（全員）","運賃合計","公共交通"],
 ko:["대중교통 비교","1인당 전체 요금","공동 이동 비용","전체 승차권 요금","대중교통"]
})[lang]||["Compare transit","Full fare per person","Shared transfers","All tickets","Transit"];
$("#transit + span").textContent=transit;
document.querySelectorAll(".fields span").forEach((s,i)=>s.textContent=[km,startLabel,endLabel,people,tolls,parking,fare,transfer][i]);
const [rent,days,daily,allowance,excess,hint,baseLabel,overLabel,rentError]=({
 zh:["租車費用","租期（天）","日租金","每日含公里","超里程單價／km","自用車四欄留白。不限里程請將後兩欄留白，有限額時按租期合計里程。","租金","超里程費","請檢查租期（1–999 天）和日租金。每日含公里和超里程單價須一起填寫。"],
 en:["Rental","Days","Daily rate","Included km/day","Extra per km","Leave all four blank for your own car. Leave both mileage fields blank for unlimited mileage. Allowances are pooled across days.","Base rental","Extra mileage","Enter 1–999 days and a daily rate. Fill in both mileage fields or neither."],
 ja:["レンタカー","日数","1日料金","無料距離 km/日","超過料金/km","自家用車は全欄を空欄にします。距離無制限は後半の2欄を空欄にします。無料距離は全日分を合算します。","基本料金","距離超過料金","日数（1～999）と1日料金を確認してください。距離と超過料金は両方入力するか両方空欄にします。"],
 ko:["렌터카","대여 일수","하루 요금","일일 포함 km","초과 요금/km","자가용은 네 칸을 모두 비우세요. 무제한은 마지막 두 칸을 비우세요. 포함 거리는 대여 기간 전체로 합산합니다.","기본 대여료","초과 요금","대여 일수(1~999)와 하루 요금을 확인하세요. 거리와 초과 요금은 모두 입력하거나 모두 비우세요."]
})[t[lang]?lang:"en"];
$("#rent + span").textContent=rent;
$("#rentHint").textContent=hint;
document.querySelectorAll(".rental").forEach(box=>box.querySelectorAll(":scope > label > span").forEach((el,i)=>el.textContent=[days,daily,allowance,excess][i]));
const [lossLabel,inputLabel,wasteLabel,lossError]=({
 zh:["充電損耗 (%)","購電量","充電損耗","充電損耗請填 0 至 99.99%。"],
 en:["Charging loss (%)","Grid energy","Charging loss","Enter a charging loss of 0 to 99.99%."],
 ja:["充電ロス (%)","購入電力量","充電ロス","充電ロスは 0～99.99% で入力してください。"],
 ko:["충전 손실 (%)","구매 전력량","충전 손실","충전 손실을 0~99.99%로 입력하세요."]
})[t[lang]?lang:"en"];
const div=(n,d)=>(n+d/2n)/d;
function fixed(n,p=2){const s=String(n).padStart(p+1,"0");return s.slice(0,-p)+"."+s.slice(-p)}
const legError=({zh:"請用加號分隔 1 至 32 段正數，每段最多三位小數，合計須小於十億公里。",en:"Add up to 32 positive distances with +. Use up to 3 decimal places and a total below 1 billion km.",ja:"正の距離を最大32区間まで + で区切ってください。小数3桁以内、合計10億 km 未満。",ko:"양수 거리 최대 32개를 +로 구분하세요. 소수점 이하 3자리, 합계 10억 km 미만입니다."})[lang]||"Use + to add up to 32 positive distances.";
let report="";
function refresh(){
 let bad=false,missing=false,badRental=false,badLoss=false;
 $("#rentHint").hidden=!$("#rent").checked;
 function value(el,p,optional=false,max=99n){
  const s=el.value.trim();
  const ok=/^[0-9]{1,9}(\.[0-9]+)?$/.test(s)&&(s.split(".")[1]||"").length<=p;
  const n=ok?BigInt(s.split(".")[0]+(s.split(".")[1]||"").padEnd(p,"0")):0n;
  const err=!!s&&(!ok||(!optional&&!n)||(!p&&n>max));
  el.setAttribute("aria-invalid",String(err));
  bad ||= err;missing ||= !optional&&!s;
  return n;
 }
 const measured=$("#meter").checked,start=$("#startKm"),end=$("#endKm");
 $(".fields").classList.toggle("measured",measured);
 $("#round").parentElement.hidden=$("#km").parentElement.hidden=measured;
 start.parentElement.hidden=end.parentElement.hidden=!measured;
 let distance,badOrder=false,legsText="",badLegs=false;
 const hint=$("#legsHint");
 hint.hidden=true;
 if(measured){
  const from=value(start,3,true),to=value(end,3,true);
  missing ||= !start.value.trim()||!end.value.trim();
  badOrder=!bad&&!missing&&to<=from;
  if(badOrder){bad=true;end.setAttribute("aria-invalid","true")}
  distance=to-from;
 }else{
  const input=$("#km"),raw=input.value.trim(),legs=raw.split(/[+＋]/).map(v=>v.trim());
  let sum=0n;
  missing ||= !raw;
  badLegs=legs.length>32;
  if(raw&&!badLegs)for(const leg of legs){
   if(!/^[0-9]{1,9}(\.[0-9]{1,3})?$/.test(leg)){badLegs=true;break}
   const [whole,part=""]=leg.split("."),length=BigInt(whole+part.padEnd(3,"0"));
   sum+=length;
   if(!length||sum>=1000000000000n){badLegs=true;break}
  }
  bad ||= badLegs;
  input.setAttribute("aria-invalid",String(badLegs));
  if(!badLegs&&legs.length>1){
   legsText=km+" · "+legs.join(" + ")+" = "+fixed(sum,3)+" km";
   hint.textContent=legsText;
   hint.hidden=false;
  }
  distance=sum*($("#round").checked?2n:1n);
 }
 const count=value($("#people"),0);
 const enabled=$("#transit").checked;
 $("#fare").parentElement.hidden=$("#transfer").parentElement.hidden=!enabled;
 const fares=enabled?count*value($("#fare"),2,true):0n;
 if(enabled&&!$("#fare").value.trim())missing=true;
 const shuttle=enabled?value($("#transfer"),2,true):0n;
 const extra=value($("#tolls"),2,true)+value($("#parking"),2,true);
 second.hidden=!$("#compare").checked;
 const quotes=Array.from(document.querySelectorAll(".car:not([hidden])"),box=>{
  const mode=box.querySelector("select").value,ev=mode==="kwh_per_100km"||mode==="km_per_kwh";
  box.classList.toggle("electric",ev);
  const field=box.querySelector(".loss");
  field.parentElement.hidden=!ev;
  const loss=ev?value(field,2,true):0n;
  if(ev&&(loss>=10000n||field.getAttribute("aria-invalid")==="true")){
   field.setAttribute("aria-invalid","true");bad=badLoss=true;
  }
  box.querySelectorAll(":scope > label > span").forEach((s,i)=>s.textContent=[unit,ev?power:fuel,ev?kwh:litre,lossLabel][i]);
  const rate=value(box.querySelector(".rate"),3),price=value(box.querySelector(".price"),3,true);
  missing ||= !box.querySelector(".price").value.trim();
  const [n,d]=mode==="km_per_l"||mode==="km_per_kwh"?[distance,rate]:[distance*rate,100000000n];
  const panel=box.querySelector(".rental");
  panel.hidden=!$("#rent").checked;
  let rental=null;
  const fields=[...panel.querySelectorAll("input")];
  fields.forEach(el=>el.removeAttribute("aria-invalid"));
  if(!panel.hidden && fields.some(el=>el.value.trim())){
   const [term,fee,kmLimit,charge]=fields;
   const limited=kmLimit.value.trim()||charge.value.trim();
   const duration=value(term,0,false,999n),base=duration*value(fee,2,true);
   const allowed=duration*value(kmLimit,3,true),rate=value(charge,3,true);
   for(const el of limited?fields:[term,fee]){
    if(!el.value.trim())el.setAttribute("aria-invalid","true");
    if(el.getAttribute("aria-invalid")==="true")bad=badRental=true;
   }
   const over=limited&&distance>allowed?distance-allowed:0n;
   rental={base,over,overage:div(over*rate,10000n)};
  }
  return {n,d,price,ev,rental,loss};
 });
 $("#results").replaceChildren();$("#status").textContent="";$("#fallback").hidden=true;report="";
 $("#copy").disabled=bad||missing;
 if(bad||missing){$("#summary").textContent=badLegs?legError:badOrder?readingError:badLoss?lossError:badRental?rentError:bad?invalid:incomplete;return}
 function addCard(rows){
  const card=document.createElement("article");
  for(const [j,[label,text]] of rows.entries()){
   const row=document.createElement("div"),key=document.createElement("span"),val=document.createElement(j?"b":"strong");
   row.className="row";key.textContent=label;val.textContent=text;row.append(key,val);card.append(row);
   report+=label+"\t"+text+"\n";
  }
  $("#results").append(card);
 }
 function sharesFor(sum){
  const r=sum%count;
  return [ [r,sum/count+1n],[count-r,sum/count] ].filter(([num])=>num).map(([num,x])=>num+" "+persons+" × "+fixed(x)).join(" · ");
 }
 const totals=quotes.map(({n,d,price,ev,rental,loss},i)=>{
  const input=n*10000n,den=d*(10000n-loss);
  const cost=div(input*price,den*10n),sum=cost+extra+(rental?rental.base+rental.overage:0n);
  const shares=sharesFor(sum);
  const rows=[[["A","B"][i]+" · "+total,fixed(sum)],[used,fixed(div(n*1000n,d),3)+(ev?" kWh":" L")],[energy,fixed(cost)],[fees,fixed(extra)],[per,fixed(div(sum*1000n,distance))],[split,shares]];
  if(rental)rows.splice(3,0,[baseLabel,fixed(rental.base)],[overLabel+" · "+fixed(rental.over,3)+" km",fixed(rental.overage)]);
  if(loss)rows.splice(2,0,[inputLabel,fixed(div(input*1000n,den),3)+" kWh"],[wasteLabel+" · "+fixed(loss)+"%",fixed(div(input*loss,den*10n),3)+" kWh"]);
  addCard(rows);return sum;
 });
 const [a,b]=totals;
 let summary=fixed(distance,3).replace(/\.?0+$/,"")+" km"+(b===undefined?"":" · "+(a===b?tie:(a<b?"A ":"B ")+saves+" "+fixed(a<b?b-a:a-b)));
 if(enabled){
  const sum=fares+shuttle,second=b!==undefined&&b<a,best=second?b:a;
  addCard([[transitName+" · "+total,fixed(sum)],[tickets,fixed(fares)],[transfer,fixed(shuttle)],[split,sharesFor(sum)]]);
  const label=second?"B":"A",difference=sum>best?sum-best:best-sum;
  const winner=sum<best?transitName:label,other=sum<best?label:transitName;
  const gap=fixed(difference);
  const comparison={
   zh:winner+" 比 "+other+" 省 "+gap,
   ja:winner+" は "+other+" より "+gap+" 安い",
   ko:winner+" · "+other+" 대비 "+gap+" 절약"
  };
  summary+=" · "+(sum===best?transitName+" / "+label+" · "+tie:comparison[lang]||winner+" saves "+gap+" vs "+other);
 }
 $("#summary").textContent=summary; report=summary+"\n"+(legsText?legsText+"\n":"")+(measured?meterLabel+"\t"+start.value.trim()+" → "+end.value.trim()+" km\n":"")+report.trim();
}
function fill(sample){
 $("#transit").checked=false;
 $("#fare").value=$("#transfer").value="";
 $("#meter").checked=false;
 $("#startKm").value=$("#endKm").value="";
 $("#round").checked=$("#compare").checked=sample;
 const values=sample?["150","3","50","20","12","31.5","16","5"]:["","1","","","","","",""];
 $("#rent").checked=false;
 document.querySelectorAll(".rental input,.loss").forEach(input=>input.value="");
 document.querySelectorAll("#km,#people,#tolls,#parking,.car > label input:not(.loss)").forEach((input,i)=>input.value=values[i]);
 $("#a select").selectedIndex=0;$("#b select").selectedIndex=2;refresh();
}
$("#example").onclick=()=>fill(true);$("#reset").onclick=()=>fill(false);
$("#copy").onclick=async()=>{
 const text=report,host=window.webkit?.messageHandlers?.documentEditor;
 if(!text)return;
 try{
  if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
  else await navigator.clipboard.writeText(text);
  if(text===report)$("#status").textContent=copied;
 }catch{
  if(text!==report)return;
  const box=$("#fallback");box.hidden=false;box.value=text;box.select();$("#status").textContent=manual;
 }
};
document.addEventListener("input",refresh);document.addEventListener("change",refresh);fill(false);
})();
