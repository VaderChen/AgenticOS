"use strict";
(() => {
  const $ = id => document.getElementById(id);
  const labels = {
    zh:["編解碼工具","清除","交換","轉換","輸入","輸出","複製","十六進位","URL 元件","輸入或貼上資料","僅在本機處理，最多 1 MiB。Ctrl 或 ⌘ 加 Enter 轉換。","已轉換","格式錯誤，請檢查輸入。","資料不是有效的 UTF-8，請改用十六進位。","輸入超過 1 MiB。","已複製","已選取結果，請按 Ctrl 或 ⌘ 加 C。","Base64URL 不使用填補字元。URL 元件中的 + 保留原義。"],
    en:["Data Converter","Clear","Swap","Convert","Input","Output","Copy","Hex","URL component","Type or paste data","Local only, up to 1 MiB. Press Ctrl or ⌘ and Enter to convert.","Converted","Check the input format.","Invalid UTF-8. Try hex instead.","Input exceeds 1 MiB.","Copied","Selection ready. Press Ctrl or ⌘ and C.","Base64URL omits padding. URL components keep + as a literal plus."],
    ja:["データ変換","クリア","入れ替え","変換","入力","出力","コピー","16進数","URL 要素","入力または貼り付け","ローカルで処理します。最大 1 MiB。Ctrl または ⌘ と Enter で変換。","変換しました","入力形式を確認してください。","無効な UTF-8 です。16進数を選択してください。","入力は最大 1 MiB です。","コピーしました","Ctrl または ⌘ と C でコピーします。","Base64URL はパディングなし。URL の + はそのまま扱います。"],
    ko:["데이터 변환","지우기","바꾸기","변환","입력","출력","복사","16진수","URL 구성 요소","입력하거나 붙여넣기","로컬 처리, 최대 1 MiB. Ctrl 또는 ⌘와 Enter로 변환합니다.","변환 완료","입력 형식을 확인하세요.","잘못된 UTF-8입니다. 16진수를 선택하세요.","입력이 1 MiB를 초과합니다.","복사 완료","Ctrl 또는 ⌘와 C로 복사하세요.","Base64URL은 패딩을 생략합니다. URL의 +는 그대로 유지됩니다."]
  };
  const lang = navigator.language.split("-")[0];
  const t = labels[lang] || labels.en;
  document.documentElement.lang = lang === "zh" ? "zh-TW" : labels[lang] ? lang : "en";
  document.title = t[0];
  ["title","clear","swap","convert","input","output","copy"].forEach((id,i)=>$(id).textContent=t[i]);
  const source=$("source"), result=$("result"), from=$("from"), to=$("to");
  const [form,jsonString]=({
    zh:["表單欄位","JSON 字串"],ja:["フォームの値","JSON 文字列"],ko:["폼 필드","JSON 문자열"]
  })[lang] || ["Form field","JSON string"];
  const [points,escaped,pointHint,escapeHint]=({
    zh:["Unicode 碼位","Unicode 跳脫","用空白分隔碼位，例如 U+4E2D U+1F9E9。","連續輸入 UTF-16 跳脫碼，例如 \\uD83E\\uDDE9。"],
    ja:["コードポイント","Unicode エスケープ","空白で区切ります。例 U+4E2D U+1F9E9","UTF-16 の例 \\uD83E\\uDDE9"],
    ko:["유니코드 코드 포인트","유니코드 이스케이프","공백으로 구분합니다. 예 U+4E2D U+1F9E9","UTF-16 예 \\uD83E\\uDDE9"]
  })[lang] || ["Unicode code points","Unicode escapes","Separate values with spaces, e.g. U+4E2D U+1F9E9.","Use consecutive UTF-16 escapes, e.g. \\uD83E\\uDDE9."];
  const byteLabels=({
    zh:["二進位","八進位","JSON 位元組陣列","十六進位陣列","十六進位跳脫"],
    ja:["2進数","8進数","JSON バイト配列","16進数配列","16進エスケープ"],
    ko:["2진수","8진수","JSON 바이트 배열","16진수 배열","16진수 이스케이프"]
  })[lang] || ["Binary","Octal","JSON byte array","Hex array","Hex escapes"];
  const byteFormats=new Map([
    ["binary",["01000001 11111111",""," ","",n=>n.toString(2).padStart(8,"0")]],
    ["octal",["101 377",""," ","",n=>n.toString(8).padStart(3,"0")]],
    ["json-bytes",["[65,255]","[",",","]",String]],
    ["hex-array",["{0x41, 0xFF}","{",", ","}",n=>"0x"+hex[n]]],
    ["hex-escape",["\\x41\\xFF","","","",n=>"\\x"+hex[n]]]
  ]);
  for (const select of [from,to]) {
    for (const [value,label] of Object.entries({utf8:"UTF-8",base64:"Base64",base64url:"Base64URL",base32:"Base32",base32hex:"Base32hex",hex:t[7],url:t[8],form,"json-string":jsonString,codepoints:points,"unicode-escape":escaped}))
      select.add(new Option(label,value));
  }
  for (const [i,key] of [...byteFormats.keys()].entries())
    for (const select of [from,to]) select.add(new Option(byteLabels[i],key));
  to.value="base64";
  source.placeholder=t[9];
  function hint(){
    const extra=({
      zh:["表單欄位中的 + 表示空格。","JSON 字串須包含外層雙引號。"],
      ja:["フォームの + は空白を表します。","JSON 文字列は二重引用符で囲みます。"],
      ko:["폼에서 +는 공백입니다.","JSON 문자열은 큰따옴표로 감쌉니다."]
    })[lang] || ["Form fields use + for spaces.","JSON strings include double quotes."];
    const formats=[from.value,to.value];
    const notes=extra.filter((_,i)=>formats.includes(i?"json-string":"form"));
    if(formats.some(f=>f==="base32" || f==="base32hex"))
      notes.push(({zh:"Base32 和 Base32hex 請保留結尾的 =。",ja:"Base32 と Base32hex の末尾の = は残してください。",ko:"Base32 및 Base32hex 끝의 =를 유지하세요."})[lang] || "Keep trailing = padding for Base32 and Base32hex.");
    if(formats.includes("codepoints")) notes.push(pointHint);
    if(formats.includes("unicode-escape")) notes.push(escapeHint);
    for(const select of [from,to]) {
      const info=byteFormats.get(select.value);
      if(info) notes.push(select.selectedOptions[0].text+"  "+info[0]);
    }
    $("hint").textContent=notes.length ? notes.join(" ") : t[17];
  }
  const encoder=new TextEncoder(), decoder=new TextDecoder("utf-8",{fatal:true,ignoreBOM:true});
  const hex=Array.from({length:256},(_,i)=>i.toString(16).toUpperCase().padStart(2,"0"));
  function encode(bytes,format) {
    const info=byteFormats.get(format);
    if(info){
      const [,open,sep,close,render]=info;
      const digits=hex.map((_,n)=>render(n));
      const chunks=[];
      for(let i=0;i<bytes.length;i+=8192)
        chunks.push(Array.from(bytes.subarray(i,i+8192),b=>digits[b]).join(sep));
      return open+chunks.join(sep)+close;
    }
    if (format==="utf8" || format==="json-string" || format==="codepoints" || format==="unicode-escape") {
      try {
        const value=decoder.decode(bytes);
        if(format==="codepoints" || format==="unicode-escape"){
          const points=format==="codepoints";
          let result="";
          for(let i=0;i<value.length;){
            const n=points?value.codePointAt(i):value.charCodeAt(i);
            result+=(points?(i?" U+":"U+"):"\\u")+n.toString(16).toUpperCase().padStart(4,"0");
            i+=n>65535?2:1;
          }
          return result;
        }
        return format==="utf8" ? value : JSON.stringify(value);
      } catch { throw Error(t[13]); }
    }
    if (format==="base32" || format==="base32hex") return base32.encode(bytes,format);
    let text="";
    if (format==="base64" || format==="base64url") {
      for(let i=0;i<bytes.length;i+=8192) text+=String.fromCharCode(...bytes.subarray(i,i+8192));
      const b64=btoa(text);
      return format==="base64" ? b64 : b64.replaceAll("+","-").replaceAll("/","_").replace(/=+$/,"");
    }
    const safe=format==="form" ? /[a-zA-Z0-9._*-]/ : /[a-zA-Z0-9._~-]/;
    for(const b of bytes) {
      if(format==="hex") text+=hex[b];
      else if(format==="form" && b===32) text+="+";
      else {
        const c=String.fromCharCode(b);
        text+=safe.test(c) ? c : "%"+hex[b];
      }
    }
    return text;
  }
  function decode(text,format,bytes) {
    if(format==="utf8") return bytes;
    if(byteFormats.has(format)){
      // 在原有 UTF-8 緩衝區寫入較短的解碼結果，避免為每個元素分配陣列。
      let pos=0,end=text.length,size=0;
      const space=c=>" \t\r\n".includes(c);
      const skip=()=>{while(pos<end && space(text[pos])) pos++;};
      const fail=()=>{throw Error(t[12]);};
      skip();
      while(end>pos && space(text[end-1])) end--;
      const json=format==="json-bytes", array=json||format==="hex-array";
      const token=({
        binary:/[01]{8}/y,octal:/[0-3][0-7]{2}/y,"json-bytes":/0|[1-9][0-9]{0,2}/y,
        "hex-array":/0[xX]([0-9a-fA-F]{2})/y,"hex-escape":/\\x([0-9a-fA-F]{2})/y
      })[format];
      if(array){
        const [,open,,close]=byteFormats.get(format);
        if(text[pos++]!==open || text[--end]!==close) fail();
        skip();
      }
      const radix=format==="binary"?2:format==="octal"?8:json?10:16;
      while(pos<end){
        token.lastIndex=pos;
        const item=token.exec(text);
        if(!item || token.lastIndex>end) fail();
        const n=parseInt(item[1]??item[0],radix);
        if(n>255) fail();
        bytes[size++]=n;
        pos=token.lastIndex;
        if(format!=="hex-escape") skip();
        if(array && pos<end){
          if(text[pos++]!==",") fail();
          skip();
          if(json && pos===end) fail();
        }
      }
      return bytes.subarray(0,size);
    }
    if(format==="codepoints"){
      let value="";
      for(const [token] of text.matchAll(/[^ \t\r\n]+/g)){
        if(!/^[uU]\+[0-9A-Fa-f]{4,6}$/.test(token)) throw Error(t[12]);
        const n=parseInt(token.slice(2),16);
        if(n>=0xd800 && n<=0xdfff) throw Error(t[12]);
        value+=String.fromCodePoint(n);
      }
      return encoder.encode(value);
    }
    if(format==="unicode-escape"){
      let value="",i=0,end=text.length;
      while(i<end && " \t\r\n".includes(text[i])) i++;
      while(i<end && " \t\r\n".includes(text[end-1])) end--;
      for(;i<end;i+=6){
        const unit=text.slice(i,i+6);
        if(!/^\\u[0-9A-Fa-f]{4}$/.test(unit)) throw Error(t[12]);
        value+=String.fromCharCode(parseInt(unit.slice(2),16));
      }
      if(/[\uD800-\uDFFF]/u.test(value)) throw Error(t[12]);
      return encoder.encode(value);
    }
    if(format==="json-string"){
      const value=JSON.parse(text);
      // TextEncoder 會靜默替換孤立代理碼，必須在編碼前拒絕。
      if(typeof value!=="string" || /[\uD800-\uDFFF]/u.test(value)) throw Error(t[12]);
      return encoder.encode(value);
    }
    if(format==="url" || format==="form") {
      let cursor=0;
      for(let i=0;i<bytes.length;i++) {
        if(format==="form" && bytes[i]===43) { bytes[cursor++]=32; continue; }
        if(bytes[i]!==37) { bytes[cursor++]=bytes[i]; continue; }
        const pair=String.fromCharCode(bytes[++i],bytes[++i]);
        if(!/^[\da-f]{2}$/i.test(pair)) throw Error(t[12]);
        bytes[cursor++]=parseInt(pair,16);
      }
      return bytes.subarray(0,cursor);
    }
    text=text.replace(/[ \t\r\n]/g,"");
    if(format==="base32" || format==="base32hex") return base32.decode(text,format);
    if(format==="hex"){
      if(text.length%2 || /[^a-f\d]/i.test(text)) throw Error(t[12]);
      const out=new Uint8Array(text.length/2);
      for(let i=0;i<out.length;i++)out[i]=parseInt(text.slice(i*2,i*2+2),16);
      return out;
    }
    const raw=atob(format==="base64url"?text.replaceAll("-","+").replaceAll("_","/"):text);
    const out=Uint8Array.from(raw,c=>c.charCodeAt(0));
    if(encode(out,format)!==text) throw Error(t[12]);
    return out;
  }
  // 文字區會把 CRLF 正規化。未編輯時交換與複製應使用完整結果。
  const limit=1024*1024;
  const expanded={
    zh:"結果超過 1 MiB，仍可複製，無法交換。",
    en:"Result exceeds 1 MiB. Copy is available, swap is disabled.",
    ja:"結果が 1 MiB を超えたため、コピーのみ可能です。",
    ko:"결과가 1 MiB를 초과하여 복사만 가능합니다."
  };
  let original="", output=null;
  function status(message,invalid=false) {
    $("status").textContent=message;
    $("status").classList.toggle("invalid",invalid);
  }
  function reset(){
    hint();
    output=null;
    $("swap").disabled=false;
    result.value="";
    $("copy").disabled=true;
    $("size").textContent="";
    const input=encoder.encode(original);
    $("count").textContent=input.length+" B";
    status(t[10]);
    return input;
  }
  function convert(){
    const input=reset();
    if(input.length>limit) return status(t[14],true);
    try {
      output=encode(decode(original,from.value,input),to.value);
      result.value=output;
      const size=encoder.encode(output).length;
      $("size").textContent=size+" B";
      $("swap").disabled=size>limit;
      $("copy").disabled=!output;
      status(size>limit ? (expanded[lang] || expanded.en) : t[11]);
    } catch(e) { status(e.message===t[13]?t[13]:t[12],true); }
  }
  source.oninput=()=>{original=source.value;reset();};
  from.onchange=to.onchange=reset;
  $("convert").onclick=convert;
  $("clear").onclick=()=>{original=source.value="";reset();source.focus();};
  $("swap").onclick=()=>{
    [from.value,to.value]=[to.value,from.value];
    const reverse=output!==null;
    if(reverse) {original=output;source.value=original;}
    if(reverse) convert(); else reset();
  };
  $("copy").onclick=async()=>{
    const text=output;
    try {
      await navigator.clipboard.writeText(text);
      if(output===text)status(t[15]);
    } catch {
      if(output!==text)return;
      result.focus();result.select();
      status(document.execCommand("copy")?t[15]:t[16]);
    }
  };
  document.addEventListener("keydown",event=>{
    if(!event.isComposing && (event.ctrlKey||event.metaKey) && event.key==="Enter"){
      event.preventDefault();convert();
    }
  });
  reset();
})();
