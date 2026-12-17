"use strict";
(()=>{
  const $=id=>document.getElementById(id);
  const labels={
    zh:["校驗碼工具","清除","輸入資料","預期校驗碼（選填）","計算","複製","輸入格式","位元組","相符","不符","輸入格式錯誤","校驗碼須為 8 或 64 位十六進位數字","輸入上限為 1 MiB","已複製","請按 Ctrl 或 ⌘ + C 複製","文字換行使用 LF。要保留原始位元組，請用 Hex 或 Base64。"],
    en:["Checksums","Clear","Input","Expected checksum (optional)","Calculate","Copy","Input format","bytes","Match","Mismatch","Invalid input format","Use 8 or 64 hexadecimal digits","Input exceeds 1 MiB","Copied","Press Ctrl or ⌘ + C to copy","Text uses LF line endings. Use Hex or Base64 to preserve the original bytes."],
    ja:["チェックサム","クリア","入力データ","照合する値（任意）","計算","コピー","入力形式","バイト","一致","不一致","入力形式が無効です","16進数で8桁または64桁を入力してください","上限は1 MiBです","コピーしました","Ctrl または ⌘ + C でコピー","テキストの改行は LF です。元のバイト列を保つには Hex または Base64 を使用してください。"],
    ko:["체크섬","지우기","입력 데이터","예상 체크섬 (선택)","계산","복사","입력 형식","바이트","일치","불일치","입력 형식 오류","16진수 8자리 또는 64자리를 입력하세요","입력 한도는 1 MiB입니다","복사됨","Ctrl 또는 ⌘ + C로 복사하세요","텍스트 줄바꿈은 LF입니다. 원본 바이트를 유지하려면 Hex 또는 Base64를 사용하세요."]
  };
  const lang=navigator.language.split("-")[0],t=labels[lang]||labels.en;
  document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
  document.title=t[0];
  ["title","clear","sourceLabel","expectedLabel","run"].forEach((id,i)=>$(id).textContent=t[i]);
  $("format").setAttribute("aria-label",t[6]);
  $("hint").textContent=t[15];
  const [fileTitle,cancel,missing,failed,fileHint,noEntry,ambiguous,invalidList]=({
    zh:["檔案","取消","請選擇檔案","無法讀取檔案","本機分段讀取。單行只比對內容，多行 SHA256SUMS 依檔名核對。","清單中找不到此檔名","清單有同名檔案，請只貼上要核對的一行","清單格式錯誤"],
    en:["File","Cancel","Choose a file","Cannot read file","Read locally in chunks. One line checks content only. Multiple lines match by filename.","Filename not found in manifest","Multiple matches. Paste only the intended line.","Invalid manifest"],
    ja:["ファイル","キャンセル","ファイルを選択してください","読み込めません","端末内で分割して読み込みます。1 行は内容のみ、複数行はファイル名で照合します。","ファイル名が見つかりません","同名の項目があります。対象の 1 行だけを貼り付けてください。","一覧の形式が無効です"],
    ko:["파일","취소","파일을 선택하세요","파일 읽기 실패","기기에서 나누어 읽습니다. 한 줄은 내용만, 여러 줄은 파일 이름으로 확인합니다.","목록에 파일 이름이 없습니다","같은 이름이 여러 개입니다. 원하는 한 줄만 붙여 넣으세요.","잘못된 목록 형식"]
  })[document.documentElement.lang.split("-")[0]];
  $("browse").textContent=({zh:"選擇檔案",en:"Choose file",ja:"ファイルを選択",ko:"파일 선택"})[document.documentElement.lang.split("-")[0]];
  $("fileOption").textContent=fileTitle;
  $("cancel").textContent=cancel;
  $("progress").setAttribute("aria-label",fileTitle);
  const hex=n=>(n>>>0).toString(16).padStart(8,"0");
  const table=Uint32Array.from({length:256},(_,i)=>{
    for(let j=0;j<8;j++)i=(i>>>1)^((i&1)?0xedb88320:0);
    return i;
  });
  function crc32(bytes,n=-1){
    for(const b of bytes)n=table[(n^b)&255]^(n>>>8);
    return n;
  }
  // 部分自訂網址的 WebView 不提供 SubtleCrypto。
  function createSha(){
    const k=new Uint32Array([
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2]);
    const state=new Uint32Array([0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19]);
    const w=new Uint32Array(64),r=(x,n)=>(x>>>n)|(x<<(32-n));
    // 中間區塊必須對齊 64 位元組，僅在最後寫入總長度與填充。
    return (bytes,total)=>{
      let data=bytes;
      if(total!==undefined){
        data=new Uint8Array(Math.ceil((bytes.length+9)/64)*64);
        data.set(bytes);data[bytes.length]=128;
        const tail=new DataView(data.buffer);
        tail.setUint32(data.length-8,Math.floor(total/0x20000000));
        tail.setUint32(data.length-4,total*8);
      }
      const view=new DataView(data.buffer,data.byteOffset,data.length);
      for(let off=0;off<data.length;off+=64){
        for(let i=0;i<16;i++)w[i]=view.getUint32(off+i*4);
        for(let i=16;i<64;i++){
          const x=w[i-15],y=w[i-2];
          w[i]=w[i-16]+(r(x,7)^r(x,18)^(x>>>3))+w[i-7]+(r(y,17)^r(y,19)^(y>>>10));
        }
        let [a,b,c,d,e,f,g,h]=state;
        for(let i=0;i<64;i++){
          const u=h+(r(e,6)^r(e,11)^r(e,25))+((e&f)^(~e&g))+k[i]+w[i];
          const v=(r(a,2)^r(a,13)^r(a,22))+((a&b)^(b&c)^(c&a));
          h=g;g=f;f=e;e=(d+u)|0;d=c;c=b;b=a;a=(u+v)|0;
        }
        state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;
        state[4]+=e;state[5]+=f;state[6]+=g;state[7]+=h;
      }
      if(total!==undefined)return Array.from(state,hex).join("");
    };
  }
  async function readFile(file,seq){
    const block=256*1024,update=createSha();
    let crc=-1;
    $("cancel").hidden=false;
    $("run").disabled=true;
    const bar=$("progress");
    bar.max=file.size||1;bar.value=0;bar.hidden=false;
    for(let start=0;;start+=block){
      const end=Math.min(start+block,file.size);
      const bytes=new Uint8Array(await file.slice(start,end).arrayBuffer());
      if(seq!==version)return;
      if(bytes.length!==end-start)throw Error(failed);
      crc=crc32(bytes,crc);
      if(end===file.size)return {sha:update(bytes,end),crc:hex(~crc),length:end};
      update(bytes);
      bar.value=end;
      status(Math.floor(end/file.size*100)+"%");
    }
  }
  function expectedDigest(){
    const input=$("expected").value;
    if(input.length>1048576)throw Error(t[12]);
    const text=input.trim();
    if(!text||/^(?:[a-f0-9]{8}|[a-f0-9]{64})$/i.test(text))return text.toLowerCase();
    const list=/[\r\n]/.test(text);
    const file=$("format").value==="file" && $("file").files[0];
    if(list&&!file)throw Error($("format").value==="file"?missing:t[11]);
    let match;
    for(const line of (list?input:text).split(/\r?\n/)){
      if(!line.trim())continue;
      const gnu=/^([a-f0-9]{64}) [ *](.+)$/i.exec(line);
      const bsd=gnu?null:/^SHA-?256 \((.+)\) = ([a-f0-9]{64})$/i.exec(line);
      if(!gnu&&!bsd)throw Error(list?invalidList:t[11]);
      const path=gnu?gnu[2]:bsd[1];
      if(list&&path.slice(path.lastIndexOf("/")+1)!==file.name)continue;
      if(match)throw Error(ambiguous);
      match=(gnu?gnu[1]:bsd[2]).toLowerCase();
    }
    if(!match)throw Error(noEntry);
    return match;
  }
  async function digest(bytes){
    try{
      const hash=await crypto.subtle.digest("SHA-256",bytes);
      return Array.from(new Uint8Array(hash),b=>b.toString(16).padStart(2,"0")).join("");
    }catch{return createSha()(bytes,bytes.length);}
  }
  function decode(text,format){
    const raw=new TextEncoder().encode(text);
    if(raw.length>1048576)throw Error(t[12]);
    if(format==="utf8")return raw;
    if(format==="base58"){
      try{return base58.decode(text);}catch{throw Error(t[10]);}
    }
    if(format==="ascii85" || format==="base85" || format==="z85"){
      try{return base85.decode(text,format,1048576);}catch{throw Error(t[10]);}
    }
    let s=text.replace(/[ \t\r\n]/g,"");
    if(format==="base32" || format==="base32hex"){
      try{return base32.decode(s,format);}catch{throw Error(t[10]);}
    }
    if(format==="hex"){
      if(s.length%2||/[^a-fA-F0-9]/.test(s))throw Error(t[10]);
      const data=new Uint8Array(s.length/2);
      for(let i=0;i<data.length;i++)data[i]=parseInt(s.slice(i*2,i*2+2),16);
      return data;
    }
    if(format==="base64url"){
      if(/[^a-zA-Z0-9_-]/.test(s))throw Error(t[10]);
      s=s.replace(/-/g,"+").replace(/_/g,"/").padEnd(Math.ceil(s.length/4)*4,"=");
    }
    let binary;
    try{binary=atob(s);}catch{throw Error(t[10]);}
    if(btoa(binary)!==s)throw Error(t[10]);
    return Uint8Array.from(binary,c=>c.charCodeAt(0));
  }
  let version=0,computed;
  const buttons={sha256:$("copySha"),crc32:$("copyCrc")};
  function status(text,state=""){
    $("status").textContent=text;
    $("status").dataset.state=state;
  }
  function idle(){
    $("cancel").hidden=$("progress").hidden=true;
    $("run").disabled=false;
  }
  function reset(){
    idle();
    computed=null;version++;status("");
    for(const [id,button] of Object.entries(buttons)){
      button.disabled=true;$(id).textContent="—";
    }
  }
  for(const [id,button] of Object.entries(buttons)){
    button.textContent=t[5];
    button.setAttribute("aria-label",t[5]+" "+id.toUpperCase());
    button.onclick=async()=>{
      const text=$(id).textContent,seq=version;
      try{
        const host=window.webkit?.messageHandlers?.documentEditor;
        if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error();}
        else await navigator.clipboard.writeText(text);
        if(seq===version)status(t[13]);
      }catch{
        if(seq!==version)return;
        const sel=getSelection(),range=document.createRange();
        range.selectNodeContents($(id));sel.removeAllRanges();sel.addRange(range);
        status(t[14]);
      }
    };
  }
  function compare(){
    const {sha,crc,length}=computed;
    let expected;
    try{expected=expectedDigest();}catch(e){return status(e.message,"bad");}
    const match=expected===sha||expected===crc;
    status(length+" "+t[7]+(expected?" · "+t[match?8:9]:""),expected?(match?"ok":"bad"):"");
  }
  $("form").oninput=event=>{
    if(event.target!==$("expected"))return reset();
    // 預期值不影響原始資料。計算中可繼續輸入，完成時採用最新值。
    if(computed)compare();
    else if($("run").disabled===false)status("");
  };
  function mode(){
    reset();
    const file=$("format").value==="file";
    $("source").hidden=file;
    $("pick").hidden=!file;
    $("fileName").textContent=$("file").files[0]?.name||"—";
    $("sourceLabel").htmlFor=file?"file":"source";
    $("sourceLabel").textContent=file?fileTitle:t[2];
    $("hint").textContent=file?fileHint:t[15];
  }
  $("cancel").onclick=reset;
  $("format").onchange=mode;
  $("file").onchange=mode;
  $("clear").onclick=()=>{$("form").reset();mode();$("source").focus();};
  $("form").onsubmit=async event=>{
    event.preventDefault();reset();
    const seq=version;
    try{expectedDigest();}catch(e){return status(e.message,"bad");}
    const format=$("format").value;
    try{
      let sha,crc,length;
      if(format==="file"){
        const file=$("file").files[0];
        if(!file)return status(missing,"bad");
        const result=await readFile(file,seq);
        if(seq!==version)return;
        ({sha,crc,length}=result);
      }else{
        const bytes=decode($("source").value,format);
        sha=await digest(bytes);
        if(seq!==version)return;
        crc=hex(~crc32(bytes));length=bytes.length;
      }
      $("sha256").textContent=sha;$("crc32").textContent=crc;
      for(const button of Object.values(buttons))button.disabled=false;
      computed={sha,crc,length};
      compare();
    }catch(e){if(seq===version)status(format==="file"?failed:e.message,"bad");}
    finally{if(seq===version)idle();}
  };
  $("source").onkeydown=e=>{
    if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)){e.preventDefault();$("form").requestSubmit();}
  };
})();
