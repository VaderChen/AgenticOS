"use strict";
const assert = require("node:assert/strict");
const {spawnSync} = require("node:child_process");
const binary = process.argv[2] || "target/debug/agenticos";
function run(args,input=""){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout.trim();
}
const invoke=(name,args)=>JSON.parse(run(["--local-tool",name],JSON.stringify(args)));
const apps=JSON.parse(run(["--bundled-apps-json"]));
const catalog=JSON.parse(run(["--local-tool","--list"]));
const names=catalog.tools.map(t=>t.name);
assert.equal(new Set(names).size,names.length);
for(const key of ["desktop.local_time","text_stats","timestamp_convert","calculate","json_tools","table_query","current_identity"])assert.ok(names.includes(key),key);
for(const [q,n] of [["油耗換算","calculate"],["電耗換算","calculate"],["角度換算","calculate"],["排版換算","calculate"],["食譜換算","calculate"],["頻寬換算","calculate"],["壓力換算","calculate"],["ISO 週日期","timestamp_convert"],["時間戳轉換","timestamp_convert"],["字數統計","text_stats"],["詞頻","text_frequency"],["word frequency","text_frequency"],["新增記事","invoke_app_action"],["讀取應用程式欄位","read_app_field"],["應用程式動作","describe_app"]])
  assert.equal(JSON.parse(run(["--find-tools",q,"--limit","1","--json"])).matches[0].tool.name,n);
const text="中文 a 🎵\n第二行\n \nend\n";
const stats=invoke("text_stats",{text});
const mixed=invoke("text_stats",{text:"甲\r\n\r乙\n丙\r"});
assert.deepEqual(mixed.line_endings,{lf:1,crlf:1,cr:2});
assert.equal(mixed.lines,4);
assert.equal(mixed.paragraphs,2);
assert.deepEqual(stats,{line_endings:{lf:4,crlf:0,cr:0},words:5,characters:[...text].length,non_space:10,paragraphs:2,lines:4,bytes:Buffer.byteLength(text)});
const rpc=(id,method,params={})=>JSON.stringify({jsonrpc:"2.0",id,method,params});
const call=(id,name,args)=>rpc(id,"tools/call",{name,arguments:args});
const messages=run(["--mcp"],[
  rpc(0,"tools/list"),rpc(1,"initialize",{protocolVersion:"2025-11-25",capabilities:{},clientInfo:{name:"smoke",version:"1"}}),
  rpc(undefined,"notifications/initialized"),rpc(2,"tools/list"),call(3,"text_stats",{text}),
  call(4,"timestamp_convert",{text:"-1",from:"ms"}),call(5,"text_stats",{extra:"x"}),
  call(6,"unknown",{}),"{","a".repeat(262146),rpc("ok","ping"),call(7,"calculate",{expression:"convert(1,GiB,MiB)"}),
  call(15,"estimate_transfer",{a:"1",unit_a:"GB",b:"100",unit_b:"Mbps",percent:"80"}),
  call(14,"convert_all_units",{value:"32",from:"F"}),
  call(8,"timestamp_convert",{text:"2020-W53-5",from:"iso_week"}),
  call(9,"timestamp_convert",{text:"2023-366",from:"ordinal"}),
  call(12,"calculate",{expression:"convert(5,L/100km,km/L)"}),call(13,"calculate",{expression:"convert(5,km/kWh,Wh/km)"}),
  call(11,"calculate",{expression:"convert(pi/2,rad,deg)"}),call(10,"calculate",{expression:"convert(1000,Mbps,MB/s)"})
].join("\n")+"\n").split("\n").map(line=>JSON.parse(line));
assert.equal(messages.length,19);
// 並行工具與協定錯誤可交錯回覆，依識別碼核對每筆請求。
const replies=new Map(messages.filter(r=>r.id!==null).map(r=>[r.id,r]));
assert.equal(replies.size,17);
assert.deepEqual(messages.filter(r=>r.id===null).map(r=>r.error.code).sort(),[-32600,-32700].sort());
assert.equal(replies.get(0).error.code,-32002);
assert.equal(replies.get(1).result.protocolVersion,"2025-11-25");
assert.deepEqual(replies.get(2).result,catalog);
assert.deepEqual(replies.get(3).result.structuredContent,stats);
assert.equal(replies.get(4).result.structuredContent.utc,"1969-12-31T23:59:59.999Z");
assert.equal(replies.get(5).result.isError,true);
assert.ok(replies.get(6).error||replies.get(6).result.isError);
assert.equal(replies.get("ok").id,"ok");
assert.equal(replies.get(7).result.structuredContent.value,1024);
assert.equal(replies.get(8).result.structuredContent.ordinal,"2021-001");
assert.equal(replies.get(9).result.isError,true);
assert.equal(replies.get(10).result.structuredContent.value,125);
assert.equal(replies.get(12).result.structuredContent.value,20);
assert.equal(replies.get(13).result.structuredContent.value,200);
const transfer=JSON.parse(run(["--calculate","--transfer","1","GB","100","Mbps","80"]));
assert.deepEqual(transfer,{bytes:1e9,seconds:100,effective_bps:8e7,rate_bps:1e8,efficiency_percent:80,solved:"duration"});
assert.deepEqual(replies.get(15).result.structuredContent,transfer);
assert.equal(JSON.parse(run(["--calculate","--transfer","1","GiB","16","MiB/s"])).seconds,64);
assert.equal(invoke("estimate_transfer",{a:"1",unit_a:"GB",b:"100",unit_b:"s",percent:"80"}).rate_bps,1e8);
assert.equal(invoke("estimate_transfer",{a:"100",unit_a:"Mbps",b:"100",unit_b:"s",percent:"80"}).bytes,1e9);
const temperatures=JSON.parse(run(["--calculate","--all-units","32","F"]));
assert.deepEqual(temperatures.results,[{unit:"C",value:0},{unit:"F",value:32},{unit:"K",value:273.15}]);
assert.deepEqual(replies.get(14).result.structuredContent,temperatures);
assert.deepEqual(invoke("convert_all_units",{value:"32",from:"F"}),temperatures);
for(const [n,u] of [["-1","km/L"],["1","gib"],["NaN","C"]])
  assert.notEqual(spawnSync(binary,["--calculate","--all-units",n,u]).status,0);
