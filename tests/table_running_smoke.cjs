"use strict";
// 用相同的資料比對桌面封裝、命令列、轉換管線及本機 MCP。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,input,ok=true){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:args.includes("--bundled-apps-json")?32*1024*1024:4*1024*1024,timeout:15000});
  if(r.error)throw r.error;
  assert.ok(Number.isInteger(r.status)&&(ok?r.status===0:r.status!==0),r.stderr);
  return r.stdout;
}
const text="店,序,金額,件數\n甲,3,-.2,2\n乙,2,1.05,\n甲,1,9007199254740993.3,1\n甲,1,999,1\n乙,4, ,3";
const query={header:true,sort:{column:2,numeric:true},dedup:{columns:[1,2]},running_sum:[3,4],delta:[3,4],moving_avg:[3,4],moving_sum:[3,4],window:2,partition_by:[1],offset:1,columns:[1,5,6,7,8,9,10,11,12]};
const want="店,running_sum_3,running_sum_4,delta_3,delta_4,moving_avg_3,moving_avg_4,moving_sum_3,moving_sum_4\n乙,1.05,,,,1.05,,1.05,\n甲,9007199254740993.1,3,-9007199254740993.5,1,4503599627370496.55,1.5,9007199254740993.1,3\n乙,1.05,3,,,1.05,3,1.05,3";
const args=spec=>["--table","csv","csv","--query",JSON.stringify(spec)];
const series="A,1\nB,2\nA, \nA,3\nB,4\nA,6\nA, \nA, \nA, \nB,5";
const averages="A,1,1\nB,2,2\nA, ,1\nA,3,2\nB,4,3\nA,6,4.5\nA, ,4.5\nA, ,6\nA, ,\nB,5,3.666667";
const rolling={moving_avg:[2],partition_by:[1]};
const scores="組,分數\n甲,2\n乙,-0\n甲,10\n甲,10.0\n乙, \n乙,-.1\n甲,9007199254740993\n甲,9007199254740992";
const ranking={header:true,partition_by:[1],rank:[2],dense_rank:[2]};
const both={...ranking,rank_asc:[2],dense_rank_asc:[2]};
const bothResult="組,分數,rank_2,dense_rank_2,rank_asc_2,dense_rank_asc_2\n甲,2,5,4,1,1\n乙,-0,1,1,2,2\n甲,10,3,3,2,2\n甲,10.0,3,3,2,2\n乙, ,,,,\n乙,-.1,2,2,1,1\n甲,9007199254740993,1,1,5,4\n甲,9007199254740992,2,2,4,3";
const ranked="組,分數,rank_2,dense_rank_2\n甲,2,5,4\n乙,-0,1,1\n甲,10,3,3\n甲,10.0,3,3\n乙, ,,\n乙,-.1,2,2\n甲,9007199254740993,1,1\n甲,9007199254740992,2,2";
const totalsOnly={moving_sum:[2],partition_by:[1]};
const totalsText="A,1,1\nB,2,2\nA, ,1\nA,3,4\nB,4,6\nA,6,9\nA, ,9\nA, ,6\nA, ,\nB,5,11";
const spread={header:true,partition_by:[1],moving_range:[2],window:2};
const prices="店,單價\n甲,9007199254740993.001\n乙,\n甲,-.009\n乙,4\n甲,0\n甲, \n甲, ";
const spans="店,單價,moving_range_2\n甲,9007199254740993.001,0\n乙,,\n甲,-.009,9007199254740993.01\n乙,4,0\n甲,0,0.009\n甲, ,0\n甲, ,";
const extremes={partition_by:[1],moving_min:[2],moving_max:[2]};
const extremaText="A,1,1,1\nB,2,2,2\nA, ,1,1\nA,3,1,3\nB,4,2,4\nA,6,3,6\nA, ,3,6\nA, ,6,6\nA, ,,\nB,5,2,5";
const exact="A,9007199254740993\nA,9007199254740992\nA,-.0020\nA,-0.002\nA,7\nA,8";
const exactResult="9007199254740992,9007199254740993\n-0.002,9007199254740992\n-0.002,-0.002\n-0.002,7\n7,8";
const paged={...extremes,columns:[3,4],window:2,offset:1};
const states="店,序,狀態\n甲,5,送達\n甲,1,001\n乙,2,取消\n甲,3,\n乙,4,重開\n甲,6,結案";
const neighbors={header:true,partition_by:[1],sort:{column:2,numeric:true},lag:[3],lead:[3],shift:2,offset:1,limit:4};
const shifted="店,序,狀態,lag_3,lead_3\n乙,2,取消,,\n甲,3,,,結案\n乙,4,重開,,\n甲,5,送達,001,";
const coverage={header:true,partition_by:[1],moving_nonblank:[2],moving_blank:[2],window:2};
const records="組,狀態\n甲,\n乙,0\n甲,正常\n甲, \n乙,異常\n甲,\n甲,0";
const covered="組,狀態,moving_nonblank_2,moving_blank_2\n甲,,0,1\n乙,0,1,0\n甲,正常,1,1\n甲, ,1,1\n乙,異常,2,0\n甲,,0,2\n甲,0,1,1";
const visits="店,會員\n甲,01\n乙,01\n甲,01\n甲,1\n乙, \n甲,1\n甲,\n甲,01\n乙,01\n乙,0\n乙,0";
const repeatSpec={header:true,partition_by:[1],moving_distinct:[2],moving_duplicates:[2],window:3};
const repeatResult="店,會員,moving_distinct_2,moving_duplicates_2\n甲,01,1,0\n乙,01,1,0\n甲,01,1,1\n甲,1,2,1\n乙, ,1,0\n甲,1,2,1\n甲,,1,1\n甲,01,2,0\n乙,01,1,1\n乙,0,2,0\n乙,0,2,1";
function cli(){
  assert.equal(run(args(repeatSpec),visits),repeatResult);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:repeatSpec}])],visits),repeatResult);
  assert.equal(run(args({...repeatSpec,offset:6,limit:1,columns:[3,4]}),visits),"moving_distinct_2,moving_duplicates_2\n1,1");
  assert.equal(run(args({moving_distinct:[1],filter:{column:1,equals:"x"}}),"a"),"");
  assert.equal(run(args({moving_duplicates:[1],window:1}),"a\na"),"a,0\na,0");
  assert.equal(run(args({moving_blank:[1],moving_distinct:[1],moving_duplicates:[1],frequency:[1]}),"a\na"),"a,0,1,0,2\na,0,1,1,2");
  for(const key of ["moving_distinct","moving_duplicates"]){
    run(args({header:true,[key]:[1]}),key+"_1\na",false);
    for(const cols of [[],[1,1],[2]])run(args({[key]:cols}),"a",false);
  }
  const multi={moving_distinct:[2,1],moving_duplicates:[1,2],window:2};
  assert.equal(run(args(multi),"a,x\na,y\nb,y\nb, "), "a,x,1,1,0,0\na,y,2,1,1,0\nb,y,1,2,0,1\nb, ,1,1,1,0");
  for(const window of [1,2,13,32768]){
    const rows=Array.from({length:333},(_,i)=>[String(i%5),[""," ","0","01","1","a","A","乙","a "][(i+Math.floor(i/11))%9]]);
    const groups=new Map();
    const expected=rows.map(([k,id])=>{
      if(!groups.has(k))groups.set(k,[]);
      const group=groups.get(k);
      group.push(id);
      const recent=group.slice(-window).filter(x=>x.trim()), count=new Set(recent).size;
      return [k,id,String(count),String(recent.length-count)];
    });
    assert.deepEqual(JSON.parse(run(["--table","json","json","--query",JSON.stringify({...repeatSpec,header:false,window})],JSON.stringify(rows))),expected);
  }
  assert.equal(run(args(spread),prices),spans);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:spread}])],prices),spans);
  assert.equal(run(args({...spread,columns:[3],offset:2,limit:1}),prices),"moving_range_2\n9007199254740993.01");
  run(args({moving_range:[1]}),"a",false);
  run(args({moving_range:[1],header:true}),"moving_range_1\n1",false);
  assert.equal(run(args(coverage),records),covered);
  assert.equal(run(args({...coverage,offset:5,limit:1,columns:[3,4]}),records),"moving_nonblank_2,moving_blank_2\n0,2");
  assert.equal(run(args({moving_blank:[1],moving_nonblank:[2],moving_max:[2],rank:[2],window:1})," ,2\na,0")," ,2,2,1,1,1\na,0,0,1,0,2");
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:coverage}])],records),covered);
  run(args({moving_blank:[1],header:true}),"moving_blank_1\nabc",false);
  for(const spec of [{moving_blank:[1,1]},{moving_nonblank:[2]},{moving_blank:[1],window:0}])run(args(spec),"a",false);
  assert.equal(run(args(neighbors),states),shifted);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:neighbors}])],states),shifted);
  assert.equal(run(args({lag:[2],lead:[2],rank:[1]}),"1,a\n2,\n3,b"),"1,a,3,,\n2,,2,a,b\n3,b,1,,");
  for(const spec of [{lag:[1],shift:0},{shift:2},{lag:[1,1]},{lead:[1],shift:32769},{lead:[2]}])run(args(spec),"a",false);
  run(args({header:true,lag:[1]}),"lag_1\na",false);
  // 以直接掃描視窗的獨立算法比對長資料，跨越同值、空白、單調區段與多次淘汰。
  const groups=[[],[],[]], lines=[], expected=[];
  for(let i=0;i<6000;i++){
    const key=i%3, group=groups[key];
    const value=i%131<29?"":String(9007199254740993n+BigInt(key===0?i:key===1?-i:i%17));
    group.push(value);
    const recent=group.slice(-23).filter(Boolean).map(BigInt);
    lines.push([key,value].join(","));
    expected.push([key,value,recent.length?recent.reduce((a,b)=>a<b?a:b):"",recent.length?recent.reduce((a,b)=>a>b?a:b):""].join(","));
  }
  assert.equal(run(args({...extremes,window:23}),lines.join("\n")),expected.join("\n"));
  const withRange=expected.map(line=>{
    const [,,lo,hi]=line.split(",");
    return line+","+(lo?BigInt(hi)-BigInt(lo):"");
  });
  assert.equal(run(args({...extremes,moving_range:[2],window:23}),lines.join("\n")),withRange.join("\n"));
  const histories=[[],[],[]];
  const counts=lines.map(line=>{
    const [key,value]=line.split(","), recent=histories[key];
    recent.push(value);
    if(recent.length>23)recent.shift();
    const filled=recent.filter(Boolean).length;
    return [line,filled,recent.length-filled].join(",");
  });
  assert.equal(run(args({...coverage,header:false,window:23}),lines.join("\n")),counts.join("\n"));
  assert.equal(run(args(extremes),series),extremaText);
  assert.equal(run(args(paged),exact),exactResult);
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:paged}])],exact),exactResult);
  assert.equal(run(args({moving_max:[1],window:1}),"-0\n \n.009"),"-0,0\n ,\n.009,0.009");
  assert.equal(run(args({header:true,moving_min:[1],moving_max:[1],moving_sum:[1],rank:[1],sort:{column:1,numeric:true}}),"n\n2\n1"),
    "n,moving_sum_1,moving_min_1,moving_max_1,rank_1\n1,1,1,1,2\n2,3,1,2,1");
  for(const op of ["moving_min","moving_max"]){
    run(args({[op]:[1],header:true}),op+"_1\n3",false);
    run(args({[op]:[1]}),"1\nbad",false);
    run(args({[op]:[1,1]}),"1",false);
    run(args({[op]:[1],window:0}),"1",false);
  }
  assert.equal(run(args(totalsOnly),series),totalsText);
  assert.equal(run(args({moving_sum:[1],window:2}),"-.0000005\n.0000005\n1"),"-.0000005,-0.0000005\n.0000005,0\n1,1.0000005");
  run(args({moving_sum:[1],header:true}),"moving_sum_1\n1",false);
  for(const spec of [{moving_sum:[1,1]},{moving_sum:[2]},{moving_sum:[1],window:0}])run(args(spec),"1",false);
  run(args({moving_sum:[1]}),"bad",false);
  assert.equal(run(args(ranking),scores),ranked);
  assert.equal(run(args(both),scores),bothResult);
  assert.equal(run(args({rank_asc:[2,1],dense_rank_asc:[1]}),"3,1\n1,2\n1,3"),"3,1,1,3,2\n1,2,2,1,1\n1,3,3,1,1");
  assert.equal(run(args({...both,offset:6,limit:1,columns:[5,6]}),scores),"rank_asc_2,dense_rank_asc_2\n5,4");
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:both}])],scores),bothResult);
  run(args({rank_asc:[1]}),"無效",false);
  run(args({dense_rank_asc:[1],header:true}),"dense_rank_asc_1\n4",false);
  assert.equal(run(args({...ranking,offset:2,limit:1,columns:[3,4]}),scores),"rank_2,dense_rank_2\n3,3");
  assert.equal(run(args({running_sum:[1],rank:[1,2],dense_rank:[2]}),"1,3\n2,3"),"1,3,1,2,1,1\n2,3,3,1,1,1");
  assert.equal(run(["--transform",JSON.stringify([{op:"table_query",from:"csv",to:"csv",query:ranking}])],scores),ranked);
  for(const [spec,input] of [[{rank:[1]},"x"],[{dense_rank:[1,1]},"1"],[{rank:[1]},"1\n".repeat(16385)],
    [{header:true,rank:[1]},"rank_1\n1"],[{header:true,dense_rank:[1]},"dense_rank_1\n1"]])run(args(spec),input,false);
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
  messages.push({...messages[2],id:3,params:{name:"table_query",arguments:{text:scores,from:"csv",to:"csv",query:JSON.stringify(ranking)}}});
  messages.push({...messages[2],id:4,params:{name:"table_query",arguments:{text:exact,from:"csv",to:"csv",query:JSON.stringify(paged)}}});
  messages.push({...messages[2],id:5,params:{name:"table_query",arguments:{text:states,from:"csv",to:"csv",query:JSON.stringify(neighbors)}}});
  messages.push({...messages[2],id:6,params:{name:"table_query",arguments:{text:records,from:"csv",to:"csv",query:JSON.stringify(coverage)}}});
  messages.push({...messages[2],id:7,params:{name:"table_query",arguments:{text:prices,from:"csv",to:"csv",query:JSON.stringify(spread)}}});
  messages.push({...messages[2],id:8,params:{name:"table_query",arguments:{text:scores,from:"csv",to:"csv",query:JSON.stringify(both)}}});
  messages.push({...messages[2],id:9,params:{name:"table_query",arguments:{text:visits,from:"csv",to:"csv",query:JSON.stringify(repeatSpec)}}});
  const reply=run(["--mcp","--allow","table_query"],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
  const replies=reply.trim().split("\n").map(line=>JSON.parse(line));
  for(const [id,result] of [[2,want],[3,ranked],[4,exactResult],[5,shifted],[6,covered],[7,spans],[8,bothResult],[9,repeatResult]])assert.equal(replies.find(r=>r.id===id).result.structuredContent.text,result);
  console.log("CLI、轉換管線、MCP、欄名衝突與容量限制通過");
}
async function gui(){
  const {chromium,webkit}=require("playwright");
  const app=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.table").package);
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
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
        assert.equal(await page.inputValue("#moving_sum"),"3, 4");
        await page.fill("#moving_sum","");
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
        await page.fill("#moving_avg","");
        await page.fill("#moving_sum","2");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),totalsText);
        await page.fill("#moving_sum","");
        await page.fill("#moving_avg","2");
        await page.fill("#windowRows","1");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),run(args({...rolling,window:1}),series));
        await page.fill("#windowRows","0");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#clear");
        assert.equal(await page.inputValue("#windowRows"),"");
        assert.equal(await page.inputValue("#moving_avg"),"");
        await page.fill("#source",series);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(spread));
        await page.click("#applyQuery");
        await page.fill("#source",prices);
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),spans);
        assert.equal(await page.inputValue("#moving_range"),"2");
        await page.fill("#moving_min","2");
        await page.fill("#moving_max","2");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),run(args({...spread,...extremes}),prices));
        await page.click("#clear");
        assert.equal(await page.inputValue("#moving_range"),"");
        await page.fill("#source",series);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(extremes));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),extremaText);
        for(const key of ["moving_min","moving_max"])assert.equal(await page.inputValue("#"+key),"2");
        await page.fill("#source",exact);
        await page.fill("#windowRows","2");
        await page.fill("#columns","3, 4");
        await page.fill("#offset","1");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),exactResult);
        await page.click("#clear");
        for(const key of ["moving_min","moving_max"])assert.equal(await page.inputValue("#"+key),"");
        await page.fill("#source",scores);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(ranking));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),ranked);
        for(const field of ["rank","dense_rank"])assert.equal(await page.inputValue("#"+field),"2");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),ranked);
        for(const field of ["rank_asc","dense_rank_asc"])await page.fill("#"+field,"2");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),bothResult);
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(both));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),bothResult);
        await page.click("#clear");
        for(const field of ["rank","rank_asc","dense_rank_asc"])assert.equal(await page.inputValue("#"+field),"");
        assert.equal(await page.inputValue("#dense_rank"),"");
        await page.fill("#source",states);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(neighbors));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),shifted);
        for(const key of ["lag","lead","shift"])assert.equal(await page.inputValue("#"+key),key==="shift"?"2":"3");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),shifted);
        await page.fill("#shift","0");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#clear");
        for(const key of ["lag","lead","shift"])assert.equal(await page.inputValue("#"+key),"");
        await page.fill("#source",visits);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(repeatSpec));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),repeatResult);
        for(const key of ["moving_distinct","moving_duplicates"]){
          assert.equal(await page.inputValue("#"+key),"2");
          assert((await page.locator("#"+key).locator("..").textContent()).trim().length>0);
        }
        await page.fill("#windowRows","2");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),run(args({...repeatSpec,window:2}),visits));
        await page.click("#clear");
        for(const key of ["moving_distinct","moving_duplicates"])assert.equal(await page.inputValue("#"+key),"");
        await page.fill("#source",records);
        await page.selectOption("#action","query");
        await page.click("#editQuery");
        await page.fill("#queryText",JSON.stringify(coverage));
        await page.click("#applyQuery");
        assert.equal(await page.inputValue("#result"),covered);
        for(const key of ["moving_blank","moving_nonblank"]){
          assert.equal(await page.inputValue("#"+key),"2");
          assert((await page.locator("#"+key).locator("..").textContent()).trim().length>0);
        }
        await page.fill("#windowRows","1");
        await page.click("#convert");
        assert.equal(await page.inputValue("#result"),run(args({...coverage,window:1}),records));
        await page.click("#clear");
        for(const key of ["moving_blank","moving_nonblank"])assert.equal(await page.inputValue("#"+key),"");
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(engine.name(),locale,width,"累計加總、前筆差額、移動平均、移動加總、移動極值與全距、移動相異值數與重複筆數、移動空白與非空白數、分區排名與前後列取值通過");
      }
    }finally{await browser.close();}
  }
}
if(process.argv[3]!=="--gui")cli();
if(process.argv[3]!=="--cli")gui().catch(error=>{console.error(error);process.exitCode=1;});
