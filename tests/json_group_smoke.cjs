"use strict";
const assert=require("node:assert/strict");
const fs=require("node:fs");
const {spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function invoke(args,input=""){
  const run=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(run.status,0,run.stderr);
  return run.stdout.trimEnd();
}
const pkg=JSON.parse(JSON.parse(invoke(["--bundled-apps-json"])).find(a=>a.id==="development.json").package);
const view=pkg.view;
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify({type:"web",html:view.html,script:view.script})).digest("hex");
const upgrades=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("development.json\t"));
assert.ok(upgrades.length && upgrades.every(row=>row.split("\t")[2]===digest));
async function check(engine){
  const browser=await engine.launch();
  try{
    for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
      const page=await browser.newPage({locale,viewport:{width,height:650}});
      page.setDefaultTimeout(3500);
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const js=route.request().url()==="https://json.test/app.js";
        return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.goto("https://json.test/");
      await page.click("#batch");
      const field=i=>page.locator("#fields input").nth(i);
      await field(0).fill("key");await field(1).fill("/a~1b");
      await page.click("#add");await field(2).fill("id");await field(3).fill("/id");
      await page.check("#group-count");
      const rows=['{"a/b":"乙","id":9007199254740993}','{"a/b":null,"id":"007"}',
                  '{"a/b":"\\u4e59","id":9007199254740993}','{"a/b":"null","id":"007"}'];
      const expected='[{"key":"乙","id":9007199254740993,"count":2},{"key":null,"id":"007","count":1},{"key":"null","id":"007","count":1}]';
      for(const [format,path,text] of [["array","","["+rows.join(",")+"]"],
          ["jsonl","/items",rows.map(row=>'{"items":['+row+']}').join("\n\n")]]){
        await page.selectOption("#format",format);
        await page.fill("#rows-pointer",path);
        await page.fill("#source",text);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].op,"group_count");
        if(locale==="zh-TW")assert.equal(invoke(["--transform",steps],text),expected);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await page.check("#distinct-enabled");
      await page.fill("#distinct-pointer","/u");
      const values=['"甲"','"\\u7532"','1','1.0','null','null','"null"','9007199254740992','9007199254740993'];
      const inputs=values.map(v=>rows[0].slice(0,-1)+',"u":'+v+'}');
      await page.selectOption("#format","array");
      await page.fill("#rows-pointer","");
      await page.fill("#source","["+inputs.join(",")+"]");
      await page.click("#project");
      const summary='[{"key":"乙","id":9007199254740993,"count":9,"distinct_count":7}]';
      assert.equal(await page.inputValue("#result"),summary);
      await page.click("#steps");
      const distinctSteps=await page.inputValue("#result");
      assert.equal(JSON.parse(distinctSteps)[0].distinct_pointer,"/u");
      assert.equal(invoke(["--transform",distinctSteps],await page.inputValue("#source")),summary);
      await page.selectOption("#shape","group-rows");
      await page.click("#project");
      assert.equal(await page.inputValue("#result"),summary.slice(0,-2)+',"rows":['+inputs.join(",")+']}]');
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.uncheck("#distinct-enabled");
      await page.selectOption("#shape",{index:0});
      await page.uncheck("#group-count");
      assert.ok(await page.isHidden("#distinct"));
      await page.selectOption("#shape","group-rows");
      assert.ok(await page.isHidden("#group-count"));
      const event=rows[0].slice(0,-1)+',"unselected":1e999,"dup":1,"dup":2}';
      const detail='[{"key":"乙","id":9007199254740993,"count":2,"rows":['+event+','+rows[2]+']},'+
        '{"key":null,"id":"007","count":1,"rows":['+rows[1]+']}]';
      for(const [format,path,text] of [["array","","["+[event,rows[1],rows[2]].join(",")+"]"],
          ["jsonl","/items",[event,rows[1],rows[2]].map(r=>'{"items":['+r+']}').join("\n")]]){
        await page.selectOption("#format",format);
        await page.fill("#rows-pointer",path);
        await page.fill("#source",text);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),detail);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].include_rows,true);
        assert.equal(invoke(["--transform",steps],text),detail);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await field(0).fill("rows");
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await field(0).fill("key");
      await page.selectOption("#shape",{index:0});
      await page.check("#group-count");
      await page.fill("#source",rows.map(row=>'{"items":['+row+']}').join("\n\n"));
      for(const [index,order] of [[3,[0,1,3]],[4,[1,2,3]]]){
        await page.selectOption("#shape",{index});
        assert.ok(await page.isHidden("#group-count"));
        await page.click("#project");
        const result="["+order.map(i=>rows[i]).join(",")+"]";
        assert.equal(await page.inputValue("#result"),result);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].op,"dedup");
        assert.equal(invoke(["--transform",steps],await page.inputValue("#source")),result);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      for(const [index,expected] of [[1,'[9007199254740993,"007",9007199254740993,"007"]'],[2,"9007199254740993\n007\n9007199254740993\n007\n"]]){
        await page.selectOption("#shape",{index});
        await page.fill("#column","/id");
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].op,"pluck");
        const input=await page.inputValue("#source");
        assert.equal(invoke(["--transform",steps],input),expected.trimEnd());
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await page.fill("#source",'{"items":[{"id":"x\\ny"}]}');
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await page.selectOption("#shape",{index:0});
      assert.ok(await page.isChecked("#group-count"));
      await field(0).fill("count");
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await field(0).fill("key");
      await page.fill("#source",'{"items":[{"a/b":[],"id":1}]}');
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await page.uncheck("#group-count");
      await page.click("#project");
      assert.equal(await page.inputValue("#result"),'[{"key":[],"id":1}]');
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),locale,"JSON 分組、跨行合併與取欄切換通過");
    }
  } finally { await browser.close(); }
}
(async()=>{await check(chromium);await check(webkit);})().catch(e=>{console.error(e);process.exitCode=1;});
