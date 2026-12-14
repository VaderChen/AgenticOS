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
document.querySelectorAll(".switches span:not(#extract)").forEach((node,i)=>node.textContent="ims"[i]+" · "+t[4+i]);
["prev","next"].forEach((id,i)=>$(id).setAttribute("aria-label",t[13+i]));
$("extract").textContent=({zh:"擷取群組為 JSON",ja:"グループを JSON で抽出",ko:"그룹을 JSON으로 추출"})[lang]||"Extract groups as JSON";
function mode(){
  $("template").hidden=$("records").checked;
  $("result").textContent=$("records").checked?"JSON":t[10];
}
$("records").onchange=mode;
const host=window.webkit?.messageHandlers?.documentEditor;
let version=0,busy=false;
function status(text,bad=false){$("status").textContent=text;$("status").className=bad?"error":"";}
function invalidate(){
  version++;$("results").hidden=true;status("");
  for(const id of ["preview","list","highlight"])$(id).replaceChildren();
}
function show(input,data){
  const chars=Array.from(input),list=$("list"),area=$("highlight");
  list.replaceChildren();area.replaceChildren();
  let pos=0;
  const read=([a,b])=>chars.slice(a,b).join("");
  data.matches.forEach(({spans,text},i)=>{
    const [start,end]=spans[0];
    area.append(read([pos,start]));
    const mark=document.createElement("mark");
    mark.textContent=text||"│";area.append(mark);pos=end;
    const entry=document.createElement("details"),label=document.createElement("summary");
    label.textContent="#"+(data.offset+i+1)+"  ·  "+t[23]+" ["+start+", "+end+")";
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
  const output=data.records?JSON.stringify(data.records):data.preview;
  $("preview").textContent=output;
  $("copy").disabled=!output;
  $("results").hidden=false;
  if(list.firstChild) list.firstChild.open=true;
  else list.textContent=t[16];
  $("prev").disabled=!data.offset;$("next").disabled=data.next_offset===null;
  $("prev").onclick=()=>run(Math.max(0,data.offset-40));
  $("next").onclick=()=>run(data.next_offset);
  status(data.count?t[15]+" "+data.count+"  ·  "+(data.offset+1)+"–"+(data.offset+data.matches.length):t[16]);
}
async function run(offset=0){
  if(busy || !$("form").reportValidity())return;
  busy=true;$("run").disabled=true;invalidate();const generation=version;
  status(t[17]);
  const req={text:$("text").value,pattern:$("pattern").value,...($("records").checked?{records:true}:{replacement:$("replacement").value}),
    flags:["i","m","s"].filter(f=>$(f).checked).join(""),offset};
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
