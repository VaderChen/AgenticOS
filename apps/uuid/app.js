"use strict";
(()=>{
  const $=id=>document.getElementById(id);
  const labels={
    zh:["UUID 工具","產生","檢查","版本","數量","格式","產生 UUID","輸入 UUID","解析","標準","無連字號","大寫","URN","複製","全部複製","已複製","請按 Ctrl 或 ⌘ + C 複製。","隨機識別碼。點選任一筆可檢查格式。","同批共用毫秒時間，依隨機尾碼排序。點選可查看時間。","請檢查 UUID 格式、版本與變體。","無法取得隨機資料。","Unix 毫秒"],
    en:["UUID Tools","Generate","Inspect","Version","Count","Format","Generate UUIDs","Enter UUID","Inspect","Standard","Compact","Uppercase","URN","Copy","Copy all","Copied","Press Ctrl or ⌘ + C to copy.","Random identifiers. Select one to inspect its formats.","Each batch shares a timestamp and sorts by random suffix. Select a UUID to see its time.","Check the UUID format, version and variant.","Random data unavailable.","Unix ms"],
    ja:["UUID ツール","生成","解析","バージョン","個数","形式","UUID を生成","UUID を入力","解析","標準","ハイフンなし","大文字","URN","コピー","すべてコピー","コピーしました","Ctrl または ⌘ + C でコピーします。","ランダムな識別子。選択すると形式を確認できます。","同じミリ秒の識別子をランダムな末尾で並べます。選択すると時刻を確認できます。","形式、バージョン、バリアントを確認してください。","乱数を取得できません。","Unix ミリ秒"],
    ko:["UUID 도구","생성","분석","버전","수량","형식","UUID 생성","UUID 입력","분석","표준","하이픈 없음","대문자","URN","복사","모두 복사","복사됨","Ctrl 또는 ⌘ + C로 복사하세요.","무작위 식별자입니다. 선택하면 형식을 확인할 수 있습니다.","같은 밀리초의 식별자를 무작위 접미사로 정렬합니다. 선택하면 시간을 확인할 수 있습니다.","UUID 형식과 버전, 변형을 확인하세요.","난수를 가져올 수 없습니다.","Unix 밀리초"]
  };
  const lang=navigator.language.split("-")[0], t=labels[lang]||labels.en;
  document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
  document.title=t[0];
  ["title","generate","inspect","versionLabel","countLabel","formatLabel","run","inputLabel","check"].forEach((id,i)=>$(id).textContent=t[i]);
  const formats=["standard","compact","upper","urn"];
  formats.forEach((key,i)=>$("format").add(new Option(t[i+9],key)));
  const messages={
    zh:["批次轉換","每行一筆 UUID、GUID-LE 或 Base64URL","轉換","請輸入 1 至 100 筆，總長不超過 8 KiB","第 {n} 行的 UUID 無效"],
    ja:["一括変換","UUID、GUID-LE、Base64URL を各行に 1 件","変換","1～100 件、合計 8 KiB 以内","{n} 行目の UUID が無効です"],
    ko:["일괄 변환","한 줄에 UUID, GUID-LE 또는 Base64URL 한 개","변환","1~100개, 총 8 KiB 이하","{n}번째 줄의 UUID가 잘못되었습니다"],
    en:["Batch convert","One UUID, GUID-LE or Base64URL per line","Convert","Enter 1–100 IDs, up to 8 KiB total","Invalid UUID on line {n}"]
  };
  const ui=messages[lang]||messages.en;
  const filters=({
    zh:"篩選|全部保留|去除重複|只列重複|只列單次|來源行|沒有符合的識別碼",
    ja:"絞り込み|すべて|重複を除く|重複のみ|一度だけ|元の行|該当する識別子がありません",
    ko:"필터|모두 유지|중복 제거|중복만|한 번만|원본 행|일치하는 식별자가 없습니다"
  }[lang]||"Filter|Keep all|Deduplicate|Duplicates only|Once only|Source lines|No matching IDs").split("|");
  $("filterLabel").textContent=filters[0];
  ["all","unique","duplicates","singletons"].forEach((mode,i)=>$("filter").add(new Option(filters[i+1],mode)));
  $("convert").textContent=ui[0];
  $("listLabel").textContent=ui[1];
  $("targetLabel").textContent=t[5];
  $("apply").textContent=ui[2];
  $("format").add(new Option("GUID-LE","guid_le"));
  $("format").add(new Option("Base64URL","base64url"));
  const decimalLabel={zh:"十進位",ja:"10進数",ko:"십진수"}[lang]||"Decimal";
  $("format").add(new Option("{GUID}","braced"));
  $("format").add(new Option(decimalLabel+" (dec:)","decimal"));
  $("target").replaceChildren(...Array.from($("format").options,o=>o.cloneNode(true)));
  $("copyAll").textContent=t[14];
  const rows=$("rows"), input=$("input"), fallback=$("fallback");
  let batch=[], serial=0;
  function status(message,error=false){
    $("status").textContent=message;
    $("status").classList.toggle("error",error);
  }
  function reset(){
    serial++;rows.replaceChildren();rows.hidden=fallback.hidden=true;
    fallback.value="";$("copyAll").disabled=true;status("");
  }
  async function copy(text){
    const request=++serial;
    fallback.hidden=true;
    try{
      const host=window.webkit?.messageHandlers?.documentEditor;
      if(host){
        if(await host.postMessage("clip\n"+text)!=="OK")throw Error();
      }else await navigator.clipboard.writeText(text);
      if(request===serial)status(t[15]);
    }catch{
      if(request!==serial)return;
      fallback.hidden=false;fallback.value=text;fallback.focus();fallback.select();status(t[16]);
    }
  }
  function format(hex,style){
    if(style==="guid_le")return "guid-le:"+guid(hex);
    if(style==="base64url")return base64url(hex);
    const id=[hex.slice(0,8),hex.slice(8,12),hex.slice(12,16),hex.slice(16,20),hex.slice(20)].join("-");
    if(style==="braced")return "{"+id.toUpperCase()+"}";
    if(style==="decimal")return "dec:"+BigInt("0x"+hex).toString();
    return style==="compact"?hex:style==="upper"?id.toUpperCase():style==="urn"?"urn:uuid:"+id:id;
  }
  function row(key,value,open){
    const item=document.createElement("div"), label=document.createElement("span");
    const data=document.createElement(open?"button":"span"), button=document.createElement("button");
    item.className="row";label.className="key";data.className="value";
    label.textContent=key;data.textContent=value;
    if(open)data.onclick=()=>{input.value=value;mode(true);inspect();};
    button.textContent=t[13];button.setAttribute("aria-label",t[13]+" "+key);
    button.onclick=()=>copy(value);
    item.append(label,data,button);rows.append(item);rows.hidden=false;
  }
  // Windows GUID 的前三個欄位採小端序，尾端八個位元組維持原順序。
  function guid(hex){
    const bytes=hex.match(/../g);
    return [3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15].map(i=>bytes[i]).join("");
  }
  function base64url(hex){
    return btoa(String.fromCharCode(...hex.match(/../g).map(b=>parseInt(b,16))))
      .slice(0,22).replaceAll("+","-").replaceAll("/","_");
  }
  $("inputLabel").textContent=t[7]+" / GUID-LE / Base64URL / dec:";
  function parse(raw){
    if(raw.length>45)return null;
    let text=raw.toLowerCase();
    if(/^dec:[0-9]{1,39}$/.test(text)){
      const value=BigInt(text.slice(4));
      if(value >= (1n<<128n))return null;
      text=value.toString(16).padStart(32,"0");
    }
    if(/^guid-le:[0-9a-f]{32}$/.test(text))text=guid(text.slice(8));
    if(/^[a-zA-Z0-9_-]{22}$/.test(raw)){
      const bytes=atob(raw.replaceAll("-","+").replaceAll("_","/")+"==");
      text=Array.from(bytes,c=>c.charCodeAt(0).toString(16).padStart(2,"0")).join("");
      if(base64url(text)!==raw)return null;
    }
    if(text.startsWith("urn:uuid:"))text=text.slice(9);
    else if(text.startsWith("{")&&text.endsWith("}"))text=text.slice(1,-1);
    else if(/^[a-f0-9]{32}$/.test(text))text=format(text,"standard");
    if(!/^[a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12}$/.test(text))return null;
    const hex=text.replaceAll("-","");
    const version=/^0+$/.test(hex)?"nil":/^f+$/.test(hex)?"max":"v"+hex[12];
    if(version.startsWith("v")&&(!/[1-8]/.test(hex[12])||!/[89ab]/.test(hex[16])))return null;
    return {hex,version};
  }
  function inspect(){
    reset();
    const parsed=parse(input.value.trim());
    if(!parsed)return status(t[19],true);
    const {hex,version}=parsed;
    row(t[3],version);
    if(version==="v1"||version==="v6"){
      // 用固定寬度的十六進位欄位重排時間，保留時鐘序號及節點。
      const time=version==="v1"
        ?hex.slice(13,16)+hex.slice(8,12)+hex.slice(0,8)
        :hex.slice(0,12)+hex.slice(13,16);
      const ticks=BigInt("0x"+time);
      const ms=Number(ticks/10000n-12219292800000n);
      const fraction=String(ticks%10000n).padStart(4,"0");
      row("UTC",new Date(ms).toISOString().slice(0,-1)+fraction+"Z");
      row(t[21],String(ms));
      row("100 ns",String(ticks));
      const target=version==="v1"?"v6":"v1";
      const head=target==="v6"
        ?time.slice(0,12)+"6"+time.slice(12)
        :time.slice(7)+time.slice(3,7)+"1"+time.slice(0,3);
      row("→ "+target,format(head+hex.slice(16),"standard"),true);
    }else if(version==="v7"){
      const ms=parseInt(hex.slice(0,12),16);
      row("UTC",new Date(ms).toISOString());row(t[21],String(ms));
    }
    formats.forEach((style,i)=>row(t[9+i],format(hex,style)));
    row("GUID-LE","guid-le:"+guid(hex),true);
    row("Base64URL",base64url(hex),true);
    row("{GUID}",format(hex,"braced"),true);
    row(decimalLabel,format(hex,"decimal"),true);
  }
  function show(){display(batch,$("format").value)}
  function display(values,style,lines){
    reset();
    const ids=values.map(hex=>format(hex,style));
    ids.forEach((id,i)=>row(lines?lines[i].join(", "):String(i+1),id,true));
    $("copyAll").disabled=!ids.length;
    $("copyAll").onclick=()=>copy(ids.join("\n"));
    if(ids.length)status(t[4]+" · "+ids.length+(lines?" · "+filters[5]:""));
    else if(lines)status(filters[6]);
    rows.scrollTop=0;
  }
  const source=$("source");
  function convert(){
    reset();
    const lines=source.value.replace(/\n$/,"").split("\n");
    if(!source.value||lines.length>100||new TextEncoder().encode(source.value).length>8192)
      return status(ui[3],true);
    const values=[];
    let start=0;
    for(const line of lines){
      const parsed=parse(line.trim());
      if(!parsed){
        source.focus();
        source.setSelectionRange(start,start+line.length);
        return status(ui[4].replace("{n}",values.length+1),true);
      }
      values.push(parsed.hex);
      start+=line.length+1;
    }
    const mode=$("filter").value;
    if(mode==="all")return display(values,$("target").value);
    const groups=new Map();
    values.forEach((hex,i)=>{
      if(!groups.has(hex))groups.set(hex,[]);
      groups.get(hex).push(i+1);
    });
    const selected=[...groups].filter(([,lines])=>mode==="unique"||
      (mode==="duplicates"?lines.length>1:lines.length===1));
    display(selected.map(([hex])=>hex),$("target").value,selected.map(([,lines])=>lines));
  }
  $("converter").onsubmit=e=>{e.preventDefault();convert()};
  $("filter").onchange=$("target").onchange=()=>{if(source.value)convert()};
  source.oninput=reset;
  $("convert").onclick=()=>mode(false,true);
  function mode(check,convertMode=false){
    reset();
    $("generate").setAttribute("aria-pressed",String(!check&&!convertMode));
    $("inspect").setAttribute("aria-pressed",String(check));
    $("convert").setAttribute("aria-pressed",String(convertMode));
    $("converter").hidden=!convertMode;
    $("generator").hidden=check||convertMode;
    $("copyAll").hidden=check;
    $("single").hidden=!check;rows.classList.toggle("details",check);
    if(check)input.focus();else if(convertMode){source.focus();if(source.value)convert()}else show();
  }
  function generate(){
    if(!$("batch").reportValidity())return;
    const count=Number($("count").value), timed=$("version").value==="v7";
    const bytes=new Uint8Array(count*16);
    batch=[];
    try{crypto.getRandomValues(bytes);}catch{reset();status(t[20],true);return;}
    const ms=Date.now();
    for(let i=0;i<count;i++){
      const id=bytes.subarray(i*16,i*16+16);
      if(timed)for(let j=0;j<6;j++)id[j]=Math.floor(ms/256**(5-j))&255;
      id[6]=(id[6]&15)|(timed?0x70:0x40);
      id[8]=(id[8]&63)|128;
      batch.push(Array.from(id,n=>n.toString(16).padStart(2,"0")).join(""));
    }
    if(timed)batch.sort();
    show();
  }
  $("generate").onclick=()=>mode(false);
  $("inspect").onclick=()=>mode(true);
  $("batch").onsubmit=e=>{e.preventDefault();generate();};
  $("single").onsubmit=e=>{e.preventDefault();inspect();};
  $("version").onchange=()=>{$("hint").textContent=t[$("version").value==="v7"?18:17];batch=[];reset();};
  $("count").oninput=()=>{batch=[];reset();};
  $("format").onchange=show;
  input.oninput=reset;
  $("version").onchange();
  generate();
})();
