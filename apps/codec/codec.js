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
  const xmlLabel=({zh:"XML 文字",ja:"XML テキスト",ko:"XML 텍스트"})[lang] || "XML text";
  const xmlEntities={"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&apos;","\t":"&#9;","\n":"&#10;","\r":"&#13;"};
  const xmlNames=new Map(Object.entries(xmlEntities).map(([ch,ref])=>[ref,ch]));
  function xmlText(text,encode){
    const invalid=/[\0-\x08\x0B\x0C\x0E-\x1F\uD800-\uDFFF\uFFFE\uFFFF]/u;
    if(invalid.test(text)) throw Error(t[12]);
    if(encode) return text.replace(/[&<>"'\t\r\n]/g,c=>xmlEntities[c]);
    if(text.includes("<") || text.includes("]]>")) throw Error(t[12]);
    // 一次掃描，避免將 &amp;lt; 再解開一層。
    return text.replace(/&(?:(?:amp|lt|gt|apos|quot|#x[0-9A-Fa-f]+|#[0-9]+);)?/g,ref=>{
      if(ref==="&") throw Error(t[12]);
      if(xmlNames.has(ref)) return xmlNames.get(ref);
      const hex=ref[2]==="x";
      const ch=String.fromCodePoint(parseInt(ref.slice(hex?3:2,-1),hex?16:10));
      if(invalid.test(ch)) throw Error(t[12]);
      return ch;
    });
  }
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
    for (const [value,label] of Object.entries({utf8:"UTF-8",base64:"Base64",base64url:"Base64URL",base32:"Base32",base32hex:"Base32hex",base58:"Base58 (Bitcoin)",ascii85:"ASCII85 (Adobe)",base85:"Base85 (Git)",z85:"Z85 (ZeroMQ)",hex:t[7],url:t[8],form,"json-string":jsonString,"xml-text":xmlLabel,codepoints:points,"unicode-escape":escaped}))
      select.add(new Option(label,value));
  }
  for (const [i,key] of [...byteFormats.keys()].entries())
    for (const select of [from,to]) select.add(new Option(byteLabels[i],key));
  const endings=new Map([["utf8-lf","\n"],["utf8-crlf","\r\n"],["utf8-cr","\r"]]);
  for(const format of endings.keys())
    for(const select of [from,to]) select.add(new Option("UTF-8 · "+format.slice(5).toUpperCase(),format));
  const [dumpLabel,dumpHint]=({
    zh:["十六進位傾印","使用 hexdump -Cv，每列 16 個位元組。請保留位移、ASCII 預覽及末行總長。"],
    ja:["バイナリダンプ","hexdump -Cv 形式でオフセット、ASCII 欄、末尾のバイト数を残してください。"],
    ko:["16진수 덤프","hexdump -Cv 형식의 오프셋, ASCII 미리보기와 마지막 바이트 수를 유지하세요."]
  })[lang] || ["Hex dump","Use hexdump -Cv with offsets, ASCII preview and final byte count."];
  for(const select of [from,to]) select.add(new Option(dumpLabel,"hexdump"));
  const qp="quoted-printable";
  const qpLabel=({zh:"郵件本文",ja:"メール本文",ko:"메일 본문"})[lang] || "Email body";
  for(const select of [from,to]) select.add(new Option("Quoted-Printable · "+qpLabel,qp));
  const utf16=new Map([["utf16le-hex","utf-16le"],["utf16be-hex","utf-16be"]]);
  for(const [format,encoding] of utf16)
    for(const select of [from,to]) select.add(new Option(encoding.toUpperCase()+" · "+t[7],format));
  const subject="mime-subject";
  const subjectLabel=({zh:"郵件主旨",ja:"メール件名",ko:"메일 제목"})[lang]||"Email subject";
  for(const select of [from,to])select.add(new Option("MIME · "+subjectLabel,subject));
  function subjectText(bytes){
    const value=decoder.decode(bytes);
    if(/[\x00-\x08\x0a-\x1f\x7f-\x9f]/.test(value)) throw Error(t[12]);
    return value;
  }
  function encodeSubject(bytes){
    subjectText(bytes);
    const words=[];
    for(let start=0;start<bytes.length;){
      let end=Math.min(start+39,bytes.length);
      while(end<bytes.length && (bytes[end]&192)===128)end--;
      words.push("=?UTF-8?B?"+btoa(String.fromCharCode(...bytes.subarray(start,end)))+"?=");
      start=end;
    }
    return words.join("\r\n ");
  }
  function decodeSubject(text){
    const line=text.replace(/\r?\n(?=[ \t])/g,"");
    if(/[^\t\x20-\x7e]/.test(line))throw Error(t[12]);
    let previous=false, gap="";
    const parts=[];
    for(const [token] of line.matchAll(/[ \t]+|[^ \t]+/g)){
      if(/^[ \t]/.test(token)){gap=token;continue;}
      const encoded=token.startsWith("=?");
      if(!previous || !encoded)parts.push(gap);
      gap="";
      previous=encoded;
      if(!encoded){parts.push(token);continue;}
      const match=/^=\?(utf-8|us-ascii)\?([bq])\?([^?]+)\?=$/i.exec(token);
      if(token.length>75 || !match)throw Error(t[12]);
      const [,charset,kind,data]=match;
      let raw;
      if(kind.toLowerCase()==="b"){
        raw=atob(data);
        if(btoa(raw)!==data)throw Error(t[12]);
      }else{
        if(/=(?![\da-f]{2})/i.test(data))throw Error(t[12]);
        raw=data.replaceAll("_"," ").replace(/=([\da-f]{2})/gi,(_,h)=>String.fromCharCode(parseInt(h,16)));
      }
      if(charset.toLowerCase()==="us-ascii" && /[^\x00-\x7f]/.test(raw))throw Error(t[12]);
      parts.push(subjectText(Uint8Array.from(raw,c=>c.charCodeAt(0))));
    }
    return encoder.encode(parts.join("")+gap);
  }
  function encodeMail(bytes){
    const lines=[];
    let line="";
    for(const b of bytes){
      const token=b>=33&&b<=126&&b!==61?String.fromCharCode(b):"="+hex[b];
      if(line.length+token.length>75){lines.push(line);line="";}
      line+=token;
    }
    lines.push(line);
    return lines.join("=\r\n");
  }
  function decodeMail(bytes){
    // 逐行解碼至同一緩衝區。僅移除傳輸時可能附加的未跳脫空白。
    let size=0;
    for(let pos=0;pos<bytes.length;){
      const lf=bytes.indexOf(10,pos);
      const next=lf<0?bytes.length:lf+1;
      const crlf=lf>pos&&bytes[lf-1]===13;
      let end=lf<0?next:lf-Number(crlf);
      while(end>pos&&(bytes[end-1]===32||bytes[end-1]===9)) end--;
      const soft=lf>=0&&end>pos&&bytes[end-1]===61;
      if(soft) end--;
      while(pos<end){
        const b=bytes[pos++];
        if(b===61){
          if(pos+2>end) throw Error(t[12]);
          const pair=String.fromCharCode(bytes[pos],bytes[pos+1]);
          if(!/^[0-9a-f]{2}$/i.test(pair)) throw Error(t[12]);
          bytes[size++]=parseInt(pair,16);
          pos+=2;
        }else{
          if(b!==9&&(b<32||b>126)) throw Error(t[12]);
          bytes[size++]=b;
        }
      }
      if(!soft&&lf>=0){
        if(crlf) bytes[size++]=13;
        bytes[size++]=10;
      }
      pos=next;
    }
    return bytes.subarray(0,size);
  }
  const dumpOffset=n=>n.toString(16).padStart(8,"0");
  const dumpHex=Array.from({length:256},(_,i)=>i.toString(16).padStart(2,"0"));
  function dumpRow(bytes,offset){
    let line=dumpOffset(offset)+"  ",ascii="";
    for(let i=0;i<bytes.length;i++){
      const b=bytes[i];
      if(i===8) line+=" ";
      line+=dumpHex[b]+" ";
      ascii+=b>=32 && b<=126 ? String.fromCharCode(b) : ".";
    }
    return line.padEnd(60," ")+"|"+ascii+"|";
  }
  function dump(bytes){
    if(!bytes.length) return "";
    const lines=[];
    for(let i=0;i<bytes.length;i+=16) lines.push(dumpRow(bytes.subarray(i,i+16),i));
    lines.push(dumpOffset(bytes.length),"");
    return lines.join("\n");
  }
  function readDump(text){
    if(!text) return new Uint8Array();
    const lines=text.split(/\r?\n/);
    if(lines.at(-1)==="") lines.pop();
    const end=lines.pop();
    if(lines.length>Math.ceil(text.length/64)) throw Error(t[12]);
    const out=new Uint8Array(lines.length*16);
    let size=0;
    for(const line of lines){
      if(size%16 || line.length<63 || line.length>78) throw Error(t[12]);
      const start=size;
      for(let j=0;j<line.length-62;j++){
        const pos=10+3*j+(j>=8?1:0);
        out[size++]=parseInt(line.slice(pos,pos+2),16);
      }
      if(dumpRow(out.subarray(start,size),start)!==line) throw Error(t[12]);
    }
    if(end!==dumpOffset(size)) throw Error(t[12]);
    return out.subarray(0,size);
  }
  const normalize=(text,format)=>text.replace(/\r\n|[\r\n]/g,endings.get(format));
  function counts(text) {
    let lf=0,crlf=0,cr=0;
    for(let i=0;i<text.length;i++){
      if(text[i]==="\n") lf++;
      else if(text[i]==="\r"){
        if(text[i+1]==="\n"){crlf++;i++;}
        else cr++;
      }
    }
    return "LF "+lf+" · CRLF "+crlf+" · CR "+cr;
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
    const showDump=formats.includes("hexdump");
    document.querySelector("main").classList.toggle("dump",showDump);
    source.wrap=from.value==="hexdump"?"off":"soft";
    result.wrap=to.value==="hexdump"?"off":"soft";
    const notes=extra.filter((_,i)=>formats.includes(i?"json-string":"form"));
    if(formats.includes("ascii85")) notes.push("ASCII85 · 00 00 00 00 → z");
    if(formats.includes("base58")) notes.push("Base58 · ≤ 4096 B · 00 00 01 → 112");
    if(formats.includes("z85")) notes.push("Z85 · 4 B ↔ 5 · 86 4F D2 6F → Hello");
    if(formats.includes("base85")) notes.push("Base85 · 00 00 00 00 → 00000");
    if(formats.includes("utf16le-hex")) notes.push("UTF-16LE · A中 → 41002D4E");
    if(formats.includes("utf16be-hex")) notes.push("UTF-16BE · A中 → 00414E2D");
    if(showDump) notes.push(dumpHint);
    if(formats.includes(subject)) notes.push(subjectLabel+" · UTF-8 · =?UTF-8?Q?A_B?= → A B");
    if(formats.includes(qp)) notes.push(qpLabel+" · UTF-8 → Quoted-Printable   A=B → A=3DB");
    if(formats.some(f=>f==="base32" || f==="base32hex"))
      notes.push(({zh:"Base32 和 Base32hex 請保留結尾的 =。",ja:"Base32 と Base32hex の末尾の = は残してください。",ko:"Base32 및 Base32hex 끝의 =를 유지하세요."})[lang] || "Keep trailing = padding for Base32 and Base32hex.");
    if(formats.includes("xml-text")) notes.push(xmlLabel+"  &amp; &lt; &gt; &quot; &apos; &#65; &#x1F9E9;");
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
    if(utf16.has(format)){
      let value;
      try { value=decoder.decode(bytes); } catch { throw Error(t[13]); }
      const lowFirst=format==="utf16le-hex";
      const parts=[];
      for(let start=0;start<value.length;start+=8192){
        let chunk="";
        for(let i=start;i<Math.min(start+8192,value.length);i++){
          const unit=value.charCodeAt(i), low=hex[unit&255], high=hex[unit>>>8];
          chunk+=lowFirst?low+high:high+low;
        }
        parts.push(chunk);
      }
      return parts.join("");
    }
    if(format===subject) return encodeSubject(bytes);
    if(format===qp) return encodeMail(bytes);
    if(format==="hexdump") return dump(bytes);
    const info=byteFormats.get(format);
    if(info){
      const [,open,sep,close,render]=info;
      const digits=hex.map((_,n)=>render(n));
      const chunks=[];
      for(let i=0;i<bytes.length;i+=8192)
        chunks.push(Array.from(bytes.subarray(i,i+8192),b=>digits[b]).join(sep));
      return open+chunks.join(sep)+close;
    }
    if(format==="xml-text") return xmlText(decoder.decode(bytes),true);
    if (endings.has(format) || format==="utf8" || format==="json-string" || format==="codepoints" || format==="unicode-escape") {
      try {
        const value=decoder.decode(bytes);
        if(endings.has(format)) return normalize(value,format);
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
    if(format==="base58") return base58.encode(bytes);
    if(format==="ascii85" || format==="base85" || format==="z85") return base85.encode(bytes,format);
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
    if(format==="base58") return base58.decode(text);
    if(format==="ascii85" || format==="base85" || format==="z85") return base85.decode(text,format,limit);
    if(format===subject) return decodeSubject(text);
    if(format===qp) return decodeMail(bytes);
    if(format==="hexdump") return readDump(text);
    if(format==="utf8") return bytes;
    if(endings.has(format)) return encoder.encode(normalize(text,format));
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
    if(format==="xml-text") return encoder.encode(xmlText(text,false));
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
    if(format==="hex" || utf16.has(format)){
      if(text.length%2 || /[^a-f\d]/i.test(text)) throw Error(t[12]);
      const out=new Uint8Array(text.length/2);
      for(let i=0;i<out.length;i++)out[i]=parseInt(text.slice(i*2,i*2+2),16);
      if(utf16.has(format)){
        const reader=new TextDecoder(utf16.get(format),{fatal:true,ignoreBOM:true});
        return encoder.encode(reader.decode(out));
      }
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
      const report=to.value==="utf8" || endings.has(to.value) ? " · "+counts(output) : "";
      status(size>limit ? (expanded[lang] || expanded.en) : t[11]+report);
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
