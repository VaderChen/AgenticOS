"use strict";
const $=id=>document.getElementById(id);
const words={
 zh:["正規表示式測試","範例","執行","模式","忽略大小寫","多行","點號包含換行","測試文字","取代範本（留空會移除符合文字）","本頁反白","全部取代預覽","捕獲群組","複製","上一頁","下一頁","符合","沒有符合項目","比對中…","已複製","請手動複製","無法連線到本機工具","空字串","未參與","位置"],
 en:["Regex Lab","Example","Run","Pattern","Ignore case","Multiline","Dot matches newline","Test text","Replacement (empty removes matches)","Page highlights","Replace all preview","Capture groups","Copy","Previous","Next","Matches","No matches","Matching…","Copied","Copy manually","Local tool unavailable","Empty string","Unmatched","Range"],
 ja:["正規表現テスト","例","実行","パターン","大文字と小文字を区別しない","複数行","ドットに改行を含む","テスト文字列","置換（空欄で一致を削除）","このページの一致","すべて置換のプレビュー","キャプチャ","コピー","前へ","次へ","一致","一致なし","検索中…","コピーしました","手動でコピーしてください","ローカルツールを利用できません","空文字列","不一致","範囲"],
 ko:["정규식 테스트","예제","실행","패턴","대소문자 무시","여러 줄","점에 줄바꿈 포함","테스트 텍스트","바꿀 내용 (비우면 삭제)","현재 페이지 일치","모두 바꾸기 미리보기","캡처 그룹","복사","이전","다음","일치","일치 없음","검색 중…","복사됨","직접 복사하세요","로컬 도구 사용 불가","빈 문자열","불일치","범위"]
};
const lang=(navigator.language||"en").split("-")[0],t=words[lang]||words.en;
document.documentElement.lang=lang==="zh"?"zh-TW":words[lang]?lang:"en";
document.title=document.querySelector("h1").textContent=t[0];
for(const [id,i] of Object.entries({sample:1,run:2,source:9,result:10,groups:11,copy:12}))$(id).textContent=t[i];
document.querySelectorAll(".field").forEach((node,i)=>node.textContent=t[[3,7,8][i]]);
const [literalLabel,plainReplacement]=({
  zh:["純文字","取代文字（留空會移除符合文字）"],
  ja:["文字列検索","置換文字列（空欄で削除）"],
  ko:["일반 텍스트","바꿀 텍스트 (비우면 삭제)"]
})[lang]||["Plain text","Replacement text (empty removes matches)"];
const flags=["i","m","s","l"];
flags.forEach((id,i)=>$(id).nextElementSibling.textContent=id==="l"?literalLabel:id+" · "+t[4+i]);
["prev","next"].forEach((id,i)=>$(id).setAttribute("aria-label",t[13+i]));
const [operationLabel,extract,split]=({
  zh:["操作","擷取群組為 JSON","切分為 JSON"],
  ja:["操作","グループを JSON で抽出","JSON に分割"],
  ko:["작업","그룹을 JSON으로 추출","JSON으로 분할"]
})[lang]||["Operation","Extract groups as JSON","Split into JSON"];
$("operationLabel").textContent=operationLabel;
const operation=$("operation");
const [keep,exclude,around,filtered,linesLabel,selected]=({
  zh:["保留符合行","排除符合行","前後各幾行","篩選結果","原文行號","選取行數"],
  ja:["一致する行を残す","一致する行を除外","前後の行数","絞り込み結果","元の行番号","選択行数"],
  ko:["일치하는 줄 유지","일치하는 줄 제외","앞뒤 줄 수","필터 결과","원본 줄 번호","선택한 줄 수"]
})[lang]||["Keep matching lines","Exclude matching lines","Lines before and after","Filtered text","Source lines","Selected lines"];
const [separateLabel,beforeLabel,afterLabel]=({
  zh:["分開設定","前幾行","後幾行"],ja:["個別に設定","前の行数","後の行数"],
  ko:["따로 설정","앞 줄 수","뒤 줄 수"]
})[lang]||["Set separately","Lines before","Lines after"];
$("numbers-label").textContent=({zh:"輸出原文行號",ja:"元の行番号を付ける",ko:"원본 줄 번호 포함"})[lang]||"Include source line numbers";
$("separate-label").textContent=separateLabel;
$("after-label").textContent=afterLabel;
$("separate").onchange=()=>{
  if($("separate").checked)$("after-context").value=$("context").value;
  mode();
};
const lineMode=()=>operation.value==="keep"||operation.value==="exclude";
const [specific,ordinal,chosen]=({
  zh:["指定筆次取代","全文比對筆次（從 1 起算）","已選"],
  ja:["指定した一致を置換","全文での一致番号（1 から）","選択数"],
  ko:["지정한 항목 바꾸기","전체 일치 번호 (1부터)","선택"],
})[lang]||["Replace selected matches","Match numbers across all pages (from 1)","Selected"];
$("only-label").textContent=ordinal;
const [frequency,groupLabel]=({
  zh:["出現次數統計","群組編號或名稱（0 代表完整比對）"],
  ja:["出現回数","グループ番号または名前（0 は一致全体）"],
  ko:["빈도 집계","그룹 번호 또는 이름 (0은 전체 일치)"]
})[lang]||["Frequency","Group number or name (0 for the full match)"];
$("frequency-label").textContent=groupLabel;
const groupModes=({zh:["擷取群組清單","擷取不重複的值"],ja:["グループの値を抽出","重複を除いて抽出"],ko:["그룹 값 추출","중복 없이 추출"]})[lang]||["Extract group values","Extract unique values"];
[t[10],extract,extract.replace("JSON","CSV"),split,keep,exclude,specific,frequency,...groupModes].forEach((label,i)=>operation.options[i].textContent=label);
const [formatMode,formatLabel]=({
  zh:["依範本擷取","擷取範本（各筆以換行分隔）"],
  ja:["テンプレートで抽出","抽出テンプレート（改行区切り）"],
  ko:["템플릿으로 추출","추출 템플릿 (줄바꿈으로 구분)"]
})[lang]||["Extract with template","Extraction template (newline separated)"];
operation.add(new Option(formatMode,"format"),1);
function mode(){
  const formatting=operation.value==="format";
  const literal=$("l").checked;
  $("m").disabled=$("s").disabled=literal;
  $("replacement").placeholder=literal&&!formatting?"":"$1 · ${name} · $$";
  $("replacement").required=formatting;
  document.querySelector('label[for="replacement"]').textContent=formatting?formatLabel:literal?plainReplacement:t[8];
  $("frequency-box").hidden=$("frequency").disabled=!["frequency","values","unique"].includes(operation.value);
  const limited=operation.value==="only";
  $("selection").hidden=$("only").disabled=!limited;
  $("template").hidden=!formatting&&!limited&&operation.value!=="replace";
  const separate=$("separate").checked;
  $("numbers-box").hidden=$("numbers").disabled=!lineMode();
  $("around").hidden=$("context").disabled=operation.value!=="keep";
  $("separate-box").hidden=$("separate").disabled=$("context").disabled;
  $("context-label").textContent=separate?beforeLabel:around;
  $("after-box").hidden=$("after-context").disabled=$("context").disabled||!separate;
  $("groups").textContent=lineMode()?linesLabel:t[11];
  $("result").textContent=formatting?formatMode:lineMode()?filtered:limited?specific:operation.value==="replace"?t[10]:operation.value==="csv"?"CSV":"JSON";
}
operation.onchange=$("l").onchange=mode;
const host=window.webkit?.messageHandlers?.documentEditor;
let version=0,busy=false;
function status(text,bad=false){$("status").textContent=text;$("status").className=bad?"error":"";}
function invalidate(){
  version++;$("results").hidden=true;status("");
  for(const id of ["preview","list","highlight","ranking"])$(id).replaceChildren();
}
function showFrequency(rows){
  const chart=$("ranking");
  chart.hidden=!rows?.length;
  if(chart.hidden)return;
  chart.textContent=frequency+" · "+Math.min(10,rows.length)+" / "+rows.length;
  for(const {value,count} of rows.slice(0,10)){
    const row=document.createElement("div"),label=document.createElement("span");
    const bar=document.createElement("progress"),number=document.createElement("b");
    label.textContent=label.title=JSON.stringify(value);
    bar.max=rows[0].count;bar.value=count;bar.setAttribute("aria-hidden","true");
    number.textContent=count;
    row.append(label,bar,number);chart.append(row);
  }
}
function show(input,data){
  const chars=Array.from(input),list=$("list"),area=$("highlight");
  list.replaceChildren();area.replaceChildren();
  let pos=0;
  const read=([a,b])=>chars.slice(a,b).join("");
  data.matches.forEach(({spans,text,line,selected:use},i)=>{
    const [start,end]=spans[0];
    area.append(read([pos,start]));
    const mark=document.createElement("mark");
    if(use===false)mark.classList.add("skipped");
    mark.textContent=text||"│";area.append(mark);pos=end;
    const entry=document.createElement("details"),label=document.createElement("summary");
    label.textContent="#"+(line??(data.offset+i+1))+"  ·  "+t[23]+" ["+start+", "+end+")";
    if(use)label.textContent="✓ "+label.textContent;
    entry.append(label);
    const renderGroups=()=>{
      if(entry.childElementCount>1)return;
      spans.forEach((span,index)=>{
        const row=document.createElement("div"),code=document.createElement("code");
        row.append((data.groups[index]||"$"+index)+"  ");
        code.textContent=span?(read(span)||t[21]):t[22];
        row.append(code);entry.append(row);
      });
    };
    if(i===0)renderGroups();
    entry.ontoggle=()=>{
      if(entry.open)renderGroups();
      mark.classList.toggle("active",entry.open);
      if(entry.open)area.scrollTop=Math.max(0,mark.offsetTop-area.offsetTop-8);
    };
    list.append(entry);
  });
  area.append(read([pos,chars.length]));
  showFrequency(data.frequencies);
  const output=data.values?JSON.stringify(data.values):data.frequencies?JSON.stringify(data.frequencies):data.records||data.parts?JSON.stringify(data.records??data.parts):data.preview;
  $("preview").textContent=output;
  $("copy").disabled=!output;
  $("results").hidden=false;
  if(list.firstChild) list.firstChild.open=true;
  else list.textContent=t[16];
  $("prev").disabled=!data.offset;$("next").disabled=data.next_offset===null;
  $("prev").onclick=()=>run(Math.max(0,data.offset-40));
  $("next").onclick=()=>run(data.next_offset);
  status(data.count?(lineMode()?selected:t[15])+" "+data.count+"  ·  "+(data.offset+1)+"–"+(data.offset+data.matches.length)+(data.selected_count?"  ·  "+chosen+" "+data.selected_count:""):t[16]);
}
async function run(offset=0){
  if(busy || !$("form").reportValidity())return;
  busy=true;$("run").disabled=true;invalidate();const generation=version;
  status(t[17]);
  const options=lineMode()?{
    lines:operation.value,line_numbers:$("numbers").checked,
    ...($("context").disabled?{}:$("separate").checked?
      {before_context:$("context").valueAsNumber,after_context:$("after-context").valueAsNumber}:
      {context:$("context").valueAsNumber})
  }:
    !$("frequency").disabled?{[operation.value]:$("frequency").value.trim()}:
    operation.value==="format"?{format:$("replacement").value}:
    operation.value==="only"?{only:$("only").value,replacement:$("replacement").value}:
    operation.value==="replace"?{replacement:$("replacement").value}:{[operation.value]:true};
  const req={text:$("text").value,pattern:$("pattern").value,...options,
    flags:flags.filter(f=>!$(f).disabled&&$(f).checked).join(""),offset};
  try{
    const raw=await host.postMessage("regex\n"+JSON.stringify(req));
    if(generation!==version)return;
    const data=JSON.parse(raw);
    if(data.error)status(data.error,true);else show(req.text,data);
  }catch{if(generation===version)status(t[20],true);}
  finally{busy=false;$("run").disabled=false;}
}
$("form").oninput=invalidate;
$("form").onsubmit=e=>{e.preventDefault();run();};
$("form").onkeydown=e=>{
  if((e.ctrlKey||e.metaKey)&&e.key==="Enter"&&!e.isComposing){e.preventDefault();run();}
};
$("sample").onclick=()=>{
  invalidate();$("form").reset();mode();
  $("pattern").value="(?P<name>[a-z]+)=(\\d+)";
  $("text").value="🗂  files=18   pages=64\n📎  files=3    pages=12";
  $("replacement").value="${name}: $2";
};
$("copy").onclick=async()=>{
  const content=$("preview").textContent,generation=version;
  try{
    if(await host.postMessage("clip\n"+content)!=="OK")throw Error();
    if(version===generation)status(t[18]);
  }catch{if(version===generation)status(t[19],true);}
};
$("sample").onclick();
