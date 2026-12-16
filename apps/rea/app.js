"use strict";
(()=>{
const labels={
 zh:"反組譯工具|開啟檔案|指令集|起始位址|載入範例|反組譯|複製結果|位址|機器碼|指令|運算元|上一頁|下一頁|搜尋本頁|十六進位資料|無法解碼，請檢查檔案、位址或輸入資料。|已複製|處理中…|請輸入十六進位資料或開啟檔案",
 en:"Disassembler|Open file|Architecture|Base address|Example|Disassemble|Copy results|Address|Bytes|Instruction|Operands|Previous|Next|Filter page|Hex bytes|Cannot decode. Check the file, address or input.|Copied|Working…|Enter hex bytes or open a file",
 ja:"逆アセンブラ|ファイルを開く|命令セット|開始アドレス|例|逆アセンブル|結果をコピー|アドレス|バイト|命令|オペランド|前へ|次へ|ページ内検索|16 進データ|ファイル、アドレス、入力を確認してください。|コピーしました|処理中…|16 進データを入力するかファイルを開いてください",
 ko:"디스어셈블러|파일 열기|명령어 세트|시작 주소|예제|디스어셈블|결과 복사|주소|바이트|명령어|피연산자|이전|다음|페이지 검색|16진수 데이터|파일, 주소 또는 입력을 확인하세요.|복사됨|처리 중…|16진수 데이터를 입력하거나 파일을 여세요"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|");
const $=id=>document.getElementById(id);
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title="REA · "+t[0];
document.querySelectorAll("[data-i]").forEach(el=>el.textContent=t[el.dataset.i]);
for(const [key,index] of [["filter",13],["hex",14]]){
 $(key).placeholder=t[index];$(key).setAttribute("aria-label",t[index]);
}
const bridge=window.webkit?.messageHandlers?.documentEditor;
const examples={x64:"8D 04 37 C3",x86:"8B 44 24 04 03 44 24 08 C3",arm64:"20 00 00 0B C0 03 5F D6",arm:"01 00 80 E0 1E FF 2F E1",thumb:"40 18 70 47"};
let report,source,history=[],busy=false,visible=[];
function render(){
 const body=document.querySelector("tbody"),q=$("filter").value.trim().toLowerCase();
 body.replaceChildren();
 visible=[];
 for(const row of report?.rows||[]){
  const values=[row.address,row.bytes,row.mnemonic,row.operands];
  if(q&&!values.join(" ").toLowerCase().includes(q))continue;
  const tr=body.insertRow();
  if(row.data)tr.className="data";
  for(const v of values)tr.insertCell().textContent=v;
  visible.push(values.join("\t"));
 }
 document.querySelector(".scroll").scrollTop=0;
 $("copy").disabled=busy||!visible.length;
 $("prev").disabled=busy||!history.length;
 $("next").disabled=busy||report?.next_offset==null;
 $("count").textContent=report?visible.length+" / "+report.rows.length+" · +0x"+report.offset.toString(16):"";
 $("info").textContent=busy?t[17]:report?[report.format,report.section,report.arch,report.size+" B"].filter(Boolean).join(" · "):t[18];
}
async function request(action){
 if(busy)return;
 const input=action==="hex"?{arch:$("arch").value,address:$("address").value,hex:$("hex").value}:action==="open"?null:source;
 const offset=action==="next"?report.next_offset:action==="prev"?history.at(-1):0;
 const payload=input?"hex\n"+JSON.stringify({...input,offset}):action==="open"?"open":"page\n"+offset;
 busy=true;$("message").textContent="";render();
 try{
  const raw=await bridge.postMessage(payload);
  if(raw==="C")return;
  const result=JSON.parse(raw);
  if(!result.rows?.length)throw Error();
  if(action==="next")history.push(report.offset);
  else if(action==="prev")history.pop();
  else history=[];
  report=result;source=input;$("filter").value="";
 }catch{
  $("message").textContent=t[15];report=null;history=[];
 }finally{busy=false;render()}
}
$("run").onclick=()=>request("hex");
$("example").onclick=()=>{$("hex").value=examples[$("arch").value];request("hex")};
for(const id of ["open","prev","next"])$(id).onclick=()=>request(id);
$("filter").oninput=render;
$("copy").onclick=async()=>{
 try{
  if(await bridge.postMessage("clip\n"+visible.join("\n"))!=="OK")throw Error();
  $("copy").textContent=t[16];setTimeout(()=>$("copy").textContent=t[6],1100);
 }catch{$("message").textContent=t[15]}
};
$("hex").onkeydown=e=>{if(e.key==="Enter"&&(e.metaKey||e.ctrlKey)){e.preventDefault();request("hex")}};
render();
})();
