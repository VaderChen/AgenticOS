"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {spawnSync} = require("node:child_process");
const {chromium, webkit} = require("playwright");
const root = path.join(__dirname, "../apps/json-tools");
const raw = String.raw`{"x":9007199254740993,"x":["日文,[]","\\\"",1.20e+50,{},[]],"__proto__":null}`;
const pretty = String.raw`{
  "x": 9007199254740993,
  "x": [
    "日文,[]",
    "\\\"",
    1.20e+50,
    {},
    []
  ],
  "__proto__": null
}`;
const doc = String.raw`{"a/b":{"~":[9007199254740993,"a\u002fb",{"k": 1e9999}]},"":true,"__proto__":null,"a":1,"\u0061":2}`;
const selections = [
  ["",doc],["/", "true"],["/__proto__","null"],["/a~1b/~0/0","9007199254740993"],
  ["/a~1b/~0/1",String.raw`"a\u002fb"`],["/a~1b/~0/2",'{"k": 1e9999}'],
  ["/a~1b/~0/2/k","1e9999"],["/a"],["/missing"],["/~2"],["bad"],
  ["/a~1b/~0/01"],["/a~1b/~0/3"],["/a~1b/~0/1/k"],["/".repeat(33)],["/"+"文".repeat(86)]
];
const keyCases = [
  ["",'["a/b","","__proto__","a","a"]'], ["/a~1b",'["~"]'],
  ["/a~1b/~0","[0,1,2]"], ["/a~1b/~0/2",'["k"]'],
  ["/a"], ["/"], ["/a~1b/~0/01"], ["/missing"]
];
const records=[raw,'[1,2,{"rows":[]}]',String.raw`"a,[]\n\""`,"true","null","1e9999"];
const lines=records.join("\n"), array="["+records.join(",")+"]";
const unsorted = String.raw`{"z":[{"b":1e9999,"a":-0},null,{}],"a":9007199254740993,"\u0061":1.00,"":0,"😀":2}`;
const sorted = String.raw`{
  "a": 9007199254740993,
  "\u0061": 1.00,
  "z": [
    {
      "a": -0,
      "b": 1e9999
    },
    null,
    {}
  ],
  "😀": 2,
  "": 0
}`;
const binary = process.argv[2];
const view = {html:fs.readFileSync(path.join(root,"index.html"),"utf8"),script:fs.readFileSync(path.join(root,"tools.js"),"utf8")};
if (binary) {
  const catalog = spawnSync(binary,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(catalog.status,0,catalog.stderr);
  const item = JSON.parse(catalog.stdout).find(x=>x.id==="development.json");
  assert.equal(item.category,"development");
  assert.deepEqual(JSON.parse(item.package).view,{type:"web",...view});
  for (const query of ["驗證 JSON","JSON 鍵名排序","sort JSON keys","JSON キーを並べ替え","JSON 키 정렬"]) {
    const lookup = spawnSync(binary,["--find-tools",query,"--limit","1","--json"],{encoding:"utf8"});
    const tool = JSON.parse(lookup.stdout).matches[0].tool;
    assert.equal(tool.name,"json_tools",query);
    assert.ok(tool.parameters.properties.mode.enum.includes("sort"));
  }
  for (const term of ["JSON 取值","extract JSON field","JSON 値の抽出","JSON 값 추출"]) {
    const lookup = spawnSync(binary,["--find-tools",term,"--limit","1","--json"],{encoding:"utf8"});
    assert.equal(JSON.parse(lookup.stdout).matches[0].tool.name,"json_pointer",term);
  }
  for (const term of ["列出 JSON 鍵名","list JSON keys","JSON キー一覧","JSON 키 목록"]) {
    const lookup = spawnSync(binary,["--find-tools",term,"--limit","1","--json"],{encoding:"utf8"});
    assert.equal(JSON.parse(lookup.stdout).matches[0].tool.name,"json_keys",term);
  }
  for (const [pointer,want] of keyCases) {
    const r=spawnSync(binary,["--json-tools","keys",pointer],{input:doc,encoding:"utf8"});
    assert.equal(r.status===0,want!==undefined,pointer+r.stderr);
    assert.equal(r.stdout,want===undefined ? "" : want+"\n");
  }
  for (const [pointer,want] of selections) {
    const r = spawnSync(binary,["--json-tools","select",pointer],{input:doc, encoding:"utf8"});
    assert.equal(r.status===0,want!==undefined,pointer+r.stderr);
    assert.equal(r.stdout,want===undefined ? "" : want+"\n");
  }
  const file = spawnSync(binary,["--json-tools","validate",path.join(root,"..","downloads.json")],{encoding:"utf8"});
  assert.equal(file.stdout,"true\n");
  const pipeline=spawnSync(binary,["--transform",'[{"op":"json","mode":"sort"}]'],{input:unsorted,encoding:"utf8"});
  assert.equal(pipeline.status,0,pipeline.stderr);
  assert.equal(pipeline.stdout.trimEnd(),sorted);
  const cli = (mode,input) => spawnSync(binary,["--json-tools",mode],{input,encoding:"utf8"});
  for (const [mode,source,want] of [["pretty",raw,pretty],["compact",pretty,raw],["sort",unsorted,sorted],["sort",sorted,sorted],["validate",raw,"true"]]) {
    const result = cli(mode,source);
    assert.equal(result.status,0,result.stderr);
    assert.equal(result.stdout,want+"\n");
  }
  for (const [mode,source,want] of [
    ["from-jsonl",lines.replaceAll("\n","\r\n \t\n"),array+"\n"],
    ["validate-jsonl",lines,"true\n"],["to-jsonl",array,lines+"\n"],
    ["to-jsonl","[]",""],["from-jsonl","\n","[]\n"]
  ]) {
    const result=cli(mode,source);
    assert.equal(result.status,0,result.stderr);
    assert.equal(result.stdout,want);
  }
  for (const mode of ["from-jsonl","validate-jsonl"]) {
    const result=cli(mode,"1\n\n{}\n[1,]");
    assert.notEqual(result.status,0);
    assert.equal(result.stdout,"");
    assert.match(result.stderr,/第 4 行/);
  }
  for (const text of ["[1,]",'{"x":1} false',"0".repeat(1048577)]) {
    const result = cli("compact",text);
    assert.notEqual(result.status,0);
    assert.equal(result.stdout,"");
  }
}
async function check(engine) {
  const browser = await engine.launch();
  try {
    for (const [locale,title,width] of [["zh-TW","JSON 工具",820],["en","JSON Tools",360],["ja","JSON ツール",620],["ko","JSON 도구",360]]) {
      const page = await browser.newPage({locale,viewport:{width,height:650}});
      const errors = [];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const script = route.request().url()==="https://json.test/app.js";
        return route.fulfill({body:script?view.script:view.html,contentType:(script?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.goto("https://json.test/");
      assert.equal(await page.title(),title);
      await page.click("#jsonl");
      await page.fill("#source","\n"+lines+"\n");
      await page.press("#source","Control+Enter");
      assert.match(await page.textContent("#status"),/✓ · 6 /);
      assert.ok(await page.isDisabled("#copy"));
      await page.click("#from-jsonl");
      assert.equal(await page.inputValue("#result"),array);
      await page.fill("#source",array);
      await page.click("#to-jsonl");
      assert.equal(await page.inputValue("#result"),lines);
      await page.fill("#source","true\n\n{}\n[1,]");
      for (const id of ["from-jsonl","validate-jsonl"]) {
        await page.click("#"+id);
        assert.match(await page.textContent("#status.invalid"),/JSONL 4 /);
        assert.equal(await page.inputValue("#result"),"");
        assert.ok(await page.isDisabled("#copy"));
      }
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);
      await page.click("#jsonl");
      await page.fill("#source",raw);
      await page.click("#validate");
      assert.equal(await page.isDisabled("#copy"),true);
      await page.press("#source","Control+Enter");
      assert.equal(await page.inputValue("#result"),pretty);
      assert.equal(await page.inputValue("#source"),raw);
      await page.fill("#source",pretty);
      await page.click("#compact");
      assert.equal(await page.inputValue("#result"),raw);
      assert.equal(await page.isDisabled("#copy"),false);
      await page.click("#copy");
      await page.fill("#source",unsorted);
      await page.click("#sort");
      assert.equal(await page.inputValue("#result"),sorted);
      assert.equal(await page.inputValue("#source"),unsorted);
      await page.fill("#source",doc);
      for (const [pointer,want] of keyCases) {
        await page.fill("#pointer",pointer);
        await page.click("#keys");
        assert.equal(await page.inputValue("#result"),want??"",pointer);
        assert.equal(await page.isDisabled("#copy"),want===undefined);
        assert.equal(await page.inputValue("#source"),doc);
      }
      for (const [pointer,want] of selections) {
        await page.fill("#pointer",pointer);
        assert.equal(await page.inputValue("#result"),"");
        await page.press("#pointer","Enter");
        assert.equal(await page.inputValue("#result"),want??"",pointer);
        assert.equal(await page.isDisabled("#copy"),want===undefined);
        assert.equal(await page.locator("#status.invalid").count(),Number(want===undefined));
      }
      await page.fill("#pointer","/");
      await page.click("#select");
      assert.equal(await page.inputValue("#result"),"true");
      await page.click("#compact");
      assert.equal(await page.inputValue("#result"),doc.replace(": 1e",":1e"));
      for (const invalid of ["[1,]", "[".repeat(129)+"]".repeat(129)]) {
        await page.fill("#source",invalid);
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#pretty");
        assert.equal(await page.isDisabled("#copy"),true);
        assert.equal(await page.locator("#status.invalid").count(),1);
      }
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);
      await page.click("#batch");
      assert.ok(await page.isHidden("#extract"));
      const field = index => page.locator("#fields input").nth(index);
      await field(0).fill('序"號');
      await field(1).fill("/a~1b/~0/0");
      await page.click("#add");
      await field(2).fill("內容");
      await field(3).fill("/data");
      const rows = ['{"a/b":{"~":[9007199254740993]},"data":[true, "a\\u002fb"]}',
                    '{"a/b":{"~":[1.230e+21]},"data":null}'];
      const expected='[{"序\\"號":9007199254740993,"內容":[true, "a\\u002fb"]},{"序\\"號":1.230e+21,"內容":null}]';
      for (const [format,input] of [["array","["+rows.join(",")+"]"],["jsonl",rows.join("\n\n")]]) {
        await page.selectOption("#format",format);
        await page.fill("#source",input);
        await page.press("#source","Control+Enter");
        assert.equal(await page.inputValue("#result"),expected);
        assert.equal(await page.getAttribute("#result","wrap"),"soft");
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.deepEqual(JSON.parse(steps),[{op:"project",from:format,fields:[
          {name:'序"號',pointer:"/a~1b/~0/0"},{name:"內容",pointer:"/data"}]}]);
        if (binary) {
          const run=spawnSync(binary,["--transform",steps],{input,encoding:"utf8"});
          assert.equal(run.status,0,run.stderr);
          assert.equal(run.stdout,expected);
        }
      }
      const nested=rows.map(row=>'{"a/b":[{"~":['+row+']}]}');
      const rowPath="/a~1b/0/~0";
      await page.fill("#rows-pointer",rowPath);
      assert.ok(await page.isDisabled("#copy"));
      for (const [format,input] of [
        ["array",'{"a/b":[{"~":['+rows.join(",")+']}]}'],
        ["jsonl",nested.join('\n\n{"a/b":[{"~":[]}]}\n')]
      ]) {
        await page.selectOption("#format",format);
        await page.fill("#source",input);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].rows_pointer,rowPath);
        if (binary) {
          const run=spawnSync(binary,["--transform",steps],{input,encoding:"utf8"});
          assert.equal(run.status,0,run.stderr);
          assert.equal(run.stdout,expected);
        }
      }
      for (const line of ['{}','{"a/b":[{"~":"[]"}]}','{"a/b":[{"~":[],"\\u007e":[]}]}']) {
        await page.fill("#source",nested[0]+"\n\n"+line);
        await page.click("#project");
        assert.match(await page.textContent("#status.invalid"),/JSONL 3/);
        assert.equal(await page.inputValue("#result"),"");
        assert.ok(await page.isDisabled("#copy"));
      }
      await page.fill("#rows-pointer","/~2");
      await page.click("#steps");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#rows-pointer","");
      await field(2).fill('序"號');
      assert.ok(await page.isDisabled("#copy"));
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await field(2).fill("內容");
      await page.fill("#source",rows[0]+'\n\n{"a/b":{"~":[1]},"data":1,"\\u0064ata":2}');
      await page.click("#project");
      assert.match(await page.textContent("#status.invalid"),/3.*2/);
      assert.equal(await page.inputValue("#result"),"");
      await page.locator(".field button").last().click();
      await page.click("#project");
      assert.equal(await page.inputValue("#result"),'[{"序\\"號":9007199254740993},{"序\\"號":1}]');
      assert.ok(await page.locator(".field button").first().isDisabled());
      await page.evaluate(()=>{for(let n=0;n<17;n++)document.getElementById("add").click();});
      assert.equal(await page.locator(".field").count(),16);
      assert.ok(await page.isDisabled("#add"));
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#batch");
      assert.equal(await page.inputValue("#result"),"");
      assert.equal(await page.inputValue("#pointer"),"/");
      assert.deepEqual(errors,[]);
      await page.close();
    }
    console.log(engine.name(),"四語介面、寬窄視窗、驗證、縮排、壓縮、鍵名排序、JSONL 驗證與互轉、鍵名與索引、指標取值、批次取欄與步驟、失效結果清除通過");
  } finally { await browser.close(); }
}
(async()=>{await check(chromium);await check(webkit);})().catch(e=>{console.error(e);process.exitCode=1;});
