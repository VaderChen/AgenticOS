"use strict";
(()=>{
const labels={
  zh:"子網計算器|IP 位址 / 前綴長度|檢查位址（選填）|網段|首位址|末位址|位址總數|子網路遮罩|廣播位址|首個主機位址|末個主機位址|主機數|屬於此網段|不屬於此網段|請輸入有效的 IP 和前綴長度|請輸入相同版本的有效 IP|切分子網|上一層",
  en:"Subnet Calculator|IP address / prefix|Check address (optional)|Network|First address|Last address|Addresses|Subnet mask|Broadcast|First host|Last host|Hosts|In this network|Outside this network|Enter a valid IP and prefix length|Enter a valid IP of the same version|Split network|Parent",
  ja:"サブネット計算機|IP アドレス / プレフィックス長|確認するアドレス（任意）|ネットワーク|先頭アドレス|末尾アドレス|アドレス数|サブネットマスク|ブロードキャスト|最初のホスト|最後のホスト|ホスト数|範囲内です|範囲外です|有効な IP とプレフィックス長を入力してください|同じバージョンの IP を入力してください|サブネット分割|上位へ",
  ko:"서브넷 계산기|IP 주소 / 접두사 길이|주소 확인 (선택)|네트워크|첫 주소|마지막 주소|주소 수|서브넷 마스크|브로드캐스트|첫 호스트|마지막 호스트|호스트 수|범위 안에 있음|범위 밖에 있음|올바른 IP 및 접두사 길이를 입력하세요|같은 버전의 IP를 입력하세요|서브넷 분할|상위로"
};
const lang=navigator.language.split("-")[0], t=(labels[lang]||labels.en).split("|");
document.documentElement.lang=labels[lang]?lang:"en";
const $=s=>document.querySelector(s), cidr=$("#cidr"), check=$("#check");
document.title=$("h1").textContent=t[0];
$("#network").textContent=t[1];
$("#compare").textContent=t[2];
function ipv4(s){
  const bytes=s.split(".");
  if(bytes.length!==4||bytes.some(b=>!/^(0|[1-9][0-9]{0,2})$/.test(b)||Number(b)>255))return null;
  return bytes.reduce((n,b)=>(n<<8n)+BigInt(b),0n);
}
function ipv6(s){
  if(s.includes(".")){
    const i=s.lastIndexOf(":")+1, tail=ipv4(s.slice(i));
    if(!i||tail===null)return null;
    s=s.slice(0,i)+(tail>>16n).toString(16)+":"+(tail&65535n).toString(16);
  }
  const parts=s.split("::");
  if(parts.length>2)return null;
  const groups=v=>v?v.split(":"):[];
  const left=groups(parts[0]),right=groups(parts[1]),missing=8-left.length-right.length;
  if(parts.length===2?missing<1:missing!==0)return null;
  const words=[...left,...Array(missing).fill("0"),...right];
  if(words.some(w=>!/^[a-f0-9]{1,4}$/i.test(w)))return null;
  return BigInt("0x"+words.map(w=>w.padStart(4,"0")).join(""));
}
const dotted=v=>[24n,16n,8n,0n].map(k=>(v>>k)&255n).join(".");
function compact(v){
  if((v>>32n)===65535n)return "::ffff:"+dotted(v);
  const words=Array.from({length:8},(_,i)=>((v>>BigInt(112-i*16))&65535n).toString(16));
  let best=1,start=-1,run=0;
  words.forEach((w,i)=>{
    run=w==="0"?run+1:0;
    if(run>best){best=run;start=i-run+1;}
  });
  return start<0?words.join(":"):words.slice(0,start).join(":")+"::"+words.slice(start+best).join(":");
}
function render(){
  const [address,prefix,...extra]=cidr.value.trim().split("/");
  const v4=!address.includes(":"),bits=v4?32:128,parse=v4?ipv4:ipv6,fmt=v4?dotted:compact;
  const ip=parse(address),p=Number(prefix),status=$("output"),list=$("dl"),nav=$("nav");
  const invalid=ip===null||extra.length>0||!/^\d{1,3}$/.test(prefix)||p>bits;
  cidr.setAttribute("aria-invalid",String(invalid));
  check.setAttribute("aria-invalid","false");
  list.replaceChildren();
  nav.replaceChildren();
  $("#results").hidden=invalid;
  if(invalid){status.textContent=t[14];return;}
  const size=1n<<BigInt(bits-p),base=ip&-size,end=base+size-1n;
  const other=parse(check.value.trim());
  status.textContent=!check.value.trim()?"":other===null?t[15]:other>=base&&other<=end?t[12]:t[13];
  check.setAttribute("aria-invalid",String(!!check.value.trim()&&other===null));
  const row=(key,index,value)=>{
    const group=document.createElement("div"),dt=document.createElement("dt"),dd=document.createElement("dd");
    dt.textContent=t[index];
    dd.textContent=String(value);
    dd.id=key;
    group.append(dt,dd);
    list.append(group);
  };
  row("range",3,fmt(base)+"/"+p);
  row("first",4,fmt(base));
  row("last",5,fmt(end));
  row("addresses",6,size);
  if(v4){
    const reserved=p<31?1n:0n;
    row("mask",7,dotted(-size));
    if(reserved)row("broadcast",8,fmt(end));
    row("host_first",9,fmt(base+reserved));
    row("host_last",10,fmt(end-reserved));
    row("hosts",11,size-2n*reserved);
  }
  function link(value,parent){
    const button=document.createElement("button");
    button.textContent=parent?t[17]:value;
    if(!parent)button.className="child";
    button.title=value;
    button.onclick=()=>{cidr.value=value;render();cidr.focus();};
    nav.append(button);
  }
  if(p>0)link(fmt(base&-(size*2n))+"/"+(p-1),true);
  if(p<bits){
    nav.append(t[16]);
    for(const child of [base,base+size/2n])link(fmt(child)+"/"+(p+1),false);
  }
}
cidr.oninput=check.oninput=render;
for(const [id,example] of [["#v4","192.168.1.25/24"],["#v6","2001:db8::1/64"]]){
  $(id).title=example;
  $(id).onclick=()=>{cidr.value=example;check.value="";render();cidr.focus();};
}
render();
})();
