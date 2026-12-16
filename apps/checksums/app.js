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
  const hex=n=>(n>>>0).toString(16).padStart(8,"0");
  const table=Uint32Array.from({length:256},(_,i)=>{
    for(let j=0;j<8;j++)i=(i>>>1)^((i&1)?0xedb88320:0);
    return i;
  });
  function crc32(bytes){
    let n=-1;
    for(const b of bytes)n=table[(n^b)&255]^(n>>>8);
    return hex(~n);
  }
  // 部分自訂網址的 WebView 不提供 SubtleCrypto。
  function sha256(bytes){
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
    const data=new Uint8Array(Math.ceil((bytes.length+9)/64)*64),view=new DataView(data.buffer);
    data.set(bytes);data[bytes.length]=128;
    view.setUint32(data.length-4,bytes.length*8);
    const w=new Uint32Array(64),r=(x,n)=>(x>>>n)|(x<<(32-n));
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
    return Array.from(state,hex).join("");
  }
  async function digest(bytes){
    try{
      const hash=await crypto.subtle.digest("SHA-256",bytes);
      return Array.from(new Uint8Array(hash),b=>b.toString(16).padStart(2,"0")).join("");
    }catch{return sha256(bytes);}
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
  let version=0;
  const buttons={sha256:$("copySha"),crc32:$("copyCrc")};
  function status(text,state=""){
    $("status").textContent=text;
    $("status").dataset.state=state;
  }
  function reset(){
    version++;status("");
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
  $("form").oninput=reset;
  $("format").onchange=reset;
  $("clear").onclick=()=>{$("form").reset();reset();$("source").focus();};
  $("form").onsubmit=async event=>{
    event.preventDefault();reset();
    const seq=version,expected=$("expected").value.trim().toLowerCase();
    if(expected&&!/^(?:[a-f0-9]{8}|[a-f0-9]{64})$/.test(expected))return status(t[11],"bad");
    try{
      const bytes=decode($("source").value,$("format").value);
      const sha=await digest(bytes);
      if(seq!==version)return;
      const crc=crc32(bytes);
      $("sha256").textContent=sha;$("crc32").textContent=crc;
      for(const button of Object.values(buttons))button.disabled=false;
      const match=expected===sha||expected===crc;
      status(bytes.length+" "+t[7]+(expected?" · "+t[match?8:9]:""),expected?(match?"ok":"bad"):"");
    }catch(e){if(seq===version)status(e.message,"bad");}
  };
  $("source").onkeydown=e=>{
    if(e.key==="Enter"&&(e.ctrlKey||e.metaKey)){e.preventDefault();$("form").requestSubmit();}
  };
})();