assert.equal(replies.get(11).result.structuredContent.value,90);
assert.equal(run(["--calculate","convert(12,pt,csspx)"]),"16");
assert.equal(run(["--calculate","convert(0.5,turn,deg)"]),"180");
assert.notEqual(spawnSync(binary,["--calculate","convert(1,deg,pt)"]).status,0);
assert.equal(run(["--calculate","convert(1,kWh,MJ)"]),"3.6");
console.log("本機 CLI、MCP 與工具探索通過",names.length);
const desktopApps=["desktop.open_app","desktop.describe_app","desktop.read_app_field","desktop.invoke_app_action"];
for(const key of desktopApps) assert.equal(names.includes(key),names.includes("desktop.list_apps"),key);
(async()=>{
  const policy=["--allow","text_stats,calculate,desktop.find_tools,desktop.list_tools,timestamp_convert","--deny","cli.calculate"];
  const filtered=JSON.parse(run(["--local-tool","--list",...policy]));
  assert.deepEqual(filtered.tools.map(t=>t.name),["text_stats","timestamp_convert","desktop.find_tools","desktop.list_tools"]);
  for(const args of [["--allow",""],["--allow","*"],["--deny","bad_name"],["--page-size","0"],["--page-size","129"]]){
    assert.notEqual(spawnSync(binary,["--mcp",...args],{input:""}).status,0);
  }
  const server=require("node:child_process").spawn(binary,["--mcp",...policy,"--page-size","2"]);
  const lines=require("node:readline").createInterface({input:server.stdout})[Symbol.asyncIterator]();
  const timeout=setTimeout(()=>server.kill(),15000);
  try{
    async function send(line){
      server.stdin.write(line+"\n");
      return JSON.parse((await lines.next()).value);
    }
    await send(rpc(1,"initialize",{protocolVersion:"2025-11-25"}));
    server.stdin.write(rpc(undefined,"notifications/initialized")+"\n");
    const first=(await send(rpc(2,"tools/list"))).result;
    assert.ok(first.nextCursor && first.tools.length===2);
    for(const cursor of [null,1,"",first.nextCursor+"x"]){
      assert.equal((await send(rpc(3,"tools/list",{cursor}))).error.code,-32602);
    }
    const second=(await send(rpc(4,"tools/list",{cursor:first.nextCursor}))).result;
    assert.equal(second.nextCursor,undefined);
    assert.deepEqual(first.tools.concat(second.tools),filtered.tools);
    for(const denied of ["calculate","cli.calculate","json_tools"]){
      assert.equal((await send(call(5,denied,{expression:"1+1"}))).result.isError,true);
    }
    const found=(await send(call(6,"desktop.find_tools",{query:"字數統計"}))).result.structuredContent;
    assert.equal(found.matches[0].mcp_name,"text_stats");
    assert.deepEqual(found.matches[0].tool.parameters,filtered.tools[0].inputSchema);
    assert.deepEqual((await send(call(7,found.matches[0].mcp_name,{text}))).result.structuredContent,stats);
    const listed=(await send(call(8,"desktop.list_tools",{query:"cli:",offset:"0"}))).result.structuredContent;
    assert.deepEqual(listed.mcp_names,["text_stats","timestamp_convert"]);
    console.log("工具清單、分頁、搜尋及實際呼叫套用相同限制");
  }finally{clearTimeout(timeout);server.stdin.end();}
  if(process.argv.includes("--cli-only"))return;
  const {chromium,webkit} = require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.OFFICE_WEBKIT_PATH}:{});
    try{
      const page=await browser.newPage({locale:"zh-TW",viewport:{width:344,height:480}});
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      async function open(id){
        const {view}=JSON.parse(apps.find(a=>a.id===id).package);
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.deepEqual(errors,[]);
        assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
      }
      const values=()=>page.locator("dd").allTextContents();
      await open("office.text-stats");
      await page.fill("#input",text);
      assert.deepEqual((await values()).map(Number),[stats.characters,stats.non_space,stats.words,4,2,stats.bytes]);
      await page.click("#reset");
      assert.deepEqual((await values()).map(Number),Array(6).fill(0));
      const long="🌏".repeat(80);
      const sample="中文 中文 a A\u0085a 🌏🌏\n  甲 乙\n甲 乙\n\n"+long+"甲\n"+long+"乙\n1 2 3 4 5 6 7 8 9";
      await page.fill("#input",sample);
      await page.evaluate(()=>{
        window.webkit={messageHandlers:{documentEditor:{postMessage:async value=>{
          window.copiedText=value;
          return "OK";
        }}}};
      });
      for(const [i,mode] of ["characters","words","lines"].entries()){
        await page.selectOption("select",{index:i+1});
        const result=invoke("text_frequency",{text:sample,mode});
        assert.deepEqual((await values()).map(Number),result.items.map(it=>it.count));
        assert.deepEqual(await page.locator("dt").allTextContents(),result.items.map(it=>it.text+(it.truncated?"…":"")));
        assert.equal(await page.textContent("#summary"),"總數 "+result.total+" · 相異項目 "+result.distinct+(result.distinct>10?" · 前 10 名":""));
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#copy");
        assert.ok((await page.evaluate(()=>window.copiedText)).includes(result.items[0].text+"  "+result.items[0].count));
      }
      await page.click("#reset");
      assert.deepEqual(await values(),[]);
      assert.ok(await page.isDisabled("#copy"));
      await page.selectOption("select",{index:0});
      assert.deepEqual((await values()).map(Number),Array(6).fill(0));
      await open("development.timestamp");
      await page.selectOption("select",{index:2});
      for(const text of ["2024-02-29T08:00:00.123+08:00","1969-12-31T23:59:59.999Z"]){
        await page.fill("#input",text);
        const v=invoke("timestamp_convert",{text,from:"rfc3339"});
        assert.deepEqual(await values(),[v.utc,String(v.seconds),String(v.milliseconds),v.iso_week,v.ordinal]);
      }
      await page.fill("#input","2025-02-29T00:00:00Z");
      assert.deepEqual(await values(),[]);
      for(const [i,from,valid,invalid] of [
        [3,"iso_week",["0001-W01-1","2020-W53-5","2025-W01-2","9999-W52-5"],["2021-W53-1","2020-W01-0","9999-W52-6"]],
        [4,"ordinal",["0001-001","2020-366","2021-001","9999-365"],["2023-366","2024-000","2024-1"]]
      ]){
        await page.selectOption("select",{index:i});
        await page.click("#reset");
        assert.equal((await values()).length,5);
        for(const text of valid){
          await page.fill("#input",text);
          const v=invoke("timestamp_convert",{text,from});
          assert.deepEqual(await values(),[v.utc,String(v.seconds),String(v.milliseconds),v.iso_week,v.ordinal]);
        }
        for(const text of invalid){
          await page.fill("#input",text);
          assert.deepEqual(await values(),[]);
          assert.ok(await page.isDisabled("#copy"));
        }
      }
      await open("utilities.units");
      const selectors=page.locator("select");
      await page.click("#all-units");
      assert(await selectors.nth(2).isDisabled());
      assert(await page.isDisabled('button[title="對調"]'));
      const groups=await selectors.first().locator("option").count();
      assert.equal(groups,17);
      for(let i=0;i<groups-1;i++){
        await selectors.first().selectOption({index:i});
        const from=await selectors.nth(1).inputValue();
        await page.fill("#input","2.5");
        const results=invoke("convert_all_units",{value:"2.5",from}).results;
        assert.deepEqual(await values(),results.map(r=>String(Number(r.value.toPrecision(15)))));
      }
      await selectors.first().selectOption({index:14});
      await page.fill("#input","0");
      assert.deepEqual(await values(),["0","—","0","0"]);
      await page.click("#copy");
      assert.equal(await page.evaluate(()=>window.copiedText),"clip\nkm/L  0\nL/100km  —\nmpgUS  0\nmpgUK  0");
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
      await page.click("#all-units");
      assert(!await selectors.nth(2).isDisabled());
      for(const [i,from,to,n] of [[2,"cup180","mL",2],[2,"tsp5","tbsp15",3],[2,"cupUS","flozUS",1],[0,"km","m",3],[4,"GiB","MiB",1],[8,"Mbps","MB/s",1000],
          [8,"MiB/s","Mbps",8],[9,"GHz","MHz",2.4],[10,"W","kW",1250],
          [11,"kWh","MJ",1],[12,"atm","hPa",1],[0,"pt","csspx",12],[0,"pc","pt",1],
          [13,"grad","deg",100],[13,"turn","arcmin",0.5],[13,"deg","arcsec",-2],[14,"km/L","L/100km",20],
          [15,"Wh/km","kWh/100km",200],[15,"km/kWh","Wh/km",5],[7,"F","C",68]]){
        await selectors.nth(0).selectOption({index:i});
        await selectors.nth(1).selectOption(from);
        await selectors.nth(2).selectOption(to);
        await page.fill("#input",String(n));
        assert.deepEqual(await values(),[String(invoke("calculate",{expression:`convert(${n},${from},${to})`}).value)]);
      }
      await page.click('button[title="對調"]');
      await page.fill("#input","0");
      assert.deepEqual(await values(),["32"]);
      await selectors.nth(0).selectOption({index:14});
      for(const invalid of ["0","-1"]){
        await page.fill("#input",invalid);
        assert.deepEqual(await values(),[]);
        assert.ok(await page.isDisabled("#copy"));
      }
      await page.fill("#input","5");
      await page.click('button[title="對調"]');
      assert.deepEqual(await values(),["20"]);
      await selectors.nth(1).selectOption("mpgUS");
      await page.fill("#input","3.785411784");
      assert.deepEqual(await values(),["1.609344"]);
      assert.deepEqual(errors,[]);
      await selectors.first().selectOption("transfer");
      assert.ok(await page.isHidden("#input"));
      await page.selectOption("#transfer-size-unit","GB");
      await page.fill("#transfer-percent","80");
      assert.deepEqual(await values(),["100 s","10 MB/s","00:01:40"]);
      await page.selectOption("#solve-for","1");
      await page.fill("#transfer-time","50");
      assert.equal(await page.inputValue("#transfer-rate"),"200");
      await page.selectOption("#solve-for","0");
      await page.fill("#transfer-time","100");
      assert.equal(await page.inputValue("#transfer-size"),"2");
      await page.click("#copy");
      assert.match(await page.evaluate(()=>window.copiedText),/2 GB/);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#transfer-percent","101");
      assert.deepEqual(await values(),[]);
      assert.equal(await page.inputValue("#transfer-size"),"");
      assert.ok(await page.isDisabled("#copy"));
      await page.click("#reset");
      assert.equal(await page.inputValue("#transfer-percent"),"100");
      await selectors.first().selectOption({index:0});
      assert.ok(await page.isHidden("#transfer"));
      assert.equal(await page.inputValue("#input"),"3.785411784");
      assert.deepEqual(errors,[]);
      console.log(engine.name(),"三項本機工具、傳輸估算、切換及重設通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
