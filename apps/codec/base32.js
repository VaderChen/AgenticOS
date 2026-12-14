"use strict";
// 編解碼與校驗碼工具共用，直接處理位元組，不經 Unicode 大小寫轉換。
const base32 = (() => {
  const alphabets = {base32:"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567",base32hex:"0123456789ABCDEFGHIJKLMNOPQRSTUV"};
  function encode(bytes, format) {
    const alphabet = alphabets[format];
    const out = new Uint8Array(Math.ceil(bytes.length / 5) * 8);
    let buffer=0, bits=0, index=0;
    for (const byte of bytes) {
      buffer=(buffer<<8)|byte;
      bits+=8;
      while (bits>=5) {
        bits-=5;
        out[index++]=alphabet.charCodeAt((buffer>>>bits)&31);
      }
    }
    if (bits) out[index++]=alphabet.charCodeAt((buffer<<(5-bits))&31);
    out.fill(61,index);
    return new TextDecoder().decode(out);
  }
  function decode(text,format) {
    const alphabet=alphabets[format];
    const end=text.indexOf("=");
    const digits=end<0 ? text.length : end;
    const size=Math.floor(digits*5/8);
    if (text.length!==Math.ceil(size/5)*8 || digits!==Math.ceil(size*8/5) ||
        /[^=]/.test(text.slice(digits))) throw Error();
    const out=new Uint8Array(size);
    let buffer=0, bits=0, index=0;
    for (let i=0;i<digits;i++) {
      const code=text.charCodeAt(i);
      const value=alphabet.indexOf(String.fromCharCode(code>=97 && code<=122 ? code-32 : code));
      if (value<0) throw Error();
      buffer=(buffer<<5)|value;
      bits+=5;
      if (bits>=8) {
        bits-=8;
        out[index++]=buffer>>>bits;
      }
    }
    if (buffer & ((1<<bits)-1)) throw Error();
    return out;
  }
  return {encode,decode};
})();
