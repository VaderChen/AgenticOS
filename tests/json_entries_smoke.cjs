"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const {spawnSync} = require("node:child_process");
const {createHash} = require("node:crypto");
const {chromium,webkit} = require("playwright");
function run(args,input="",invalid=false) {
    const r=spawnSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:16*1024*1024,timeout:30000});
    assert.ifError(r.error);
    if(invalid) {
        assert.notEqual(r.status,0);
        assert.equal(r.stdout,"");
    } else assert.equal(r.status,0,r.stderr);
    return r.stdout.trimEnd();
}
const pkg=JSON.parse(run(["--bundled-apps-json"])).find(p=>p.id==="development.json");
const {view}=JSON.parse(pkg.package);
const hash=createHash("sha256").update(JSON.stringify({type:"web",html:view.html,script:view.script})).digest("hex");
const routes=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith("development.json\t"));
assert(routes.length && routes.every(r=>r.endsWith("\t"+hash)));
const object=String.raw`{"a":9007199254740993,"a":-0,"\u0061":1e999,"__proto__":{"x":1,"x":2},"":[true,null,"a,b"],"甲":"\n"}`;
const pairs=String.raw`[["a",9007199254740993],["a",-0],["\u0061",1e999],["__proto__",{"x":1,"x":2}],["",[true,null,"a,b"]],["甲","\n"]]`;
const nested=n=>"[".repeat(n)+"0"+"]".repeat(n);
const valid=[["entries",object,pairs],["from-entries",pairs,object],
    ["entries"," { } ","[]"],["from-entries"," [ ] ","{}"],
    ["entries",'{"x": '+nested(126)+'}', '[["x",'+nested(126)+']]']];
const bad=[["entries","[]"],["entries",'{"x":'+nested(127)+'}'],
    ...['{}','[{}]','[["k",1],[false,2]]','[["x"]]','[[]]','[["x",1,2]]','[["x",1],]'].map(s=>["from-entries",s])];
for(const [mode,text,want] of valid) {
    assert.equal(run(["--json-tools",mode],text),want);
    assert.equal(run(["--transform",JSON.stringify([{op:"json",mode}])],text),want);
    const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
        {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text,mode}}}];
    const reply=run(["--mcp","--allow","json_tools"],calls.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
    assert.equal(JSON.parse(reply.split("\n").at(-1)).result.structuredContent.text,want);
}
for(const [mode,text] of bad) run(["--json-tools",mode],text,true);
for(const mode of ["entries","from-entries"])
    assert.match(run(["--find-tools","app:development.json param:mode="+mode]),/cli\.json_tools/);
console.log("內建套件雜湊、CLI、轉換流程、MCP 和工具探索通過");
(async()=>{
    for(const engine of [chromium,webkit]){
        const browser=await engine.launch();
        try {
            for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
                const page=await browser.newPage({locale,viewport:{width,height:720}});
                page.setDefaultTimeout(4000);
                const errors=[];
                page.on("pageerror",error=>errors.push(error.message));
                await page.route("**/*",route=>{
                    const js=route.request().url().endsWith("/app.js");
                    return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
                });
                await page.goto("https://json.test/");
                for(const [mode,text,want] of [...valid,...bad]){
                    await page.fill("#source",text);
                    await page.click("#"+mode);
                    assert.equal(await page.inputValue("#result"),want??"",text);
                    assert.equal(await page.inputValue("#source"),text);
                    assert.equal(await page.isDisabled("#copy"),want===undefined);
                }
                assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
                assert.deepEqual(errors,[]);
                await page.close();
            }
            console.log(engine.name(),"四語、窄視窗、鍵值對與錯誤處理通過");
        } finally {await browser.close();}
    }
})().catch(error=>{console.error(error);process.exitCode=1;});
