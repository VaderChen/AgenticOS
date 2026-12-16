"use strict";
// 兩個工具共用相同字母表和大小限制。低位在前，前置零另計。
const base58 = (() => {
  const alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  function convert(input, encode) {
    const [source,target,limit] = encode ? [256,58,5594] : [58,256,4096];
    if (input.length > (encode ? 4096 : 5594)) throw RangeError();
    const digits = new Uint8Array(limit);
    let zeros = 0, size = 0;
    while (input[zeros] === (encode ? 0 : "1")) zeros++;
    if (zeros > limit) throw RangeError();
    for (let i=zeros; i<input.length; i++) {
      let carry = encode ? input[i] : alphabet.indexOf(input[i]);
      if (carry < 0) throw Error();
      for (let j=0; j<size; j++) {
        carry += digits[j]*source;
        digits[j] = carry%target;
        carry = Math.floor(carry/target);
      }
      while (carry) {
        if (zeros+size >= limit) throw RangeError();
        digits[size++] = carry%target;
        carry = Math.floor(carry/target);
      }
    }
    const result = digits.subarray(0,size+zeros).reverse();
    return encode ? Array.from(result,d=>alphabet[d]).join("") : result;
  }
  return {encode: bytes=>convert(bytes,true), decode: text=>convert(text,false)};
})();
