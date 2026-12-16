"use strict";
const base85 = (() => {
  const git="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!#$%&()*+-;<=>?@^_`{|}~";
  const zmq="0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:+=^!/*?&<>()[]{}@%$#";
  function table(alphabet){
    const digits=new Int16Array(128).fill(-1);
    for(let i=0;i<85;i++) digits[alphabet.charCodeAt(i)]=i;
    return digits;
  }
  const gitTable=table(git),zmqTable=table(zmq);

  function encode(bytes,format){
    const ascii=format==="ascii85",alphabet=format==="z85"?zmq:git;
    if(format==="z85" && bytes.length%4) throw Error();
    const result=new Uint8Array(bytes.length+Math.ceil(bytes.length/4));
    let cursor=0;
    for(let start=0;start<bytes.length;start+=4){
      const length=Math.min(4,bytes.length-start);
      let word=0;
      for(let j=0;j<4;j++) word=word*256+(bytes[start+j]??0);
      if(ascii && length===4 && word===0){result[cursor++]=122;continue;}
      for(let j=4;j>=0;j--){
        const digit=word%85;
        if(j<=length) result[cursor+j]=ascii?33+digit:alphabet.charCodeAt(digit);
        word=Math.floor(word/85);
      }
      cursor+=length+1;
    }
    return new TextDecoder().decode(result.subarray(0,cursor));
  }

  function decode(text,format,limit){
    const ascii=format==="ascii85",digits=format==="z85"?zmqTable:gitTable;
    if(format==="z85" && text.length%5) throw Error();
    if(ascii){
      const space=ch=>ch===32 || ch===9 || ch===10 || ch===12 || ch===13;
      let start=0,end=text.length;
      while(start<end && space(text.charCodeAt(start))) start++;
      while(start<end && space(text.charCodeAt(end-1))) end--;
      text=text.slice(start,end);
      if(text.startsWith("<~")){
        if(!text.endsWith("~>") || text.length<4) throw Error();
        text=text.slice(2,-2);
      }
    }
    let zeros=0;
    if(ascii) for(let i=0;i<text.length;i++) if(text.charCodeAt(i)===122) zeros++;
    const result=new Uint8Array(Math.min(limit,text.length+zeros*3));
    let word=0,count=0,cursor=0;
    function emit(length){
      if(word>0xffffffff || cursor+length>limit) throw Error();
      for(let j=0;j<length;j++) result[cursor++]=word>>>(24-8*j);
      word=count=0;
    }
    for(let i=0;i<text.length;i++){
      const ch=text.charCodeAt(i);
      if(ascii && (ch===32 || ch===9 || ch===10 || ch===12 || ch===13)) continue;
      if(ascii && ch===122){
        if(count) throw Error();
        emit(4);
        continue;
      }
      const digit=ascii?ch-33:digits[ch];
      if(!(digit>=0 && digit<85)) throw Error();
      word=word*85+digit;
      if(++count===5) emit(4);
    }
    if(count===1) throw Error();
    if(count){
      for(let j=count;j<5;j++) word=word*85+84;
      emit(count-1);
    }
    return result.subarray(0,cursor);
  }
  return {encode,decode};
})();
