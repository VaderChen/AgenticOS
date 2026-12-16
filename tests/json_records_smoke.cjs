"use strict";
// 以 MCP 各頁的變更為基準，核對 WebView 完整輸出。
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const run=(args,input)=>execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.json").package);
const name="json_compare_records";
function changes({before,after,pointer,key}){
  const rows=[];
  let offset=0;
  do{
    const params={name,arguments:{before,after,pointer,key,offset:String(offset)}};
    const req=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
      {method:"notifications/initialized"},{id:2,method:"tools/call",params}];
    const input=req.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
    const r=JSON.parse(run(["--mcp","--allow",name],input).trim().split("\n").at(-1)).result;
    assert(!r.isError,JSON.stringify(r));
    rows.push(...r.structuredContent.changes);
    offset=r.structuredContent.next_offset;
  }while(offset!==null);
  return rows;
}
const cases=[
  {pointer:"/items",key:'["/key/id","/seq"]',
   before:'{"items":[{"key":{"id":1},"seq":"a","v":4},{"key":{"id":1},"seq":"b","n":9007199254740993,"a/b":[1,2,3],"x":null}]}',
   after:'{"items":[{"key":{"id":1},"seq":"b","n":9007199254740996,"a/b":[4,5],"v":true},{"key":{"id":"1"},"seq":"a"}]}'},
  {pointer:"",key:"/id",before:'[{"id":9007199254740992},{"id":9007199254740993,"v":1}]',after:'[{"id":9007199254740993,"v":2},{"id":9007199254740992}]'},
  {pointer:"",key:"",before:'["1",1,"a"]',after:'["a","1",1]'},
  {pointer:"",key:"/id",before:'[]',after:JSON.stringify([{id:1,value:"大".repeat(60)}])}
];
for(const c of cases)c.expected=changes(c);
assert(cases[0].expected.length>4);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:locale==="zh-TW"?940:365,height:740}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        await page.click("#compare");
        await page.selectOption("#direction","records");
        assert(await page.isVisible("#record-fields"));
        for(const [i,c] of cases.entries()){
          await page.fill("#source",c.before);
          await page.fill("#target",c.after);
          await page.fill("#array-path",c.pointer);
          await page.fill("#record-key",c.key);
          await page.click("#generate");
          const raw=await page.inputValue("#result");
          assert(raw,await page.textContent("#status"));
          assert.deepEqual(JSON.parse(raw),c.expected);
          if(i===1)assert(raw.includes("9007199254740993"));
        }
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        for(const [key,after] of [["/id",'[{"id":1},{"id":1}]'],["/id","[{}]"],["/id",'[{"id":true}]'],['["/x","/x"]',"[]"],["/~2","[]"]]){
          await page.fill("#target",after);
          await page.fill("#record-key",key);
          await page.click("#generate");
          assert(await page.isDisabled("#copy"));
          assert.equal(await page.inputValue("#result"),"");
        }
        await page.selectOption("#direction","diff");
        assert(await page.isHidden("#record-fields"));
        assert.equal(await page.inputValue("#target"),"[]");
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語介面、窄視窗、複合鍵、整數精度、無效鍵及 MCP 多頁結果通過");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
