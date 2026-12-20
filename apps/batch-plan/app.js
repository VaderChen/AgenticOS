"use strict";
(()=>{
const $=s=>document.querySelector(s);
const lang=navigator.language.split("-")[0];
const locale=Math.max(0,["en","zh","ja","ko"].indexOf(lang));
const words=lines=>lines[locale].split("|");
const t=words([
 "Example|Copy JSON|Capacity|Reserve|Strategy|In order|Pack tightly|One name and integer per line|Check capacity and reserve|Check line|Batches|Free|Too large|Copied|Enter 1–256 items|Batch",
 "載入範例|複製 JSON|每批上限|每批預留|分配方式|保留順序|優先填滿|每行輸入名稱、空格與整數|請檢查容量與預留量|請檢查行號|批次數|剩餘|超出單批容量|已複製|請輸入 1 至 256 項|批次",
 "例を読み込む|JSON をコピー|上限|予備|配分|入力順|詰める|各行に名前と整数を空白で区切って入力|容量と予備を確認|行を確認|分割数|残り|容量超過|コピー済み|1〜256 項目を入力|グループ",
 "예시|JSON 복사|한도|예비|배분|입력 순서|공간 절약|한 줄에 이름과 정수를 공백으로 구분|용량 및 예비 확인|행 확인|그룹 수|남음|용량 초과|복사됨|1~256개 항목 입력|그룹"
]);
const [capacity,reserve,strategy,unit,sizes,examples,notes]={
 meeting:[60,10,"ordered",["min","分鐘","分","분"][locale],[15,25,20,30],["Review|Design|Demo|Discussion","進度回顧|設計提案|示範|討論","進捗|設計|実演|討議","진행|설계|시연|토론"],["Reserve time for breaks.","預留開場與休息時間。","休憩時間を確保します。","휴식 시간을 확보하세요."]],
 backup:[4700,100,"compact","MiB",[2600,2400,1700,2000],["Photos|Videos|Music|Documents","照片|影片|音樂|文件","写真|動画|音楽|文書","사진|영상|음악|문서"],["Estimate only. No files are copied.","僅估算分卷，不會複製檔案。","試算のみ。コピーは行いません。","파일 복사 없이 계산만 합니다."]],
 packing:[7000,1200,"compact","g",[2200,3600,2000,1100],["Clothes|Books|Shoes|Camera","衣物|書籍|鞋子|相機","衣類|本|靴|カメラ","의류|책|신발|카메라"],["Reserve the empty bag weight. Volume excluded.","預留空箱重量，未計體積。","空のバッグの重さを確保。体積は対象外。","가방 무게를 확보하세요. 부피 제외."]],
 context:[8192,2048,"ordered","tokens",[3000,1800,2600,900],["Prompt A|Tool A|Prompt B|Tool B","提示 A|工具 A|提示 B|工具 B","指示 A|ツール A|指示 B|ツール B","지시 A|도구 A|지시 B|도구 B"],["Reserve shared instructions and output. Use measured token counts.","預留共用提示及輸出空間。請填入實測 token 數。","共通指示と出力分を確保。実測値を入力。","공통 지시와 출력을 확보하고 실측값을 입력하세요."]]
}[document.body.dataset.mode];
document.documentElement.lang=["en","zh-TW","ja","ko"][locale];
document.title=$("h1").textContent=JSON.parse(document.body.dataset.names)[locale];
["#reset","#copy","label:first-child span","label:nth-child(2) span","label:nth-child(3) span","option:first-child","option:last-child","#list"].forEach((s,i)=>$(s).textContent=t[i]+([2,3,7].includes(i)?" ("+unit+")":""));
$("#note").textContent=notes[locale];
const result=$("#result"),alert=$("#alert"),copy=$("#copy"),fallback=$("#fallback");
let plan;
function integer(s){
 return /^\d+$/.test(s.trim())&&Number(s)<=1e12?Number(s):NaN;
}
function render(){
 result.replaceChildren();
 fallback.hidden=result.hidden=copy.disabled=true;
 copy.textContent=t[1];
 alert.textContent="";
 const cap=integer($("#capacity").value),fixed=integer($("#reserve").value),usable=cap-fixed;
 if(!(usable>0))return alert.textContent=t[8];
 const items=[],lines=$("textarea").value.split("\n");
 for(const [i,line] of lines.entries()){
   if(!line.trim())continue;
   const match=line.trim().match(/^(.+?)\s+(\d+)$/u);
   if(!match||!integer(match[2])||Array.from(match[1]).length>100||/[\x00-\x1f\x7f-\x9f]/.test(match[1]))return alert.textContent=t[9]+" "+(i+1);
   items.push({name:match[1],size:integer(match[2]),index:items.length});
 }
 if(!items.length||items.length>256)return alert.textContent=t[14];
 const compact=$("select").value==="compact",batches=[],oversized=[];
 if(compact)items.sort((a,b)=>b.size-a.size);
 for(const row of items){
   if(row.size>usable){oversized.push(row);continue;}
   let batch;
   if(compact){
     for(const b of batches)if(b.remaining>=row.size&&(!batch||b.remaining<batch.remaining))batch=b;
   }else if(batches.at(-1)?.remaining>=row.size)batch=batches.at(-1);
   if(!batch){batch={used:0,remaining:usable,items:[]};batches.push(batch);}
   batch.items.push(row);
   batch.used+=row.size;
   batch.remaining-=row.size;
 }
 plan={capacity:cap,reserve:fixed,usable,count:batches.length,complete:!oversized.length,batches,oversized};
 function append(parent,tag,text){
   const node=document.createElement(tag);
   node.textContent=text;
   parent.append(node);
   return node;
 }
 const list=rows=>rows.map(r=>r.name+" ("+r.size+")").join(" · ");
 if(oversized.length)alert.textContent=t[12]+" — "+list(oversized);
 append(result,"p",t[10]+" "+batches.length+" · "+usable+" "+unit);
 batches.forEach((b,i)=>{
   const box=append(result,"article","");
   append(box,"strong",t[15]+" "+(i+1)+" · "+b.used+" / "+usable+" "+unit+" · "+t[11]+" "+b.remaining);
   const bar=append(box,"progress","");
   bar.max=usable;bar.value=b.used;
   append(box,"p",list(b.items));
 });
 result.hidden=copy.disabled=false;
}
function reset(){
 $("#capacity").value=capacity;$("#reserve").value=reserve;$("select").value=strategy;
 $("textarea").value=words(examples).map((n,i)=>n+" "+sizes[i]).join("\n");
 render();
}
copy.onclick=async()=>{
 const data=JSON.stringify(plan,null,2);
 try{await navigator.clipboard.writeText(data);copy.textContent=t[13];}
 catch{fallback.hidden=false;fallback.value=data;fallback.select();}
};
$("#reset").onclick=reset;
$("main").oninput=render;
reset();
})();
