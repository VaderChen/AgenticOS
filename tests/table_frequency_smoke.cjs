"use strict";
// 確認原文計數不合併前導零、空格與空值，頁面及 MCP 均在分頁前完成統計。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2];
function run(args,input="",ok=true){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:32<<20});
  assert.equal(r.status===0,ok,r.stderr);
  return r.stdout;
}
const text="店,單號,序\n甲,01,5\n乙,01,2\n甲,1,3\n甲,01,4\n甲,01,1\n乙,,6\n乙,,7\n乙, ,8";
const spec={header:true,partition_by:[1],sort:{column:3,numeric:true},frequency:[2],occurrence:[2],offset:1};
const expected="店,單號,序,frequency_2,occurrence_2\n乙,01,2,1,1\n甲,1,3,1,1\n甲,01,4,3,2\n甲,01,5,3,3\n乙,,6,2,1\n乙,,7,2,2\n乙, ,8,1,1";
const query=q=>["--table","csv","csv","--query",JSON.stringify(q)];
const sales="店,金額\n甲,9007199254740993.25\n乙,0\n甲, \n乙,1\n丙,\n甲,-9007199254740992.25\n乙,0";
const summary={header:true,partition_by:[1],partition_sum:[2],partition_avg:[2],partition_min:[2],partition_max:[2],partition_range:[2],offset:1,limit:4};
const result="店,金額,partition_sum_2,partition_avg_2,partition_min_2,partition_max_2,partition_range_2\n乙,0,1,0.333333,0,1,1\n甲, ,1,0.5,-9007199254740992.25,9007199254740993.25,18014398509481985.5\n乙,1,1,0.333333,0,1,1\n丙,,,,,,";
const orders="店,金額,品項\n甲,1,01\n乙,, \n甲,2,1\n甲,3,01\n甲,6,";
const detail={header:true,partition_by:[1],partition_median:[2],partition_q1:[2],partition_q3:[2],
  partition_iqr:[2],partition_nonblank:[3],partition_distinct:[3],partition_blank:[3],
  partition_duplicates:[3],partition_mode:[3],partition_first_nonblank:[3],partition_last_nonblank:[3],
  lag:[2],offset:1,limit:2};
