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
const formats=["utf8","base64","base64url","base32","base32hex","hex","url","form","json-string","codepoints","unicode-escape","binary","octal","json-bytes","hex-array","hex-escape"];
const lookup=JSON.parse(invoke(["--find-tools","解碼 Base64","--limit","1","--json"])).matches[0];
assert.equal(lookup.tool.name,"data_codec");
for(const field of ["from","to"])assert.deepEqual(lookup.tool.parameters.properties[field].enum,formats);
const raw=Buffer.from(Array.from({length:256},(_,i)=>i));
for(const format of formats.filter(f=>!["utf8","json-string","codepoints","unicode-escape"].includes(f))) {
  const encoded=invoke(["--codec","raw",format],raw);
  assert.deepEqual(invoke(["--codec",format,"raw"],encoded),raw);
}
assert.equal(pkg.revision,5);
for(const [format,expected] of [["base32","MZXW6YTBOI======"],["base32hex","CPNMUOJ1E8======"]]){
  assert.equal(invoke(["--codec","utf8",format],"foobar").toString(),expected);
  assert.equal(invoke(["--codec",format,"utf8"],expected.toLowerCase()).toString(),"foobar");
}
const invalid=[
  ["codepoints","U+D800"],["codepoints","U+110000"],["codepoints","U+123"],["codepoints","U+0041U+0042"],
  ["unicode-escape","\\uD800"],["unicode-escape","\\uDC00"],["unicode-escape","\\uD800\\u0041"],
  ["unicode-escape","\\u123"],["unicode-escape","\\u00GG"],
["base32","MZ======"],["base32","MY"],["base32","MY====A="],["base32","M0======"],["base32hex","W0======"],["base32hex","CP======"],["form","%4Z"],["json-string","123"],["json-string","{}"],["json-string",'"\\ud800"'],["json-string",'"a" "b"'],["base64","Zh=="],["base64url","AB+"],["url","%2"],["hex","你好"],["hex","ff"]];
for(const [format,input] of [...invalid,["utf8","a".repeat(1048577)]]) {
  const run=spawnSync(binary,["--codec",format,"utf8"],{input});
  assert.notEqual(run.status,0);
  assert.equal(run.stdout.length,0);
}
const text="中文 + /? &~*=\"\\\t 🧩\n日本語 한국어";
const expected=Object.fromEntries(formats.map(format=>[format,invoke(["--codec","utf8",format],text).toString()]));
assert.equal(expected.form,new URLSearchParams({x:text}).toString().slice(2));
assert.equal(expected["json-string"],JSON.stringify(text));
async function check(engine) {
  const browser=await engine.launch();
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
      if(locale==="zh-TW"){
        for(const from of formats)for(const to of formats){
          await page.selectOption("#from",from);
          await page.selectOption("#to",to);
          await page.fill("#source",expected[from]);
          await page.click("#convert");
          assert.equal(await page.inputValue("#result"),expected[to],from+" → "+to);
        }
        await page.selectOption("#to","utf8");
        await page.selectOption("#from","hex");
        await page.fill("#source","EFBBBF410D0A");
        await page.click("#convert");
        await page.click("#swap");
        assert.equal(await page.inputValue("#result"),"EFBBBF410D0A");
        await page.selectOption("#to","utf8");
        for(const [format,input] of invalid){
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
    console.log(engine.name(),"四語版面、256 組轉換、交換、快捷鍵與格式錯誤通過");
  } finally { await browser.close(); }
}
(async()=>{ for(const engine of [chromium,webkit])await check(engine); })().catch(error=>{console.error(error);process.exitCode=1;});
