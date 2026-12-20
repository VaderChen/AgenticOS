"use strict";
(()=>{
const $=s=>document.querySelector(s);
const labels={
 zh:"磁碟陣列容量|重設|單碟容量|單位|總顆數|預留碟數|原始容量|可用|備援|預留|至少 3 顆|至少 4 顆|至少 4 顆且須成對|假設磁碟等容量，預留碟不參與陣列。RAID 1 為全組鏡像，RAID 10 為雙碟配對。估算未扣除格式化與系統開銷。|複製比較表|已複製|請手動複製下方表格|單碟容量須大於零，最多 9 位整數及 3 位小數。總數 2–128 顆，扣除預留後至少 2 顆。|參與顆數",
 en:"RAID Capacity|Reset|Drive size|Unit|Total drives|Reserved drives|Raw capacity|Usable|Redundancy|Reserved|Minimum 3 drives|Minimum 4 drives|At least 4 drives in pairs|Equal drives, excluding reserved disks. RAID 1 mirrors all members. RAID 10 uses pairs. Formatting and system overhead are excluded.|Copy comparison|Copied|Copy the table below|Enter a positive size with up to 9 integer and 3 decimal digits. Use 2–128 drives with at least 2 active.|Active drives",
 ja:"RAID 容量|リセット|1 台の容量|単位|総台数|予備台数|総容量|使用可能|冗長分|予備|3 台以上|4 台以上|4 台以上の偶数|同容量のディスクを想定し、予備は除きます。RAID 1 は全台のミラー、RAID 10 は 2 台ずつのペアです。フォーマットやシステムの消費分は含みません。|比較表をコピー|コピーしました|下の表をコピーしてください|容量は正の数で整数 9 桁、小数 3 桁まで。合計 2～128 台、予備を除いて 2 台以上必要です。|使用台数",
 ko:"RAID 용량|초기화|디스크당 용량|단위|총 디스크 수|예비 디스크 수|총 용량|사용 가능|중복|예비|3개 이상|4개 이상|4개 이상의 짝수|같은 용량의 디스크에서 예비 디스크를 제외합니다. RAID 1은 전체 미러링, RAID 10은 두 개씩 짝을 이룹니다. 포맷과 시스템 사용량은 제외합니다.|비교표 복사|복사됨|아래 표를 복사하세요|양수 용량은 정수 9자리, 소수 3자리까지 입력하세요. 총 2~128개 중 예비를 제외하고 2개 이상이어야 합니다.|사용 디스크 수"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|");
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title=$("h1").textContent=t[0];
$("#inputs h2").textContent=({zh:"參數設定",ja:"構成設定",ko:"구성 설정"})[lang]||"Configuration";
$("#reset").textContent=t[1];$("#copy").textContent=t[14];$("#hint").textContent=t[13];
document.querySelectorAll("label span").forEach((s,i)=>s.textContent=t[2+i]);
document.querySelectorAll("#legend span").forEach((s,i)=>s.textContent=t[7+i]);
const fixed=n=>n/1000n+"."+String(n%1000n).padStart(3,"0");
const size=$("#size"),unit=$("#unit"),drives=$("#drives"),spares=$("#spares");
const messages={
 zh:"＋ 新增容量|移除|未利用|每顆採計|按最小參與碟容量估算。色帶中的未利用空間來自較大碟的剩餘容量。|預留碟不可小於最小參與碟。|本組顆數",
 en:"+ Add size|Remove|Unused|Per member|Each active disk contributes the smallest active capacity. Excess space is unused.|Reserved drives must fit the smallest active member.|Drives in group",
 ja:"＋ 容量を追加|削除|未使用|各台の算入分|使用する最小ディスクに合わせて計算。大きいディスクの余りは未使用です。|予備は最小使用ディスク以上の容量が必要です。|グループ台数",
 ko:"＋ 용량 추가|삭제|미사용|디스크당 적용|사용 중인 가장 작은 디스크를 기준으로 계산합니다. 초과 용량은 미사용입니다.|예비 디스크는 최소 사용 용량 이상이어야 합니다.|그룹 디스크 수"
};
const m=(messages[lang]||messages.en).split("|"),groups=$("#groups");
$("#add").textContent=m[0];$("#legend .unused").textContent=m[2];
$("#add").onclick=()=>{
 if(groups.children.length>=15)return;
 const group=document.createElement("div");group.className="group";
 for(const [label,v] of [[t[2],"8"],[m[6],"1"],[t[5],"0"]]){
   const field=document.createElement("label"),caption=document.createElement("span"),input=document.createElement("input");
   caption.textContent=label;input.setAttribute("aria-label",label);input.inputMode=group.children.length?"numeric":"decimal";
   input.value=v;field.append(caption,input);group.append(field);
 }
 const remove=document.createElement("button");remove.textContent="×";remove.title=m[1];remove.setAttribute("aria-label",m[1]);
 remove.onclick=()=>{group.remove();refresh()};
 group.insertBefore(document.createElement("output"),group.children[1]);group.append(remove);groups.append(group);refresh();group.querySelector("input").select();
};
const parity=$("#parity");
const groupLabels={
 zh:["分組數","每組顆數","不分組","每組至少 4 顆"],
 en:["Groups","Drives per group","Off","At least 4 drives per group"],
 ja:["グループ数","各グループの台数","なし","各グループに 4 台以上"],
 ko:["그룹 수","그룹당 디스크 수","사용 안 함","그룹당 4개 이상"]
};
const g=groupLabels[lang]||groupLabels.en;
parity.setAttribute("aria-label","RAID 50 / 60 · "+g[0]);
const planning={
 zh:["目標可用容量","已達標","尚缺","最少增購","顆","全組鏡像無法增加容量","超過 128 顆上限","目標須為正數，最多 12 位整數、3 位小數。","以最小參與碟的容量增購，維持預留碟數和分組數。"],
 en:["Usable target","Met","Shortfall","Minimum to add","drives","Mirroring cannot add capacity","Exceeds 128 drives","Enter a positive target with up to 12 whole and 3 decimal digits.","Add drives the size of the smallest member. Keep the spare and group counts fixed."],
 ja:["目標実効容量","達成","不足","最少追加","台","全台ミラーでは拡張不可","128 台を超過","目標は整数部12桁、小数部3桁以内の正の数です。","最小の使用ディスクと同じ容量で追加し、予備台数とグループ数を維持します。"],
 ko:["목표 가용 용량","충족","부족","최소 추가","개","전체 미러링은 확장 불가","128개 초과","목표는 정수 12자리, 소수 3자리 이내의 양수입니다.","가장 작은 디스크 크기로 추가하며 예비 디스크 및 그룹 수는 유지합니다."]
};
const plan=planning[lang]||planning.en,target=$("#target");
$("#goalTitle").textContent=plan[0];
let report="",preferred=0;
function parityOptions(active){
 const options=[new Option("RAID 50 / 60 · "+g[2],"0")];
 for(let count=2;count*3<=active;count++){
  if(active%count===0)options.push(new Option(g[0]+" "+count+" · "+g[1]+" "+active/count,String(count)));
 }
 parity.replaceChildren(...options);
 parity.disabled=options.length===1;
 if(options.some(o=>+o.value===preferred))parity.value=String(preferred);
 return Number(parity.value);
}
parity.onchange=()=>{preferred=Number(parity.value);refresh()};

function refresh(){
 const u=unit.value,mixed=groups.children.length>0;
 groups.querySelectorAll("output").forEach(el=>el.textContent=u);
 $("#add").disabled=groups.children.length>=15;
 $("#legend .unused").hidden=$("#allocation").hidden=!mixed;
 drives.closest("label").querySelector("span").textContent=mixed?m[6]:t[4];
 $("#hint").textContent=mixed?m[4]+" "+t[13].slice(t[13].indexOf("RAID 1")):t[13];
 let n=0,active=0,disk=null,raw=0n,reserved=0n,error="";
 const table=[],sizes=[];
 const inputs=[[size,drives,spares],...Array.from(groups.children,g=>g.querySelectorAll("input"))];
 for(const [capacity,count,spare] of inputs){
  const s=capacity.value.trim(),q=Number(count.value),r=Number(spare.value);
  const valid=[/^\d{1,9}(\.\d{1,3})?$/.test(s)&&Number(s)>0,/^\d+$/.test(count.value.trim())&&q>=1&&q+n<=128,/^\d+$/.test(spare.value.trim())&&r<=q];
  [capacity,count,spare].forEach((el,i)=>el.setAttribute("aria-invalid",String(!valid[i])));
  if(valid.includes(false)){error=t[17];continue}
  const [whole,part=""]=s.split("."),amount=BigInt(whole+part.padEnd(3,"0"));
  sizes.push(amount);n+=q;active+=q-r;raw+=amount*BigInt(q);reserved+=amount*BigInt(r);
  if(q>r&&(disk===null||amount<disk))disk=amount;
  table.push([t[2],s,u,mixed?m[6]:t[4],q,t[5],r]);
 }
 if(active<2)error=t[17];
 if(!error)inputs.forEach(([,,spare],i)=>{
  if(Number(spare.value)>0&&sizes[i]<disk){
   error=m[5];spare.setAttribute("aria-invalid","true");
  }
 });
 const count=parityOptions(error?0:active);
 $("#goalUnit").textContent=u;
 const text=target.value.trim();
 let goal=0n;
 if(text){
  const [whole,part=""]=text.split(".");
  if(/^\d{1,12}(\.\d{1,3})?$/.test(text))goal=BigInt(whole+part.padEnd(3,"0"));
  if(!goal)error=plan[7];
  else $("#hint").textContent+=" "+plan[8];
 }
 target.setAttribute("aria-invalid",String(!!text&&!goal));
 report="";$("#rows").replaceChildren();$("#fallback").hidden=true;
 $("#panel").hidden=$("#copy").disabled=!!error;
 $("#status").textContent=error;
 if(error)return;
 const unused=raw-reserved-disk*BigInt(active);
 const summary=m[3]+" "+fixed(disk)+" "+u+" · "+m[2]+" "+fixed(unused)+" "+u;
 $("#allocation").textContent=summary;
 const scale={GB:1000000000n,TB:1000000000000n,GiB:1n<<30n,TiB:1n<<40n}[u];
 const cap=count=>fixed(disk*BigInt(count));
 $("#total strong").textContent=t[6]+" "+fixed(raw)+" "+u+" · "+t[18]+" "+active;
 if(count)table.push(["RAID 50 / 60",g[0],count,g[1],active/count]);
 if(goal)table.push([plan[0],fixed(goal),u]);
 table.push(["RAID",t[7]+" ("+u+")",t[7]+" (TiB)",t[8]+" ("+u+")",t[9]+" ("+u+")",...(mixed?[m[2]+" ("+u+")"]:[]),...(goal?[plan[2]+" ("+u+")",plan[3]]:[])]);
 const layouts=[[0,active],[1,1],[5,active>=3?active-1:0,10],[6,active>=4?active-2:0,11],[10,active>=4&&active%2===0?active/2:0,12]];
 if(count)layouts.push([50,active-count],[60,active/count>=4?active-2*count:0]);
 for(const [level,data,reason] of layouts){
  const row=document.createElement("article"),name=document.createElement("b"),value=document.createElement("div");
  name.textContent="RAID "+level;row.append(name);$("#rows").append(row);
  if(!data){value.className="reason";value.textContent=level===60?g[3]:t[reason];row.append(value);continue}
  const tib=fixed((disk*BigInt(data)*scale+(1n<<39n))>>40n);
  const track=document.createElement("div");track.className="track";
  const portions=[["data",disk*BigInt(data),t[7]],["mirror",disk*BigInt(active-data),t[8]],["reserve",reserved,t[9]]];
  if(mixed)portions.push(["unused",unused,m[2]]);
  for(const [kind,amount,label] of portions){
   const bar=document.createElement("span");bar.className=kind;bar.style.flex=String(amount);
   bar.title=label+" "+fixed(amount)+" "+u;track.append(bar);
  }
  const note=document.createElement("small");
  value.className="amount";value.textContent=cap(data)+" "+u;
  note.textContent=(u==="TiB"?"":tib+" TiB · ")+Number((disk*BigInt(data)*1000n+raw/2n)/raw)/10+"%";
  value.append(note);row.append(track,value);
  const line=[level,cap(data),tib,cap(active-data),fixed(reserved),...(mixed?[fixed(unused)]:[])];
  if(goal){
   const gap=goal>disk*BigInt(data)?goal-disk*BigInt(data):0n;
   const batch=level===10?2n:level===50||level===60?BigInt(count):1n;
   const gain=level===10?disk:disk*batch;
   const extra=(gap+gain-1n)/gain*batch;
   const reason=!gap?"":level===1?plan[5]:extra+BigInt(n)>128n?plan[6]:"";
   const detail=document.createElement("div"),badge=document.createElement("b");
   detail.className=gap?"plan":"plan met";
   badge.textContent=gap?plan[2]+" "+fixed(gap)+" "+u:plan[1];
   detail.append(badge);
   if(gap)detail.append(reason||plan[3]+" "+extra+" "+(lang==="en"&&extra===1n?"drive":plan[4]));
   row.append(detail);line.push(fixed(gap),reason||String(extra));
  }
  table.push(line);
 }
 report=table.map(line=>line.join("\t")).join("\n");
}
$("#inputs").oninput=refresh;unit.onchange=refresh;
$("#reset").onclick=()=>{preferred=0;target.value="";groups.replaceChildren();size.value="4";unit.value="TB";drives.value="5";spares.value="1";refresh()};
$("#copy").onclick=async()=>{
 const text=report,host=window.webkit?.messageHandlers?.documentEditor;
 if(!text)return;
 try{
  if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
  else await navigator.clipboard.writeText(text);
  if(text===report)$("#status").textContent=t[15];
 }catch{
  if(text!==report)return;
  $("#status").textContent=t[16];const box=$("#fallback");box.hidden=false;box.value=text;box.select();
 }
};
refresh();
})();