const expanded="店,金額,品項,partition_median_2,partition_q1_2,partition_q3_2,partition_iqr_2,partition_nonblank_3,partition_distinct_3,partition_blank_3,partition_duplicates_3,partition_mode_3,partition_first_nonblank_3,partition_last_nonblank_3,lag_2\n乙,, ,,,,,0,0,1,0,,,,\n甲,2,1,2.5,1.75,3.75,2,3,2,1,1,01,01,01,1";
function cli(){
  assert.equal(run(query(detail),orders),expanded);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:detail}])],orders),expanded);
  assert.equal(run(query({partition_median:[1],partition_iqr:[1],columns:[2,3],limit:1}),"9007199254740993.25\n9007199254740993.35"),"9007199254740993.3,0.05");
  assert.equal(run(query({sort:{column:1},partition_mode:[1],partition_first_nonblank:[1],partition_last_nonblank:[1],limit:1}),"b\na"),"a,a,a,b");
  run(query({partition_q1:[1]}),"NaN",false);
  run(query({header:true,partition_mode:[1]}),"partition_mode_1\na",false);
  run(query({partition_last_nonblank:[1]}),"x\n".repeat(130)+"甲".repeat(3000),false);

  assert.equal(run(query({partition_range:[1],partition_min:[1],partition_max:[1],lag:[1]}),"-.1\n-0.1"),"-.1,-0.1,-0.1,0,\n-0.1,-0.1,-0.1,0,-.1");
  for(const field of ["partition_min","partition_max","partition_range"]){
    run(query({[field]:[1]}),"x",false);
    run(query({header:true,[field]:[1]}),field+"_1\n1",false);
  }
  assert.equal(run(query(summary),sales),result);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:summary}])],sales),result);
  assert.equal(run(query({partition_avg:[1],partition_sum:[1]}),"-0.000001\n0"),"-0.000001,-0.000001,-0.000001\n0,-0.000001,-0.000001");
  assert.equal(run(query({partition_by:[1],dedup:{columns:[1,2]},frequency:[2],partition_sum:[2],partition_avg:[2],lag:[2]}),"A,1\nA,1\nA,5"),"A,1,1,6,3,\nA,5,1,6,3,1");
  assert.equal(run(query({partition_avg:[2,1],columns:[4,3]}),"2,3\n4,7"),"3,5\n3,5");
  for(const q of [{partition_sum:[]},{partition_avg:[1,1]},{partition_sum:[3]},{partition_avg:[1]}])run(query(q),sales,false);
  run(query({header:true,partition_avg:[1]}),"partition_avg_1\n1",false);
  run(query({partition_sum:[1]}),"9".repeat(10000)+"\n0".repeat(110),false);
  assert.equal(run(query(spec),text),expected);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:spec}])],text),expected);
  assert.equal(run(query({frequency:[1,2],occurrence:[2],lag:[1]}),"a,x\na,y\nb,x"),"a,x,2,2,1,\na,y,2,1,1,a\nb,x,1,2,2,a");
  assert.equal(run(query({dedup:{columns:[1]},frequency:[2],occurrence:[2],columns:[3,4]}),"a,x\na,x\nb,x"),"2,1\n2,2");
  for(const q of [{frequency:[]},{occurrence:[2,2]},{frequency:[4]}])run(query(q),text,false);
  run(query({header:true,frequency:[1]}),"frequency_1\nA",false);
  run(query({frequency:[1]}),"a\n".repeat(16385),false);
  const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
    {id:2,method:"tools/call",params:{name:"table_query",arguments:{text,from:"csv",to:"csv",query:JSON.stringify(spec)}}},
    {id:5,method:"tools/call",params:{name:"table_query",arguments:{text:orders,from:"csv",to:"csv",query:JSON.stringify(detail)}}},
    {id:4,method:"tools/call",params:{name:"table_query",arguments:{text:sales,from:"csv",to:"csv",query:JSON.stringify(summary)}}}];
  const out=run(["--mcp","--allow","table_query"],calls.map(c=>JSON.stringify({jsonrpc:"2.0",...c})).join("\n")+"\n");
  const direct=out.trim().split("\n").map(line=>JSON.parse(line));
  assert.equal(direct.find(r=>r.id===2).result.structuredContent.text,expected);
  assert.equal(direct.find(r=>r.id===4).result.structuredContent.text,result);
  assert.equal(direct.find(r=>r.id===5).result.structuredContent.text,expanded);
  const deferred=[calls[0],calls[1],
    {id:2,method:"tools/call",params:{name:"agenticos.search",arguments:{query:"表格 出現次數",offset:0}}},
    {id:3,method:"tools/call",params:{name:"agenticos.call",arguments:calls[2].params}},
    {id:5,method:"tools/call",params:{name:"agenticos.call",arguments:calls[3].params}},
    {id:4,method:"tools/call",params:{name:"agenticos.call",arguments:calls[4].params}}];
  const responses=run(["--mcp","--defer-tools","--allow","table_query,text_frequency"],
    deferred.map(c=>JSON.stringify({jsonrpc:"2.0",...c})).join("\n")+"\n").trim().split("\n").map(line=>JSON.parse(line));
  assert.equal(responses.find(r=>r.id===2).result.structuredContent.tools[0].name,"table_query");
  assert.equal(responses.find(r=>r.id===3).result.structuredContent.text,expected);
  assert.equal(responses.find(r=>r.id===4).result.structuredContent.text,result);
  assert.equal(responses.find(r=>r.id===5).result.structuredContent.text,expanded);
  console.log("CLI、轉換管線、直接與按需 MCP 同值與分區統計通過");
}
async function gui(){
  const {chromium,webkit}=require("playwright");
  const app=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.table").package);
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.GAMES_WEBKIT_BIN?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
        const page=await browser.newPage({locale,viewport:{width,height:580}});
        page.setDefaultTimeout(5000);
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.goto("https://table.test/");
        await page.selectOption("#from","csv");
        await page.selectOption("#to","csv");
        await page.selectOption("#action","query");
        await page.fill("#source",text);
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(spec));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),expected);
        for(const field of ["frequency","occurrence"]){
          assert.equal(await page.inputValue("#"+field),"2");
          assert.ok(await page.locator("#"+field).evaluate(el=>el.parentNode.textContent.trim().length>1));
        }
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expected);
        await page.fill("#source",sales);
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(summary));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),result);
        for(const id of ["partition_sum","partition_avg","partition_min","partition_max","partition_range"]){
          assert.equal(await page.inputValue("#"+id),"2");
          assert.ok(await page.locator("#"+id).evaluate(el=>el.parentNode.textContent.trim().length>1));
        }
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),result);
        await page.fill("#source",orders);
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(detail));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),expanded);
        assert(await page.locator("#detailStats").evaluate(el=>el.open));
        assert.equal(await page.locator("#detailStats label").count(),16);
        for(const field of Object.keys(detail).filter(k=>k.startsWith("partition_"))){
          assert.equal(await page.inputValue("#"+field),String(detail[field][0]));
          assert.ok(await page.locator("#"+field).evaluate(el=>el.parentNode.textContent.trim().length>1));
        }
        await page.click("#detailStats summary");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),expanded);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語桌面表格查詢通過");
    }finally{await browser.close();}
  }
}
if(process.argv[3]!=="gui")cli();
if(process.argv[3]!=="cli")gui().catch(e=>{console.error(e);process.exitCode=1});
