"use strict";
// 比對實際套件、命令列和本機 MCP，並確認差異檔可以還原新版。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const fs=require("node:fs"),path=require("node:path"),os=require("node:os");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function invoke(args,input){
  const run=spawnSync(binary,args,{encoding:"utf8",input,maxBuffer:16*1024*1024});
  assert.equal(run.status,0,run.stderr);
  return run.stdout;
}
const bundled=JSON.parse(invoke(["--bundled-apps-json"])).find(app=>app.id==="development.text-diff");
const pkg=JSON.parse(bundled.package);
assert.equal(pkg.category,"development");
assert.equal(pkg.view.script,fs.readFileSync("apps/text-diff/app.js","utf8"));
assert.equal(pkg.view.html,fs.readFileSync("apps/text-diff/index.html","utf8"));
const tool=JSON.parse(invoke(["--find-tools","文字比對","--limit","1","--json"])).matches[0].tool;
assert.equal(tool.name,"text_diff");
assert.deepEqual(tool.parameters.properties.context.enum,Array.from({length:21},(_,i)=>String(i)));
assert.equal(JSON.parse(invoke(["--find-tools","套用文字差異檔","--limit","1","--json"])).matches[0].tool.name,"text_patch");
for(const word of ["反向套用差異檔","reverse patch","差分を逆適用","패치 역적용"]){
  assert.equal(JSON.parse(invoke(["--find-tools",word,"--limit","1","--json"])).matches[0]?.tool.name,"text_patch_reverse",word);
}
function mcp(args,name="text_diff"){
  const input=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},
    {method:"tools/call",id:2,params:{name,arguments:args}}]
    .map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
  return JSON.parse(invoke(["--mcp"],input).trim().split("\n").at(-1)).result;
}
const samples=[
  ["版本 1\n甲\n乙\n丙\n丁\n舊文\n","版本 2\n甲\n乙\n丙\n丁\n新版 <img src=x>",1],
  ["","🎵\n",0],["abc","",3],["a\nb\na\nb\n","b\na\nb\na\n",0],
  ["x\n","x",3],["a\n".repeat(600),"b\n".repeat(600),20],
  ["不變","不變",3],["a\r\n","a\n",3]
];
const original="a\nb\nc\nold",modified="insert\na\nc\nnew",partial="insert\na\nb\nc\nnew";
const beforeCase="Äpfel\t 1\n舊版\nKeep",afterCase="äPFEL 1\n新版\nkeep",mergedCase="Äpfel\t 1\n新版\nKeep";
const spaced="  a \nb\nc d\n",reformatted="a\nB\ncd\n";
let selectedPatch,spacePatch;
const dir=fs.mkdtempSync(path.join(os.tmpdir(),"aos-text-diff-"));
try{
  const file=path.join(dir,"text");
  const byCase=(text,right,whitespace="exact")=>mcp({text,steps:JSON.stringify([
    {op:"text_diff",right,ignore_case:true,whitespace,output:"merged"}
  ])},"data_pipeline").structuredContent.text;
  assert.equal(byCase(beforeCase,afterCase,"collapse"),mergedCase);
  assert.equal(byCase("A \n","a\n"),"a\n");
  assert.equal(byCase("A\r\n","a\n"),"a\n");
  assert.equal(byCase("A\n","a"),"a");
  assert.equal(byCase("Äa","äA"),"Äa");
  fs.writeFileSync(file,beforeCase);
  const caseArgs=["--text-diff","--ignore-case","--whitespace","collapse",file,"-"];
  const casePatch=invoke(caseArgs,afterCase);
  assert.equal(invoke(["--text-patch",file,"-"],casePatch),mergedCase);
  assert.equal(invoke(["--text-diff","--output","merged",file,"-"],afterCase),afterCase);
  const diff=(left,right,whitespace)=>mcp({left,right,context:"3",whitespace},"text_diff_whitespace");
  for(const [left,right,mode,equal] of [
    ["a\t \r\n","a\n","trailing",true],[" a\n","a\n","trailing",false],
    ["\ta \n","a\n","edges",true],["a b","ab","edges",false],
    ["a b","ab","all",true],["a b\n","ab","all",false],
    [" \t中  文 \r\n"," 中\t文\n","collapse",true],["a b","ab","collapse",false],
    [" a","a","collapse",false],["a b\n","a   b","collapse",false],
    ["a　b","a b","collapse",false],["a　b","ab","all",false],["a\r\n","a\n","exact",false]
  ])assert.equal(diff(left,right,mode).structuredContent.equal,equal);
  assert.ok(diff("a","b","invalid").isError);
  spacePatch=diff(spaced,reformatted,"all").structuredContent.text;
  fs.writeFileSync(file,spaced);
  assert.equal(invoke(["--text-diff","--whitespace","all",file,"-"],reformatted),spacePatch);
  const leftSpaced="name\t =  1  \r\n甲\r\nkeep\t text",rightSpaced="name = 1\n乙\nkeep text";
  const mergeSpec={op:"text_diff",right:rightSpaced,whitespace:"collapse",output:"merged"};
  const mergeText="name\t =  1  \r\n乙\nkeep\t text";
  assert.equal(mcp({text:leftSpaced,steps:JSON.stringify([mergeSpec])},"data_pipeline").structuredContent.text,mergeText);
  const patched=invoke(["--text-patch",file,"-"],spacePatch);
  assert.equal(patched,"  a \nB\nc d\n");
  fs.writeFileSync(file,patched);
  assert.equal(invoke(["--text-patch","--reverse",file,"-"],spacePatch),spaced);
  const spec={op:"text_diff",context:0,right:"A\nb\nC\n",whitespace:"edges",hunks:"2"};
  fs.writeFileSync(file,"a\n b\nc\n");
  const second=invoke(["--transform",JSON.stringify([spec])],"a\n b\nc\n");
  assert.equal(invoke(["--text-diff","--context","0","--whitespace","edges","--hunks","2",file,"-"],spec.right),second);
  assert.equal(invoke(["--text-patch",file,"-"],second),"a\n b\nC\n");
  fs.writeFileSync(file,original);
  const select=(hunks)=>mcp({left:original,right:modified,context:"0",hunks},"text_diff_select");
  const picked=JSON.parse(invoke(["--text-diff","--context","0","--hunks","3,1","--json",file,"-"],modified));
  assert.deepEqual(select("1,3").structuredContent,picked);
  assert.equal(picked.hunks,2);
  assert.equal(picked.added,2);
  assert.equal(picked.removed,1);
  for(const [output,expected] of [["added","insert\nnew"],["removed","old"],["merged",partial]]){
    const steps=JSON.stringify([{op:"text_diff",right:modified,context:0,hunks:"3,1",output}]);
    assert.equal(invoke(["--text-diff","--context","0","--hunks","3,1","--output",output,file,"-"],modified),expected);
    assert.equal(invoke(["--transform",steps],original),expected);
    assert.equal(mcp({text:original,steps},"data_pipeline").structuredContent.text,expected);
  }
  const extra="+++ title\r\n\r\n+last";
  assert.equal(invoke(["--text-diff","--output","added",file,"-"],"a\nb\nc\n"+extra),extra);
  assert.equal(invoke(["--transform",JSON.stringify([{...spec,output:"added"}])],"a\n b\nc\n"),"C\n");
  assert.ok(mcp({text:original,steps:JSON.stringify([{...spec,output:"invalid"}])},"data_pipeline").isError);
  selectedPatch=picked.text;
  assert.equal(invoke(["--transform",JSON.stringify([{op:"text_diff",context:0,right:modified,hunks:"1,3"}])],original),selectedPatch);
  assert.equal(invoke(["--text-patch",file,"-"],selectedPatch),partial);
  assert.equal(invoke(["--text-patch",file,"-"],select("3").structuredContent.text),"a\nb\nc\nnew");
  assert.equal(invoke(["--text-patch",file,"-"],select("2").structuredContent.text),"a\nc\nold");
  for(const invalid of ["0","1,1","4","1,","bad"])assert.ok(select(invalid).isError);
  const appliedPartial=spawnSync("git",["apply","--unidiff-zero","-"],{cwd:dir,input:selectedPatch,encoding:"utf8"});
  assert.equal(appliedPartial.status,0,appliedPartial.stderr);
  assert.equal(fs.readFileSync(file,"utf8"),partial);
  assert.equal(invoke(["--text-patch","--reverse",file,"-"],selectedPatch),original);
  for(const sample of samples){
    const [left,right,n]=sample,context=String(n);
    fs.writeFileSync(path.join(dir,"text"),left);
    const args=["--text-diff","--context",context,path.join(dir,"text"),"-"];
    const result=JSON.parse(invoke([...args,"--json"],right));
    assert.deepEqual(mcp({left,right,context}).structuredContent,result);
    assert.equal(invoke(args,right),result.text);
    assert.equal(invoke([...args,"--output","merged"],right),right);
    assert.equal(invoke(["--text-patch",path.join(dir,"text"),"-"],result.text),right);
    const applied=mcp({text:left,patch:result.text},"text_patch");
    assert.deepEqual(applied.structuredContent,{text:right,added:result.added,removed:result.removed,hunks:result.hunks});
    assert.equal(fs.readFileSync(path.join(dir,"text"),"utf8"),left);
    if(result.text){
      const apply=spawnSync("git",["apply","--unidiff-zero","-"],{cwd:dir,encoding:"utf8",input:result.text});
      assert.equal(apply.status,0,apply.stderr);
    }
    assert.equal(fs.readFileSync(path.join(dir,"text"),"utf8"),right);
    const reverse=mcp({text:right,patch:result.text},"text_patch_reverse");
    assert.deepEqual(reverse.structuredContent,{text:left,added:result.removed,removed:result.added,hunks:result.hunks});
    assert.equal(invoke(["--text-patch","--reverse",path.join(dir,"text"),"-"],result.text),left);
    assert.equal(invoke(["--transform",JSON.stringify([{op:"text_patch",pointer:"/text",patch:{pointer:"/delta"},reverse:true}])],JSON.stringify({text:right,delta:result.text})),left);
    assert.equal(fs.readFileSync(path.join(dir,"text"),"utf8"),right);
    sample.push(result);
  }
  const mismatch=samples[0][3].text.replace("+新版","+不符合");
  fs.writeFileSync(path.join(dir,"text"),samples[0][1]);
  const rejected=spawnSync(binary,["--text-patch","--reverse",path.join(dir,"text"),"-"],{input:mismatch,encoding:"utf8"});
  assert.notEqual(rejected.status,0);
  assert.equal(rejected.stdout,"");
  assert.equal(mcp({text:samples[0][1],patch:mismatch},"text_patch_reverse").isError,true);
  const bad=samples[0][3].text.replace("-舊文","-不符合");
  fs.writeFileSync(path.join(dir,"text"),samples[0][0]);
  const failed=spawnSync(binary,["--text-patch",path.join(dir,"text"),"-"],{input:bad,encoding:"utf8"});
  assert.notEqual(failed.status,0);
  assert.equal(failed.stdout,"");
  assert.equal(mcp({text:samples[0][0],patch:bad},"text_patch").isError,true);
  assert.equal(mcp({left:"x".repeat(32769),right:"",context:"3"}).isError,true);
}finally{
  fs.unlinkSync(path.join(dir,"text"));
  fs.rmdirSync(dir);
}
(async()=>{
  for(const engine of [webkit,chromium]){
    const browser=await engine.launch({executablePath:engine===webkit?process.env.DIFF_WEBKIT_BIN:process.env.DIFF_CHROMIUM_BIN});
    try{
      for(const [locale,width] of [["zh-TW",920],["en",360],["ko",640],["ja",375]]){
        const page=await browser.newPage({locale,viewport:{width,height:640}});
        const errors=[];
        page.on("pageerror",err=>errors.push(err.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?pkg.view.script:pkg.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.addInitScript(()=>{
          Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.copied=text;return "OK";}}}}});
        });
        await page.goto("https://diff.test/");
        assert.equal(await page.title(),pkg.name[locale]);
        await page.fill("#left","name\t =  1  \n原文\nkeep\t text");
        await page.fill("#right","name = 1\n新版\nkeep text");
        await page.selectOption("#whitespace","collapse");
        await page.selectOption("#output","merged");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\nname\t =  1  \n新版\nkeep\t text");
        assert.equal(await page.inputValue("#right"),"name = 1\n新版\nkeep text");
        await page.selectOption("#output","patch");
        await page.fill("#left",beforeCase);
        await page.fill("#right",afterCase);
        await page.check("#ignoreCase");
        await page.selectOption("#output","merged");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+mergedCase);
        await page.uncheck("#ignoreCase");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+afterCase);
        await page.selectOption("#output","patch");
        await page.fill("#left",spaced);
        await page.fill("#right",reformatted);
        await page.selectOption("#whitespace","all");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+spacePatch);
        await page.selectOption("#whitespace","exact");
        await page.fill("#left",original);
        await page.fill("#right",modified);
        await page.selectOption("#context","0");
        await page.click("#compare");
        await page.click("#toggle");
        assert.ok(await page.isDisabled("#copy"));
        await page.check("#include");
        await page.selectOption("#output","removed");
        assert.ok(await page.isDisabled("#copy"));
        await page.selectOption("#output","patch");
        await page.click("#next");
        assert.ok(!await page.isChecked("#include"));
        await page.click("#next");
        await page.check("#include");
        assert.match(await page.textContent("#selected"),/2 \/ 3/);
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+selectedPatch);
        for(const [output,expected] of [["added","insert\nnew"],["removed","old"],["merged",partial]]){
          await page.selectOption("#output",output);
          await page.click("#copy");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+expected);
        }
        await page.selectOption("#output","patch");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#toggle");
        assert.match(await page.textContent("#selected"),/3 \/ 3/);
        await page.fill("#left","changed");
        assert.ok(await page.isHidden("#selection"));
        assert.ok(await page.isDisabled("#copy"));
        for(const [left,right,n,result] of samples.slice(0,locale==="zh-TW"?7:1)){
          await page.fill("#left",left);
          await page.fill("#right",right);
          await page.selectOption("#context",String(n));
          await page.press("#right","Control+Enter");
          assert.equal(await page.locator("img").count(),0);
          await page.click("#apply");
          await page.fill("#inputPatch",result.text);
          await page.click("#preview");
          assert.equal(await page.inputValue("#outputPatch"),right);
          assert.ok(await page.isEnabled("#accept"));
          await page.click("#accept");
          assert.equal(await page.inputValue("#right"),right);
          await page.fill("#left","待取代");
          await page.click("#apply");
          assert.equal(await page.inputValue("#direction"),"forward");
          await page.selectOption("#direction","reverse");
          await page.click("#preview");
          assert.equal(await page.inputValue("#outputPatch"),left);
          await page.selectOption("#direction","forward");
          assert.ok(await page.isDisabled("#accept"));
          assert.equal(await page.inputValue("#outputPatch"),"");
          await page.selectOption("#direction","reverse");
          await page.click("#preview");
          assert.ok(await page.evaluate(()=>{const d=document.querySelector("dialog");return d.scrollWidth<=d.clientWidth;}));
          await page.click("#accept");
          assert.equal(await page.inputValue("#left"),left);
          assert.equal(await page.inputValue("#right"),right);
          if(result.equal){assert.ok(await page.isDisabled("#copy"));continue;}
          if(result.hunks>1){
            await page.click("#next");
            assert.ok((await page.textContent("#status")).includes("2 / 2"));
            if(n===1 && locale==="zh-TW" && process.env.DIFF_CAPTURE && engine===webkit)
              await page.screenshot({path:process.env.DIFF_CAPTURE});
            await page.click("#prev");
          }
          if(result.coarse){
            assert.equal(await page.locator(".line").count(),200);
            await page.click("#more");
            assert.equal(await page.locator(".line").count(),400);
          }
          await page.click("#copy");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+result.text);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        await page.fill("#left",samples[0][0]);
        await page.fill("#right","保留");
        await page.click("#apply");
        await page.fill("#inputPatch",samples[0][3].text);
        await page.click("#preview");
        await page.fill("#inputPatch",samples[0][3].text.replace("-舊文","-不符合"));
        assert.ok(await page.isDisabled("#accept"));
        await page.click("#preview");
        assert.ok(await page.textContent("#notice"));
        assert.ok(await page.isDisabled("#accept"));
        assert.equal(await page.inputValue("#outputPatch"),"");
        await page.selectOption("#direction","reverse");
        await page.click("#preview");
        assert.ok(await page.isDisabled("#accept"));
        assert.ok(await page.textContent("#notice"));
        await page.click("#cancel");
        assert.equal(await page.inputValue("#left"),samples[0][0]);
        assert.equal(await page.inputValue("#right"),"保留");
        await page.click("#apply");
        await page.fill("#inputPatch",samples[0][3].text);
        await page.click("#preview");
        await page.click("#accept");
        assert.equal(await page.inputValue("#right"),samples[0][1]);
        await page.fill("#left","");
        await page.fill("#right","x".repeat(17000));
        await page.click("#compare");
        await page.click("#copy");
        assert.ok((await page.inputValue("#patch")).includes("+"+"x".repeat(17000)));
        await page.click("#swap");
        assert.equal((await page.inputValue("#left")).length,17000);
        await page.click("#clear");
        assert.equal(await page.inputValue("#left"),"");
        assert.ok(await page.isHidden("#patch"));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語系、切換區塊、複製與大量變更通過");
    }finally{await browser.close();}
  }
})().catch(error=>{console.error(error);process.exitCode=1;});
