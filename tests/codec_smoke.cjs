"use strict";
const assert = require("node:assert/strict");
const {spawnSync} = require("node:child_process");
const {chromium,webkit} = require("playwright");
const binary = process.argv[2] || "target/debug/agenticos";
function invoke(args,input) {
  const run=spawnSync(binary,args,{input,maxBuffer:16*1024*1024});
  assert.equal(run.status,0,run.stderr.toString());
  return run.stdout;
}
const apps=JSON.parse(invoke(["--bundled-apps-json"]));
const pkg=JSON.parse(apps.find(app=>app.id==="development.codec").package);
assert.equal(pkg.category,"development");
const dumpOnly=process.env.CODEC_TEST_DUMP==="1";
const xmlOnly=process.env.CODEC_TEST_XML==="1";
const formats=["utf8","base64","base64url","base32","base32hex","base58","ascii85","base85","z85","hex","url","form","json-string","xml-text","codepoints","unicode-escape","binary","octal","json-bytes","hex-array","hex-escape","utf8-lf","utf8-crlf","utf8-cr","hexdump","quoted-printable","utf16le-hex","utf16be-hex"];
const lookup=JSON.parse(invoke(["--find-tools","解碼 Base64","--limit","1","--json"])).matches[0];
assert.equal(lookup.tool.name,"data_codec");
for(const field of ["from","to"])assert.deepEqual(lookup.tool.parameters.properties[field].enum,[...formats,"mime-subject"]);
const raw=Buffer.from(Array.from({length:256},(_,i)=>i));
if(!xmlOnly && !dumpOnly) for(const format of formats.filter(f=>!f.startsWith("utf8-")&&!f.startsWith("utf16")&&!["utf8","json-string","xml-text","codepoints","unicode-escape"].includes(f))) {
  const encoded=invoke(["--codec","raw",format],raw);
  assert.deepEqual(invoke(["--codec",format,"raw"],encoded),raw);
}
assert.equal(pkg.revision,13);
const eol={"utf8-lf":"\n","utf8-crlf":"\r\n","utf8-cr":"\r"};
const mixed="\uFEFF甲\r\n\r🧩\nB\r";
for(const [format,sep] of Object.entries(eol)){
  for(const sample of [mixed,"","x","\n\r\n","\r\r\nZ"]){
    const normalized=sample.replace(/\r\n|[\r\n]/g,sep);
    assert.equal(invoke(["--codec","raw",format],sample).toString(),normalized);
    assert.equal(invoke(["--codec",format,"raw"],sample).toString(),normalized);
    const result=JSON.parse(invoke(["--local-tool","data_codec"],JSON.stringify({from:"utf8",to:format,text:sample})));
    assert.equal(result.text,normalized);
  }
  assert.notEqual(spawnSync(binary,["--codec","raw",format],{input:Buffer.from([255])}).status,0);
}
if(!xmlOnly && !dumpOnly) for(const [format,expected] of [["base32","MZXW6YTBOI======"],["base32hex","CPNMUOJ1E8======"]]){
  assert.equal(invoke(["--codec","utf8",format],"foobar").toString(),expected);
  assert.equal(invoke(["--codec",format,"utf8"],expected.toLowerCase()).toString(),"foobar");
}
const invalid=[
  ["utf16le-hex","41"],["utf16be-hex","D800"],["utf16le-hex","00DC"],
  ["utf16be-hex","D8000041"],["utf16le-hex","FFFF0"],["utf16be-hex","00GG"],
  ...["&nbsp;","<tag/>","&amp","&#0;","&#xD800;","&#x110000;","&#xFFFE;","&#x+41;","&#-1;","&#; ","]]>"].map(input=>["xml-text",input]),
  ["codepoints","U+D800"],["codepoints","U+110000"],["codepoints","U+123"],["codepoints","U+0041U+0042"],
  ["unicode-escape","\\uD800"],["unicode-escape","\\uDC00"],["unicode-escape","\\uD800\\u0041"],
  ["unicode-escape","\\u123"],["unicode-escape","\\u00GG"],
["base32","MZ======"],["base32","MY"],["base32","MY====A="],["base32","M0======"],["base32hex","W0======"],["base32hex","CP======"],["form","%4Z"],["json-string","123"],["json-string","{}"],["json-string",'"\\ud800"'],["json-string",'"a" "b"'],["base64","Zh=="],["base64url","AB+"],["url","%2"],["hex","你好"],["hex","ff"]];
for(const [format,input] of [...invalid,["utf8","a".repeat(1048577)]]) {
  const run=spawnSync(binary,["--codec",format,"utf8"],{input});
  assert.notEqual(run.status,0);
  assert.equal(run.stdout.length,0);
}
const original="中文 + /? &~*=\"\\\t 🧩\n日本語 한국어";
// 讓 LF 與 CRLF 版本的位元組長度皆為 4 的倍數，以便測試嚴格的 Z85。
const lines=original+"\nA\nB\nC";
const text=lines+".".repeat((4-Buffer.byteLength(lines)%4)%4);
const expected=Object.fromEntries(formats.map(format=>[format,invoke(["--codec","utf8",format],text).toString()]));
assert.equal(expected.form,new URLSearchParams({x:text}).toString().slice(2));
assert.equal(expected["json-string"],JSON.stringify(text));
async function check(engine) {
  const browser=await engine.launch(engine===webkit && process.env.WEBKIT_PATH ? {executablePath:process.env.WEBKIT_PATH} : {});
  try {
    for(const [locale,width] of [["zh-TW",820],["en",360],["ko",620],["ja",360]]) {
      const page=await browser.newPage({locale,viewport:{width,height:620}});
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const script=route.request().url()==="https://codec.test/app.js";
        return route.fulfill({body:script?pkg.view.script:pkg.view.html,contentType:script?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
      });
      await page.goto("https://codec.test/");
      assert.equal(await page.title(),pkg.name[locale]);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      for(const format of ["utf16le-hex","utf16be-hex"]){
        const sample="\uFEFF中文🧩日本語한국어";
        const bytes=Buffer.from(sample,"utf16le");
        if(format==="utf16be-hex") bytes.swap16();
        await page.selectOption("#from","utf8");
        await page.selectOption("#to",format);
        await page.fill("#source",sample);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),bytes.toString("hex").toUpperCase());
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),sample);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      for(const format of ["base58","ascii85","base85","z85"]){
        await page.selectOption("#from","hex");
        await page.selectOption("#to",format);
        const sample=Buffer.concat([Buffer.alloc(4),raw,Buffer.from(format==="z85"?[255,1,3,0]:[255,1,3])]);
        await page.fill("#source",sample.toString("hex"));
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),invoke(["--codec","raw",format],sample).toString());
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),sample.toString("hex").toUpperCase());
        await page.fill("#source",format==="ascii85"?"!z":format==="z85"?"#####":"~~~~~");
        await page.click("#convert");
        assert.ok(await page.locator("#status.invalid").count());
      }
      if(process.env.CODEC_TEST_85==="1"){
        assert.deepEqual(errors,[]);
        await page.close();
        continue;
      }
      const subject="mime-subject";
      const title="x".repeat(38)+"中文🧩日本語한국어".repeat(7);
      await page.selectOption("#from","utf8");
      await page.selectOption("#to",subject);
      await page.fill("#source",title);
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),invoke(["--codec","utf8",subject],title).toString().replaceAll("\r\n","\n"));
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),title);
      await page.fill("#source","Re: =?utf-8?q?=E4=BD=A0_?=\n =?utf-8?B?5aW9?= !");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"Re: 你 好 !");
      for(const bad of ["=?utf-8?q?=0D?=","=?utf-8?b?QQ?=","=?utf-8?Q?=ff?=","a\nB: x"]){
        await page.fill("#source",bad);
        await page.click("#convert");
        assert.equal(await page.locator("#status.invalid").count(),1);
      }
      const qp="quoted-printable";
      await page.selectOption("#from","hex");
      await page.selectOption("#to",qp);
      await page.fill("#source",raw.toString("hex"));
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),invoke(["--codec","raw",qp],raw).toString().replaceAll("\r\n","\n"));
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),raw.toString("hex").toUpperCase());
      await page.selectOption("#to","utf8");
      await page.fill("#source","=E4=BD=\n=A0=20 \t\nA_B");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"你 \nA_B");
      await page.fill("#source","=A!");
      await page.click("#convert");
      assert.equal(await page.locator("#status.invalid").count(),1);
      assert.deepEqual(errors,[]);
      if(process.env.CODEC_TEST_MAIL==="1"){
        await page.close();
        continue;
      }
      await page.selectOption("#from","utf8");
      await page.selectOption("#to","base64");
      if(!xmlOnly){
        const bytes=Buffer.concat([raw,Buffer.from("|A 🧩")]);
        const dump=invoke(["--codec","raw","hexdump"],bytes).toString();
        await page.selectOption("#from","hex");
        await page.selectOption("#to","hexdump");
        await page.fill("#source",bytes.toString("hex"));
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),dump);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
          document.querySelector("#result").wrap==="off"));
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),bytes.toString("hex").toUpperCase());
        for(const bad of [dump.replace("00000010","00000020"),dump.replace("|.","|a"),dump.slice(0,-9),dump.replace("00 01","00 zz")]){
          await page.fill("#source",bad);
          await page.click("#convert");
          assert.equal(await page.inputValue("#result"),"");
          assert.ok(await page.isDisabled("#copy"));
        }
        await page.selectOption("#from","utf8");
        await page.selectOption("#to","base64");
        assert.ok(await page.evaluate(()=>document.querySelector("#source").wrap==="soft"));
        if(dumpOnly && locale!=="zh-TW"){
          assert.deepEqual(errors,[]);
          await page.close();
          continue;
        }
      }
      await page.fill("#source",text);
      await page.press("#source","Control+Enter");
      assert.equal(await page.inputValue("#result"),expected.base64);
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),text);
      await page.click("#clear");
      assert.ok(await page.isDisabled("#copy"));
      await page.selectOption("#from","json-string");
      await page.selectOption("#to","form");
      await page.fill("#source",'"a +\\n\\ud83e\\udde9"');
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"a+%2B%0A%F0%9F%A7%A9");
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),'"a +\\n🧩"');
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.selectOption("#from","codepoints");
      await page.selectOption("#to","unicode-escape");
      await page.fill("#source","u+4e2d U+1F9E9 U+0065 U+0301");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"\\u4E2D\\uD83E\\uDDE9\\u0065\\u0301");
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),"U+4E2D U+1F9E9 U+0065 U+0301");
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.selectOption("#from","xml-text");
      await page.selectOption("#to","utf8");
      await page.fill("#source","&amp;lt; &lt;b&gt;&#x1F9E9;&#20013;&lt;/b&gt;");
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),"&lt; <b>🧩中</b>");
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),"&amp;lt; &lt;b&gt;🧩中&lt;/b&gt;");
      await page.selectOption("#from","hex");
      await page.fill("#source",Buffer.from(mixed).toString("hex"));
      await page.selectOption("#to","utf8");
      await page.click("#convert");
      assert.match(await page.textContent("#status"),/LF 1 · CRLF 1 · CR 2/);
      for(const [fmt,sep] of Object.entries(eol)){
        await page.selectOption("#from","hex");
        await page.fill("#source",Buffer.from(mixed).toString("hex"));
        await page.selectOption("#to",fmt);
        await page.click("#convert");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),Buffer.from(mixed.replace(/\r\n|[\r\n]/g,sep)).toString("hex").toUpperCase());
      }
      if(process.env.CODEC_TEST_EOL==="1"){
        assert.deepEqual(errors,[]);
        await page.close();
        continue;
      }
      if(locale==="zh-TW"){
        for(const from of formats)for(const to of formats){
          if(dumpOnly && from!=="hexdump" && to!=="hexdump") continue;
          if(xmlOnly && from!=="xml-text" && to!=="xml-text") continue;
          await page.selectOption("#from",from);
          await page.selectOption("#to",to);
          await page.fill("#source",expected[from]);
          await page.click("#convert");
          const wanted=eol[from]?invoke(["--codec",from,to],text).toString():expected[to];
          assert.equal(await page.inputValue("#result"),wanted.replace(/\r\n?/g,"\n"),from+" → "+to);
        }
        await page.selectOption("#to","utf8");
        await page.selectOption("#from","hex");
        await page.fill("#source","EFBBBF410D0A");
        await page.click("#convert");
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),"EFBBBF410D0A");
        await page.selectOption("#to","utf8");
        for(const [format,input] of invalid){
          if(dumpOnly) continue;
          if(xmlOnly && format!=="xml-text") continue;
          await page.selectOption("#from",format);
          await page.fill("#source",input);
          await page.click("#convert");
          assert.equal(await page.inputValue("#result"),"");
          assert.ok(await page.isDisabled("#copy"));
          assert.equal(await page.locator("#status.invalid").count(),1);
        }
        await page.selectOption("#from","utf8");
        await page.selectOption("#to","hex");
        await page.evaluate(()=>{
          const source=document.getElementById("source");
          source.value="x".repeat(524289);
          source.dispatchEvent(new Event("input"));
          document.getElementById("convert").click();
        });
        assert.ok(await page.isDisabled("#swap"));
        assert.ok(await page.isEnabled("#copy"));
        assert.equal(await page.locator("#source").evaluate(el=>el.value.length),524289);
        await page.click("#clear");
        assert.ok(await page.isEnabled("#swap"));
      }
      assert.deepEqual(errors,[]);
      await page.close();
    }
    if(process.env.CODEC_TEST_85==="1")return console.log(engine.name(),"四語 Base58、ASCII85、Base85、Z85、交換和錯誤輸入通過");
    if(process.env.CODEC_TEST_MAIL==="1")return console.log(engine.name(),"四語郵件主旨與本文編解碼、長行、交換、錯誤輸入通過");
    const pairs=xmlOnly||dumpOnly?2*formats.length-1:formats.length**2;
    const scope=dumpOnly?"十六進位傾印":xmlOnly?"XML":"編解碼";
    console.log(engine.name(),process.env.CODEC_TEST_EOL==="1"?"四語換行、位元組及交換通過":`四語${scope}、${pairs} 組轉換、交換和錯誤輸入通過`);
  } finally { await browser.close(); }
}
(async()=>{ for(const engine of [chromium,webkit])await check(engine); })().catch(error=>{console.error(error);process.exitCode=1;});
