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
const dirty=String.raw`{"a":null, "a":1e999, "a":-0, "":[null,{"x":null}],"__proto__":null,"\u0062":9007199254740993,"s":"null","f":false,"n":null}`;
const clean=String.raw`{"a":1e999,"a":-0,"":[null,{}],"\u0062":9007199254740993,"s":"null","f":false}`;
valid.push(["strip-nulls",dirty,clean],["strip-nulls","null","null"],
    ["strip-nulls",'{"a":{"x":null,"y":null},"b":[null,0,"",[],{}]}','{"a":{},"b":[null,0,"",[],{}]}'],
    ["strip-nulls-jsonl",dirty+"\n \nnull\n[null]\n",clean+"\nnull\n[null]"]);
bad.push(["strip-nulls",nested(129)],["strip-nulls-jsonl",dirty+"\n\n[1,]"]);
const sourceKeys=String.raw`{"HTTPServer2ID":9007199254740993,"user_names":[{"Full Name":-0,"_API_KEY_":1e999,"__proto__":null}],"not.a.key":"keep_Me","中文名":2,"\u0061":1,"x-y":true}`;
const camel=String.raw`{"httpServer2Id":9007199254740993,"userNames":[{"fullName":-0,"_apiKey_":1e999,"__proto__":null}],"not.a.key":"keep_Me","中文名":2,"\u0061":1,"xY":true}`;
const snake=String.raw`{"http_server2_id":9007199254740993,"user_names":[{"full_name":-0,"_api_key_":1e999,"__proto__":null}],"not.a.key":"keep_Me","中文名":2,"\u0061":1,"x_y":true}`;
const pascal=String.raw`{"HttpServer2Id":9007199254740993,"UserNames":[{"FullName":-0,"_ApiKey_":1e999,"__Proto__":null}],"not.a.key":"keep_Me","中文名":2,"A":1,"XY":true}`;
const kebab=String.raw`{"http-server2-id":9007199254740993,"user-names":[{"full-name":-0,"_api-key_":1e999,"__proto__":null}],"not.a.key":"keep_Me","中文名":2,"\u0061":1,"x-y":true}`;
const constant=String.raw`{"HTTP_SERVER2_ID":9007199254740993,"USER_NAMES":[{"FULL_NAME":-0,"_API_KEY_":1e999,"__PROTO__":null}],"not.a.key":"keep_Me","中文名":2,"A":1,"X_Y":true}`;
const styles=[["camel-keys",camel],["snake-keys",snake],["pascal-keys",pascal],["kebab-keys",kebab],["constant-keys",constant]];
for(const [mode,want] of styles) {
    valid.push([mode,sourceKeys,want],[mode+"-jsonl",sourceKeys+"\n\nnull\n"+sourceKeys,want+"\nnull\n"+want]);
    const collision=String.raw`[{"user_id":null,"user\u0049d":1}]`;
    bad.push([mode,collision],[mode,'{"x":0,"x":1}'],[mode,nested(129)],[mode+"-jsonl",sourceKeys+"\n\n"+collision]);
}
for(const [mode,text,want] of valid) {
    assert.equal(run(["--json-tools",mode],text),want);
    assert.equal(run(["--transform",JSON.stringify([{op:"json",mode}])],text),want);
    const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
        {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text,mode}}}];
    const reply=run(["--mcp","--allow","json_tools"],calls.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
    assert.equal(JSON.parse(reply.split("\n").at(-1)).result.structuredContent.text,want);
}
for(const [mode,text] of bad) run(["--json-tools",mode],text,true);
for(const mode of ["entries","from-entries","strip-nulls","strip-nulls-jsonl",...styles.flatMap(([mode])=>[mode,mode+"-jsonl"])])
    assert.match(run(["--find-tools","app:development.json param:mode="+mode]),/cli\.json_tools/);
for(const query of ["JSON 鍵名轉大駝峰","JSON kebab-case","JSON SCREAMING_SNAKE_CASE","JSON キーをパスカルケースに変換","JSON 키 케밥 케이스"]){
    assert.equal(JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0].tool.name,"json_tools");
}
console.log("內建套件雜湊、CLI、轉換流程、MCP 和工具探索通過");
(async()=>{
    for(const engine of [chromium,webkit]){
        const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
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
                    if(mode.endsWith("-jsonl") && await page.isHidden("#lines"))await page.click("#jsonl");
                    await page.fill("#source",text);
                    if(mode.includes("-keys")){
                        const menu=mode.endsWith("-jsonl")?"#key-style-jsonl":"#key-style";
                        await page.selectOption(menu,mode);
                        assert.equal(await page.inputValue(menu),"");
                    }else await page.click("#"+mode);
                    assert.equal(await page.inputValue("#result"),want??"",text);
                    assert.equal(await page.inputValue("#source"),text);
                    assert.equal(await page.isDisabled("#copy"),want===undefined);
                }
                assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
                assert.deepEqual(errors,[]);
                await page.close();
            }
            console.log(engine.name(),"四語、窄視窗、鍵值對、鍵名轉換、清除 null 欄位與錯誤處理通過");
        } finally {await browser.close();}
    }
})().catch(error=>{console.error(error);process.exitCode=1;});
