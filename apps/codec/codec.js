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
  for (const select of [from,to]) {
    for (const [value,label] of Object.entries({utf8:"UTF-8",base64:"Base64",base64url:"Base64URL",hex:t[7],url:t[8],form,"json-string":jsonString}))
      select.add(new Option(label,value));
  }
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
    $("hint").textContent=notes.length ? notes.join(" ") : t[17];
  }
  const encoder=new TextEncoder(), decoder=new TextDecoder("utf-8",{fatal:true,ignoreBOM:true});
  const hex=Array.from({length:256},(_,i)=>i.toString(16).toUpperCase().padStart(2,"0"));
  function encode(bytes,format) {
    if (format==="utf8" || format==="json-string") {
      try {
        const value=decoder.decode(bytes);
        return format==="utf8" ? value : JSON.stringify(value);
      } catch { throw Error(t[13]); }
    }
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
