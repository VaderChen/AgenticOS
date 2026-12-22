"use strict";
(()=>{
const $=id=>document.getElementById(id), host=window.webkit?.messageHandlers?.documentEditor;
const lang=navigator.language.split("-")[0];
const messages={
 title:["多表彙整","Append Tables","テーブルの追加","표 이어 붙이기"],
 demo:["示範資料","Sample","サンプル","예시"],
 reset:["新建","New","新規","새로 만들기"],
 open:["開啟檔案…","Open file…","ファイルを開く…","파일 열기…"],
 add:["＋ 貼上表格","＋ Paste table","＋ 表を貼り付け","＋ 표 붙여넣기"],
 tables:["來源表格","Sources","元の表","원본 표"],
 up:["上移","Move up","上へ","위로"],
 down:["下移","Move down","下へ","아래로"],
 edit:["編輯","Edit","編集","편집"],
 remove:["移除","Remove","削除","제거"],
 mode:["欄位對齊方式","Match columns","列の扱い","열 맞춤"],
 union:["全部欄位，缺欄補空","All · fill missing","全列・不足は空欄","모두 · 누락은 빈칸"],
 common:["只留共用欄位","Common columns","共通列のみ","공통 열만"],
 strict:["欄名必須一致","Require same headers","同一列名のみ","열 이름 일치"],
 trace:["加入來源欄","Add source column","元の表名を追加","출처 열 추가"],
 source:["來源","Source","出典","출처"],
 dedup:["移除重複列","Remove duplicates","重複行を削除","중복 행 제거"],
 hint:["依來源順序追加。移除重複列時會忽略來源欄，保留第一筆。","Append in order. Deduplication ignores the source column and keeps the first row.","順番に追加。重複判定は出典列を無視し、最初の行を残します。","순서대로 추가합니다. 출처 열을 제외하고 중복 시 첫 행을 남깁니다."],
 preview:["彙整預覽","Preview","プレビュー","미리 보기"],
 matrix:["檢查缺欄","Check columns","不足列を確認","누락 열 확인"],
 back:["返回預覽","Back to preview","プレビューに戻る","미리 보기로"],
 total:["原始筆數","Input rows","入力行","원본 행"],
 kept:["輸出筆數","Output rows","出力行","출력 행"],
 duplicates:["重複列","Duplicates","重複行","중복 행"],
 filled:["補空格數","Cells filled","補った空欄","채운 빈칸"],
 prev:["上一頁","Previous","前へ","이전"],
 next:["下一頁","Next","次へ","다음"],
 protect:["公式轉文字","Quote formulas","数式を文字列化","수식 텍스트 처리"],
 copy:["複製全部 TSV","Copy all TSV","全件をTSVでコピー","전체 TSV 복사"],
 save:["另存全部…","Save all…","すべて保存…","모두 저장…"],
 name:["表格名稱","Table name","表の名前","표 이름"],
 format:["格式","Format","形式","형식"],
 data:["內容","Data","内容","내용"],
 records:["JSON 物件列","JSON objects","JSON オブジェクト","JSON 객체"],
 json:["JSON 二維陣列","JSON grid","JSON 配列","JSON 배열"],
 inputHint:["CSV、TSV 和二維陣列的首列為欄名。Ctrl 或 ⌘ 加 Enter 套用。","Use headers in CSV, TSV and grid data. Apply with Ctrl or ⌘ + Enter.","CSV、TSV、配列の先頭行は列名です。Ctrl または ⌘ + Enter で適用。","CSV, TSV, 배열의 첫 행은 열 이름입니다. Ctrl 또는 ⌘ + Enter로 적용합니다."],
 cancel:["取消","Cancel","キャンセル","취소"],
 apply:["套用","Apply","適用","적용"],
 ready:["依欄名對齊，— 代表原表缺少該欄。","Matched by name. A dash marks a missing column.","列名で照合。— は元の表にない列です。","이름으로 맞춤. — 표시는 원본에 없는 열입니다."],
 excluded:["未採用欄位","Excluded","除外列","제외된 열"],
 empty:["請開啟或貼上至少兩份表格。","Open or paste at least two tables.","表を2つ以上追加してください。","표를 두 개 이상 추가하세요."],
 noRows:["只有標題列","Headers only","見出しのみ","머리글만 있음"],
 missing:["缺欄","Missing","不足","누락"],
 present:["有","Present","あり","있음"],
 row:["筆","rows","行","행"],
 mismatch:["欄名不一致，請切換為全部欄位檢查。","Headers differ. Choose all columns to inspect.","列名が異なります。全列で確認してください。","열 이름이 다릅니다. 모든 열을 확인하세요."],
 invalid:["請檢查欄名、資料格式與欄數。","Check headers, format and field counts.","列名、形式、列数を確認してください。","열 이름, 형식 및 열 수를 확인하세요."],
 names:["請使用不同且非空白的表格名稱。","Use distinct, nonempty names.","表名の重複と空欄を確認してください。","서로 다른 이름을 지정하세요."],
 large:["請求超過 64 KiB，請使用命令列 --table-stack --files。","Over 64 KiB. Use --table-stack --files.","64 KiB を超えました。--table-stack --files を使用してください。","64 KiB 초과. --table-stack --files를 사용하세요."],
 tooBig:["超過剪貼簿 16 KiB，請另存檔案。","Over 16 KiB. Save to a file.","16 KiB を超えたため、保存してください。","16 KiB 초과. 파일로 저장하세요."],
 saved:["已另存","Saved","保存済み","저장됨"],
 copied:["已複製全部資料","All rows copied","全件コピーしました","모든 행 복사 완료"],
 fail:["操作未完成，請檢查檔名或資料大小。","Check file name and size.","ファイル名とサイズを確認してください。","파일 이름과 크기를 확인하세요."],
 confirm:["清空工作區？原始檔會保留。","Clear this workspace? Source files will be kept.","元のファイルを残して作業をクリアしますか？","원본 파일을 유지하고 초기화할까요?"],
 sample:["開啟或貼上表格會取代示範資料。","Open or paste a table to replace the sample.","ファイルを開くか貼り付けるとサンプルを置き換えます。","표를 열거나 붙이면 예시를 바꿉니다."],
 absent:["沒有共用欄位","No common columns","共通列なし","공통 열 없음"]
};
const n=({zh:0,ja:2,ko:3})[lang]??1;
const t=Object.fromEntries(Object.entries(messages).map(([k,v])=>[k,v[n]]));
document.documentElement.lang=["zh-Hant","en","ja","ko"][n];
document.title=t.title;
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t[el.dataset.t];
for(const el of document.querySelectorAll("[data-label]")){
 el.setAttribute("aria-label",t[el.dataset.label]);el.title=t[el.dataset.label];
}
const labels=[
 ["台北店","台中店","高雄店","商品","件數","金額","備註","筆記本","鋼筆","便條紙","信封","鉛筆","禮盒","自取"],
 ["Taipei","Taichung","Kaohsiung","Product","Qty","Amount","Notes","Notebook","Pen","Notes","Envelope","Pencil","Gift box","Pickup"],
 ["台北店","台中店","高雄店","品名","数量","金額","備考","ノート","万年筆","メモ","封筒","鉛筆","ギフト","店頭"],
 ["타이베이","타이중","가오슝","상품","수량","금액","메모","공책","펜","메모지","봉투","연필","선물","방문"]
][n];
const [a,b,c,item,qty,price,memo,book,pen,pad,env,pencil,box,pickup]=labels;
let tables=[
 {name:a,format:"csv",text:`ID,${item},${qty},${price},${memo}\n001,${book},3,360,${pickup}\n002,${pen},1,590,\n003,${pad},4,180,`},
 {name:b,format:"tsv",text:`${item}\tID\t${price}\t${qty}\n${env}\t004\t120\t6\n${pencil}\t005\t90\t3\n${pad}\t003\t180\t4`},
 {name:c,format:"csv",text:`ID,${qty},${item},${price},${memo}\n006,2,${box},760,${pickup}\n007,1,${book},120,\n008,5,${env},100,`}
];
let selected=0,demo=true,report=null,matrix=false,editing=-1,sequence=0,lock=false;
let offsets=[];
$("source").value=t.source;
const bytes=text=>new TextEncoder().encode(text).length;
const node=(tag,text,cls)=>{
 const el=document.createElement(tag);
 if(text!=null)el.textContent=text;
 if(cls)el.className=cls;
 return el;
};
function mark(i){
 const dot=node("span",null,"mark");
 dot.style.setProperty("--mark",["#128574","#457ad1","#c47528","#975aae","#9a5566"][i%5]);
 dot.setAttribute("aria-hidden","true");return dot;
}
function status(text,err=false){
 $("status").textContent=text;$("status").classList.toggle("err",err);
}
function controls(){
 for(const id of ["reset","open","add","mode","trace","source","dedup","protect","to","matrix","copy","save","prev","next","up","down","edit","remove","apply"])$(id).disabled=lock;
 for(const el of $("sources").querySelectorAll("button"))el.disabled=lock;
 $("demo").hidden=!demo;
 $("source").disabled=lock||!$("trace").checked;
 $("up").disabled=lock||selected<1;
 $("down").disabled=lock||selected>=tables.length-1;
 $("edit").disabled=$("remove").disabled=lock||!tables.length;
 $("add").disabled=$("open").disabled=lock||tables.length>=16;
 $("copy").disabled=$("save").disabled=$("matrix").disabled=lock||!report;
 $("prev").disabled=lock||matrix||!report||!offsets.length;
 $("next").disabled=lock||matrix||report?.next_offset==null;
}
function sources(){
 const nodes=tables.map(({name,format},i)=>{
  const li=node("li"),btn=node("button"),s=report?.sources[i];
  const heading=node("b",name);heading.title=name;
  btn.append(mark(i),heading,node("span",format.toUpperCase(),"fmt"));
  if(s)btn.append(node("small",s.rows+" "+t.row+(s.missing.length?"  ·  "+t.missing+" "+s.missing.length:"")));
  btn.setAttribute("aria-pressed",String(i===selected));
  btn.onclick=()=>{
   selected=i;
   Array.from($("sources").children).forEach((e,j)=>e.firstChild.setAttribute("aria-pressed",String(i===j)));
   controls();
  };
  li.append(btn);return li;
 });
 $("sources").replaceChildren(...nodes);
 $("count").textContent=tables.length+" / 16";
 $("hint").textContent=demo?t.sample:t.hint;
}
function cell(row,value,label,scope,index){
 const td=node(scope?"th":"td");
 if(scope)td.scope=scope;
 if(label!=null)td.dataset.label=label;
 const span=node("span",null,"cell");
 if(index!=null)span.append(mark(index));
 if(value==null){
  td.className="missing";
  span.append("—",node("span",t.missing,"sr"));
 }else span.append(value);
 td.append(span);row.append(td);
}
function draw(note=""){
 const head=$("fields"),body=$("rows");
 head.replaceChildren();body.replaceChildren();
 $("caption").textContent=matrix?t.matrix:t.preview;
 $("matrix").textContent=matrix?t.back:t.matrix;
 $("matrix").setAttribute("aria-pressed",String(matrix));
 $("range").textContent="";
 for(const key of ["total","kept","duplicates","filled"])$(key).textContent=report?.summary[key]?.toLocaleString()??"—";
 if(report){
  const {columns,items,sources,summary,offset,excluded}=report,trace=$("trace").checked;
  const headers=matrix?[t.source,...columns.slice(trace?1:0),...excluded]:columns;
  for(const title of headers)cell(head,title,null,"col");
  const frag=document.createDocumentFragment();
  let owner=0,end=sources[0].kept;
  for(let i=0;i<(matrix?sources.length:items.length);i++){
   if(!matrix)while(end<=offset+i){owner++;end+=sources[owner].kept;}
   const src=sources[matrix?i:owner],tr=node("tr");
   headers.forEach((h,j)=>{
    const col=matrix?j-1+Number(trace):j;
    const missing=col>=columns.length?src.excluded_missing.includes(col-columns.length):src.missing.includes(col);
    const value=matrix?(j===0?src.name:missing?t.missing:t.present):missing?null:items[i][j];
    cell(tr,value,h,j===0?"row":null,j===0&&(trace||matrix)?(matrix?i:owner):null);
    if(matrix&&j&&missing)tr.lastChild.className="missing";
   });
   frag.append(tr);
  }
  body.append(frag);
  if(!matrix&&!items.length)note=t.noRows;
  $("range").textContent=matrix?sources.length+" "+t.tables:summary.kept?(offset+1)+"–"+(offset+items.length)+" / "+summary.kept:"";
  status(excluded.length?t.excluded+" · "+excluded.join("、"):t.ready);
 }
 $("note").hidden=!note;$("note").textContent=note;
 const box=$("rows").closest(".scroller");box.scrollTop=box.scrollLeft=0;
}
function params(){
 const args={tables,mode:$("mode").value,dedup:$("dedup").checked};
 if($("trace").checked)args.source_column=$("source").value;
 return args;
}
async function query(options){
 const request=JSON.stringify(options);
 if(bytes(request)>65536)throw Error(t.large);
 const id=++sequence;
 const rpc={jsonrpc:"2.0",id,method:"tools/call",params:{name:"table_stack",arguments:{request}}};
 const raw=await host.postMessage("analysis\n"+JSON.stringify(rpc));
 if(!raw.startsWith("{"))throw Error(t.fail);
 const reply=JSON.parse(raw);
 if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
  const msg=reply.result?.content?.[0]?.text;
  throw Error(n===0&&msg?msg:options.mode==="strict"?t.mismatch:options.mode==="common"?t.absent:t.invalid);
 }
 return reply.result.structuredContent;
}
async function work(action){
 if(lock)return;
 lock=true;controls();
 try{await action();}
 catch(e){status(e.message||t.fail,true);}
 finally{lock=false;controls();}
}
async function refresh(offset=0){
 if(!offset)offsets=[];
 matrix=false;report=null;
 if(tables.length<2){sources();draw(t.empty);status(t.empty);return;}
 try{
  report=await query({...params(),offset,limit:20});
  sources();draw();
 }catch(e){
  sources();draw(e.message);status(t.invalid,true);
 }
}
function edit(i=-1,draft){
 editing=i;
 const data=draft??tables[i];
 $("edtitle").textContent=i<0?t.add:t.edit;
 $("name").value=data?.name??(t.source+" "+(demo?1:tables.length+1));
 $("data").value=data?.text??"";
 $("format").value=data?.format??"csv";
 $("error").textContent="";
 $("editor").showModal();$("data").focus();
}
$("editor").onclose=()=>{$("data").value="";};
$("cancel").onclick=()=>$("editor").close();
$("data").onpaste=e=>{
 if($("data").value&&!($("data").selectionStart===0&&$("data").selectionEnd===$("data").value.length))return;
 if(e.clipboardData?.getData("text/plain").includes("\t")&&$("format").value==="csv")$("format").value="tsv";
};
$("form").onkeydown=e=>{
 if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)&&!e.isComposing){e.preventDefault();$("form").requestSubmit();}
};
$("form").onsubmit=e=>{
 e.preventDefault();
 const name=$("name").value.trim(),text=$("data").value,format=$("format").value;
 const next=demo&&editing<0?[]:tables.slice();
 if(!name||next.some((s,i)=>s.name===name&&i!==editing)){$("error").textContent=t.names;return;}
 const index=editing<0?next.length:editing;
 next[index]={name,text,format};
 if(bytes(JSON.stringify({...params(),tables:next,offset:0,limit:20}))>65536){$("error").textContent=t.large;return;}
 $("editor").close();
 tables=next;selected=index;demo=false;work(()=>refresh());
};
$("edit").onclick=()=>edit(selected);
$("add").onclick=()=>edit();
$("open").onclick=()=>work(async()=>{
 const reply=await host.postMessage("table-open");
 if(reply==="C")return;
 const end=reply.indexOf("\n");
 if(end<3||!reply.startsWith("D\t"))throw Error(t.fail);
 const name=reply.slice(2,end),text=reply.slice(end+1);
 let format=name.split(".").pop().toLowerCase();
 if(format==="ndjson")format="jsonl";
 if(format==="json"&&/^\s*\[\s*\{/.test(text))format="records";
 if(!["csv","tsv","records","json","jsonl"].includes(format))throw Error(t.fail);
 // 先讓使用者檢查來源名稱和欄位，取消不會替換工作區。
 edit(-1,{name,text,format});
});
function change(step){
 work(async()=>{
  if(!step){
   tables.splice(selected,1);
   selected=Math.max(0,Math.min(selected,tables.length-1));
  }else{
   const j=selected+step;
   [tables[selected],tables[j]]=[tables[j],tables[selected]];selected=j;
  }
  await refresh();
  requestAnimationFrame(()=>$("sources").children[selected]?.firstChild.focus());
 });
}
$("up").onclick=()=>change(-1);
$("down").onclick=()=>change(1);
$("remove").onclick=()=>change(0);
$("reset").onclick=()=>{
 if(!demo&&tables.length){$("confirm").returnValue="";$("confirm").showModal();}
 else reset();
};
$("confirm").onclose=()=>{if($("confirm").returnValue==="clear")reset();};
function reset(){
 tables=[];selected=0;demo=false;$("mode").value="union";
 $("dedup").checked=false;$("trace").checked=$("protect").checked=true;$("source").value=t.source;
 work(()=>refresh());
};
$("matrix").onclick=()=>{matrix=!matrix;draw();controls();};
for(const key of ["mode","dedup","trace","source"])$(key).onchange=()=>work(()=>refresh());
$("prev").onclick=()=>work(()=>refresh(offsets.pop()));
$("next").onclick=()=>work(()=>{
 offsets.push(report.offset);return refresh(report.next_offset);
});
async function output(copy){
 const to=copy?"tsv":$("to").value,options={...params(),protect:$("protect").checked,to,limit:100};
 const chunks=[];
 let offset=0,size=0;
 do{
  const page=await query({...options,offset});
  const chunk=offset?page.text.slice(page.text.indexOf("\n")+1):page.text;
  size+=bytes(chunk)+(offset?1:0);
  if(copy&&size>16384)throw Error(t.tooBig);
  if(size>256*1024)throw Error(t.large);
  chunks.push(chunk);offset=page.next_offset;
 }while(offset!==null);
 const text=chunks.join("\n");
 if(text.includes("\0"))throw Error(t.invalid);
 const response=await host.postMessage((copy?"clip\n":"table-copy\n"+to+"\n")+text);
 if(response==="C")return;
 if(copy&&response==="OK")status(t.copied);
 else if(!copy&&response.startsWith("S\t"))status(t.saved+" · "+response.slice(2));
 else throw Error(t.fail);
}
$("copy").onclick=()=>work(()=>output(true));
$("save").onclick=()=>work(()=>output(false));
work(()=>refresh());
})();
