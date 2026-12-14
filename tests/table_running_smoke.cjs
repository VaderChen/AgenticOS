"use strict";
// 用相同的資料比對桌面封裝、命令列、轉換管線及本機 MCP。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,input,ok=true){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:4*1024*1024,timeout:15000});
  if(r.error)throw r.error;
  assert.ok(Number.isInteger(r.status)&&(ok?r.status===0:r.status!==0),r.stderr);
  return r.stdout;
}
const text="店,序,金額,件數\n甲,3,-.2,2\n乙,2,1.05,\n甲,1,9007199254740993.3,1\n甲,1,999,1\n乙,4, ,3";
const query={header:true,sort:{column:2,numeric:true},dedup:{columns:[1,2]},running_sum:[3,4],delta:[3,4],moving_avg:[3,4],window:2,partition_by:[1],offset:1,columns:[1,5,6,7,8,9,10]};
const want="店,running_sum_3,running_sum_4,delta_3,delta_4,moving_avg_3,moving_avg_4\n乙,1.05,,,,1.05,\n甲,9007199254740993.1,3,-9007199254740993.5,1,4503599627370496.55,1.5\n乙,1.05,3,,,1.05,3";
const args=spec=>["--table","csv","csv","--query",JSON.stringify(spec)];
const series="A,1\nB,2\nA, \nA,3\nB,4\nA,6\nA, \nA, \nA, \nB,5";
const averages="A,1,1\nB,2,2\nA, ,1\nA,3,2\nB,4,3\nA,6,4.5\nA, ,4.5\nA, ,6\nA, ,\nB,5,3.666667";
const rolling={moving_avg:[2],partition_by:[1]};
function cli(){
  assert.equal(run(args(rolling),series),averages);
  assert.equal(run(args({moving_avg:[1],window:1}),"-.0000005\n.01\n0"),"-.0000005,-0.000001\n.01,0.01\n0,0");
  for(const spec of [{window:3},{moving_avg:[1,1]},{moving_avg:[2]},...[0,-1,1.5,32769,"2"].map(window=>({moving_avg:[1],window}))])
    run(args(spec),"1",false);
  run(args({moving_avg:[1],header:true}),"moving_avg_1\n2",false);
  run(args({moving_avg:[1]}),"invalid",false);
  assert.equal(run(args(query),text),want);
  assert.equal(run(args({delta:[2],partition_by:[1]}),"A,-.10\nB,1\nA, \nA,.2\nB,1.0"),"A,-.10,\nB,1,\nA, ,\nA,.2,0.3\nB,1.0,0");
  for(const [input,spec] of [["bad",{delta:[1]}],["1",{delta:[1,1]}],["1",{running_sum:[1],delta:[2]}],
    ["delta_1\n1",{header:true,delta:[1]}]])run(args(spec),input,false);
  assert.equal(run(args({running_sum:[2]}),"a,.1\nb,.2\nc,-.30"),"a,.1,0.1\nb,.2,0.3\nc,-.30,0");
  assert.equal(run(args({partition_by:[1,2],running_sum:[3]}),"ab,c,2\na,bc,4\nab,c,6"),"ab,c,2,2\na,bc,4,4\nab,c,6,8");
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query}])],text),want);
  for(const [input,spec] of [["1",{partition_by:[1]}],["1",{running_sum:[1,1]}],["oops",{running_sum:[1]}],
    ["running_sum_1\n1",{header:true,running_sum:[1]}],["1\n".repeat(16385),{running_sum:[1]}],
    ["9".repeat(60000)+"\n"+"1\n".repeat(20),{running_sum:[1]}]])run(args(spec),input,false);
  const messages=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"table_query",
      arguments:{text,from:"csv",to:"csv",query:JSON.stringify(query)}}}];
  const reply=run(["--mcp","--allow","table_query"],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
  assert.equal(JSON.parse(reply.trim().split("\n").at(-1)).result.structuredContent.text,want);
  console.log("CLI、轉換管線、MCP、欄名衝突與容量限制通過");
}
async function gui(){
  const {chromium,webkit}=require("playwright");
  const app=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.table").package);
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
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
        await page.fill("#queryText",JSON.stringify(query));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),want);
        assert.equal(await page.inputValue("#running_sum"),"3, 4");
        assert.equal(await page.inputValue("#partition_by"),"1");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),want);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.equal(await page.inputValue("#delta"),"3, 4");
        assert.equal(await page.inputValue("#moving_avg"),"3, 4");
        assert.equal(await page.inputValue("#windowRows"),"2");
        await page.fill("#moving_avg","");
        await page.fill("#windowRows","");
        await page.fill("#delta","");
        await page.fill("#running_sum","");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#clear");
        assert.equal(await page.inputValue("#partition_by"),"");
        await page.fill("#source",series);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(rolling));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),averages);
        await page.fill("#windowRows","1");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),run(args({...rolling,window:1}),series));
        await page.fill("#windowRows","0");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#clear");
        assert.equal(await page.inputValue("#windowRows"),"");
        assert.equal(await page.inputValue("#moving_avg"),"");
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(engine.name(),locale,width,"累計加總、前筆差額與移動平均通過");
      }
    }finally{await browser.close();}
  }
}
if(process.argv[3]!=="--gui")cli();
if(process.argv[3]!=="--cli")gui().catch(error=>{console.error(error);process.exitCode=1;});
