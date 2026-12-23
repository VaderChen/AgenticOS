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
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(pkg.view)).digest("hex");
const routes=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(l=>l.startsWith(bundled.id+"\t"));
assert(routes.length && routes.every(l=>l.endsWith("\t"+digest)));
assert.equal(new Set(routes.map(l=>l.split("\t")[1])).size,routes.length);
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
  ["不變","不變",3],
  // 剛好用完編輯預算，並覆蓋只能新增或只能刪除的兩條邊界。
  ["a\n".repeat(512),"b\n".repeat(512),0],
  ["x\n","a\n".repeat(512)+"x\n"+"b\n".repeat(512),3],
  ["a\n".repeat(512)+"x\n"+"b\n".repeat(512),"x\n",3],
  ["a\r\n","a\n",3]
];
const original="a\nb\nc\nold",modified="insert\na\nc\nnew",partial="insert\na\nb\nc\nnew";
const changes=[
  {hunk:1,old_start:1,old_count:0,new_start:1,new_count:1},
  {hunk:2,old_start:2,old_count:1,new_start:3,new_count:0},
  {hunk:3,old_start:4,old_count:1,new_start:4,new_count:1}
];
const jsonl=items=>items.map(item=>JSON.stringify(item)+"\n").join("");
const leftInline="版本 = 1.0\n顏色 = 🟢\n伺服器 = prod\n😀設定 = 30 秒\n備註 = <b>\n";
const rightInline="版本 = 1.2\n顏色 = 🟡\n伺服器 = prod\n😀設定 = 300 秒\n備註 = <b>";
const span=(line,column,old_chars,new_chars,old_lf=true,new_lf=true)=>({
  hunk:1,old_start:line,old_count:1,new_start:line,new_count:1,column,old_chars,new_chars,old_lf,new_lf
});
const multiOld="😀甲共同乙尾",multiNew="😀AB共同丙尾";
const part=(old_column,new_column,old_chars,new_chars)=>({old_column,new_column,old_chars,new_chars});
const multiRecord={...span(1,2,4,5,false,false),segments:[part(2,2,1,2),part(5,6,1,1)],coarse:false};
const inlineExpected=jsonl([span(1,8,1,1),span(2,6,1,1),span(4,9,0,1),span(5,9,0,0,true,false)]);
const pickedRanges=jsonl([changes[0],changes[2]]);
const beforeCase="Äpfel\t 1\n舊版\nKeep",afterCase="äPFEL 1\n新版\nkeep",mergedCase="Äpfel\t 1\n新版\nKeep";
const spaced="  a \nb\nc d\n",reformatted="a\nB\ncd\n";
const byKind={insert:"insert\na\nb\nc\nold",delete:"a\nc\nold",replace:"a\nb\nc\nnew"};
const gitPath="docs/使用 說明.md",oldDoc="同一行\n原文\n",newDoc="同一行\n新版\n";
let gitPatch,selectedPatch,spacePatch;
const dir=fs.mkdtempSync(path.join(os.tmpdir(),"aos-text-diff-"));
try{
  const file=path.join(dir,"text");
  fs.writeFileSync(file,leftInline);
  const spans=["--text-diff","--output","spans",file,"-"];
  assert.equal(invoke(spans,rightInline),inlineExpected);
  const inlineSteps=JSON.stringify([{op:"text_diff",right:rightInline,output:"spans"}]);
  assert.equal(mcp({text:leftInline,steps:inlineSteps},"data_pipeline").structuredContent.text,inlineExpected);
  for(const [a,b,expected] of [
    ["😀xx🎵","😀y🎵",span(1,2,2,1,false,false)],
    ["a\n","a",span(1,2,0,0,true,false)],
    ["a\r\n","a\n",span(1,2,1,0)],
    ["a\n","b\nc\n",{hunk:1,old_start:1,old_count:1,new_start:1,new_count:2}],
    ["x\n".repeat(600),"y\n".repeat(600),{hunk:1,old_start:1,old_count:600,new_start:1,new_count:600}]
  ]){
    fs.writeFileSync(file,a);assert.equal(invoke(spans,b),jsonl([expected]));
  }
  const segments=["--text-diff","--output","segments",file,"-"];
  for(const [a,b,expected] of [
    [multiOld,multiNew,multiRecord],
    ["x共同","共同y",{...span(1,1,3,3,false,false),segments:[part(1,1,1,0),part(4,3,0,1)],coarse:false}],
    ["a\n","a",{...span(1,2,0,0,true,false),segments:[part(2,2,0,0)],coarse:false}],
    ["a","b\nc",{hunk:1,old_start:1,old_count:1,new_start:1,new_count:2}],
    ...[33,2049].map(n=>["a".repeat(n),"b".repeat(n),{...span(1,1,n,n,false,false),segments:[part(1,1,n,n)],coarse:true}])
  ]){
    fs.writeFileSync(file,a);
    assert.equal(invoke(segments,b),jsonl([expected]));
    const steps=JSON.stringify([{op:"text_diff",right:b,output:"segments"}]);
    assert.equal(mcp({text:a,steps},"data_pipeline").structuredContent.text,jsonl([expected]));
  }
  fs.writeFileSync(file,"A\n=\n"+multiOld);
  assert.equal(invoke(["--text-diff","--context","0","--hunks","2","--output","segments",file,"-"],"B\n=\n"+multiNew),
    jsonl([{...multiRecord,hunk:2,old_start:3,new_start:3}]));
  fs.writeFileSync(file,oldDoc);
  const args=["--text-diff","--patch-path",gitPath,file,"-"];
  gitPatch=invoke(args,newDoc);
  assert.ok(gitPatch.startsWith("--- a/"+gitPath+"\n+++ b/"+gitPath+"\n"));
  assert.equal(invoke(args,oldDoc),"");
  const steps=JSON.stringify([{op:"text_diff",right:newDoc,patch_path:gitPath}]);
  assert.equal(invoke(["--transform",steps],oldDoc),gitPatch);
  const pipeline={text:oldDoc,steps};
  assert.equal(JSON.parse(invoke(["--local-tool","data_pipeline"],JSON.stringify(pipeline))).text,gitPatch);
  assert.equal(mcp(pipeline,"data_pipeline").structuredContent.text,gitPatch);
  const target=path.join(dir,gitPath);
  fs.mkdirSync(path.dirname(target));
  try{
    fs.writeFileSync(target,oldDoc);
    for(const flags of [["--check"],[],["--reverse"]]){
      const applied=spawnSync("git",["apply",...flags,"-"],{cwd:dir,input:gitPatch,encoding:"utf8"});
      assert.equal(applied.status,0,applied.stderr);
      assert.equal(fs.readFileSync(target,"utf8"),flags.length?oldDoc:newDoc);
    }
  }finally{
    fs.unlinkSync(target);
    fs.rmdirSync(path.dirname(target));
  }
  for(const badPath of ["","/tmp/a","../a","a/./b","a//b","a/.Git/config","a\n+++ b/x","a\\b","C:/test","檔".repeat(342)]){
    const run=spawnSync(binary,["--text-diff","--patch-path",badPath,file,"-"],{input:newDoc,encoding:"utf8"});
    assert.notEqual(run.status,0);
    assert.equal(run.stdout,"");
  }
  for(const step of [{patch_path:"../a"},{patch_path:gitPath,output:"merged"}]){
    assert.equal(mcp({text:oldDoc,steps:JSON.stringify([{op:"text_diff",right:newDoc,...step}])},"data_pipeline").isError,true);
  }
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
  assert.ok(diff("a","b","tabs0").isError);
  assert.equal(diff(" \ta \n","a \n","leading").structuredContent.equal,true);
  assert.equal(diff(" a \n","a\n","leading").structuredContent.equal,false);
  for(const width of [2,4,8]){
    const mode="tabs"+width,pad=" ".repeat(width);
    const old=" \t標題\r\n"+pad+"\tx\n\ty\n";
    const revised=pad+"標題\n"+pad+pad+"x\n"+pad+" y\n";
    const merged=" \t標題\r\n"+pad+"\tx\n"+pad+" y\n";
    const patch=diff(old,revised,mode).structuredContent;
    assert.equal(patch.added,1);
    assert.equal(patch.removed,1);
    assert.equal(byCase(old,revised,mode),merged);
    assert.equal(diff("\tx\t",""+pad+"x"+pad,mode).structuredContent.equal,false);
    assert.equal(diff("\tx\ty",pad+"x y",mode).structuredContent.equal,false);
    assert.equal(diff("\tx",pad+"x\n",mode).structuredContent.equal,false);
    assert.equal(diff("\tx","　x",mode).structuredContent.equal,false);
    fs.writeFileSync(file,old);
    assert.equal(invoke(["--text-diff","--whitespace",mode,file,"-"],revised),patch.text);
    assert.equal(invoke(["--text-patch",file,"-"],patch.text),merged);
    fs.writeFileSync(file,merged);
    assert.equal(invoke(["--text-patch","--reverse",file,"-"],patch.text),old);
  }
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
  for(const context of ["0","3"]){
    const expected=jsonl(context==="0"?changes:changes.map(r=>({...r,hunk:1})));
    assert.equal(invoke(["--text-diff","--context",context,"--output","ranges",file,"-"],modified),expected);
    const result=mcp({left:original,right:modified,context},"text_diff_ranges").structuredContent;
    assert.equal(result.text,expected);
    assert.equal(result.hunks,context==="0"?3:1);
    assert(!JSON.stringify(result).includes("insert"));
  }
  assert.equal(invoke(["--text-diff","--context","0","--hunks","!1-3","--output","ranges",file,"-"],modified),"");
  assert.equal(invoke(["--text-diff","--output","ranges",file,"-"],original),"");
  const shift=JSON.stringify([{op:"text_diff",right:"header\na\nb\nc\nchanged",context:0,hunks:"2",output:"ranges"}]);
  assert.equal(invoke(["--transform",shift],original),jsonl([{hunk:2,old_start:4,old_count:1,new_start:5,new_count:1}]));
  const select=(hunks)=>mcp({left:original,right:modified,context:"0",hunks},"text_diff_select");
  const picked=JSON.parse(invoke(["--text-diff","--context","0","--hunks","3,1","--json",file,"-"],modified));
  for(const [i,[kind,expected]] of Object.entries(byKind).entries()){
    const hunks="kind:"+kind;
    const match=select(hunks).structuredContent;
    assert.deepEqual(match,select(String(i+1)).structuredContent);
    assert.equal(invoke(["--text-diff","--context","0","--hunks",hunks,"--output","merged",file,"-"],modified),expected);
    assert.equal(invoke(["--text-patch",file,"-"],match.text),expected);
    assert.equal(invoke(["--transform",JSON.stringify([{op:"text_diff",context:0,right:modified,hunks,output:"merged"}])],original),expected);
  }
  assert.deepEqual(select("!kind:delete").structuredContent,picked);
  for(const kind of ["kind:","kind:other","kind:Insert"])assert(select(kind).isError);
  const separated=hunks=>mcp({left:"a\nb\nc\n",right:"insert\na\nc\n",context:"1",hunks},"text_diff_select").structuredContent;
  assert.equal(separated("kind:replace").hunks,0);
  assert.equal(separated("kind:insert").hunks,1);
  assert.deepEqual(separated("kind:delete"),separated("kind:insert"));
  assert.deepEqual(select("1,3").structuredContent,picked);
  assert.deepEqual(select("added:n").structuredContent,picked);
  assert.deepEqual(select("new:1,4").structuredContent,picked);
  assert.deepEqual(select("!old:2").structuredContent,picked);
  assert.deepEqual(select("old:1-3").structuredContent,select("2").structuredContent);
  assert.equal(select("new:2-3").structuredContent.hunks,0);
  assert.equal(select("old:1").structuredContent.hunks,0);
  for(const bad of ["old:0","new:5","new:1-2,2","old:3-2","old:!2","new:","!new:!1"])
    assert(select(bad).isError,bad);
  assert.equal(invoke(["--text-diff","--context","0","--hunks","new:1,4","--output","merged",file,"-"],modified),partial);
  assert.equal(invoke(["--transform",shift.replace('"hunks":"2"','"hunks":"new:5"')],original),
    jsonl([{hunk:2,old_start:4,old_count:1,new_start:5,new_count:1}]));
  const multiLine={left:"a\nb\nc\nd",right:"a\nB\nC\nd",context:"1"};
  for(const hunks of ["!old:2","!new:3","old:1","new:4"])
    assert.equal(mcp({...multiLine,hunks},"text_diff_select").structuredContent.hunks,0);
  assert.equal(mcp({...multiLine,hunks:"new:2"},"text_diff_select").structuredContent.added,2);
  assert.deepEqual(select("!removed:b").structuredContent,picked);
  assert.deepEqual(select("changed:old").structuredContent,select("3").structuredContent);
  assert.equal(select("added:old").structuredContent.hunks,0);
  assert.equal(select("added:NEW").structuredContent.hunks,0);
  for(const invalid of ["added:","changed:a\nb","other:new"])
    assert(select(invalid).isError);
  const grouped=(hunks)=>mcp({left:"前文\n舊\n後文",right:"前文\n標題: 甲\n後文",context:"1",hunks},"text_diff_select");
  assert.equal(grouped("changed:前文").structuredContent.hunks,0);
  assert.equal(grouped("added:標題: 甲").structuredContent.hunks,1);
  assert.equal(invoke(["--text-diff","--context","0","--hunks","added:n","--output","merged",file,"-"],modified),partial);
  assert.equal(invoke(["--transform",JSON.stringify([{op:"text_diff",context:0,right:modified,hunks:"!removed:b",output:"merged"}])],original),partial);
  assert.deepEqual(select("!2").structuredContent,picked);
  assert.deepEqual(select(" 3 , 1 - 2 ").structuredContent,select("1,2,3").structuredContent);
  assert.deepEqual(select("!1-2").structuredContent,select("3").structuredContent);
  const empty=select("!1-3").structuredContent;
  assert.equal(empty.hunks,0);
  assert.equal(empty.equal,false);
  assert.equal(empty.text,"");
  assert.equal(invoke(["--text-diff","--context","0","--hunks","!1-3","--output","merged",file,"-"],modified),original);
  const rangeSteps=JSON.stringify([{op:"text_diff",context:0,right:modified,hunks:"!2",output:"merged"}]);
  assert.equal(mcp({text:original,steps:rangeSteps},"data_pipeline").structuredContent.text,partial);
  assert.equal(invoke(["--transform",rangeSteps],original),partial);
  assert.equal(picked.hunks,2);
  assert.equal(picked.added,2);
  assert.equal(picked.removed,1);
  for(const [output,expected] of [["added","insert\nnew"],["removed","old"],["merged",partial],["ranges",pickedRanges]]){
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
  for(const invalid of ["0","1,1","4","1,","bad","1-2,2-3","3-1","!","!0","1,!3","1--2","1-9999999999999999999999"])assert.ok(select(invalid).isError);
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
        await page.fill("#left",multiOld);
        await page.fill("#right",multiNew);
        await page.click("#compare");
        assert.deepEqual(await page.locator(".remove mark").allTextContents(),["甲","乙"]);
        assert.deepEqual(await page.locator(".add mark").allTextContents(),["AB","丙"]);
        await page.selectOption("#output","segments");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+jsonl([multiRecord]));
        await page.fill("#left",leftInline);
        await page.fill("#right",rightInline);
        await page.click("#compare");
        assert.deepEqual(await page.locator(".remove mark").allTextContents(),["0","🟢","",""]);
        assert.deepEqual(await page.locator(".add mark").allTextContents(),["2","🟡","0",""]);
        assert.equal(await page.locator(".line b").count(),0);
        await page.selectOption("#output","spans");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+inlineExpected);
        if(locale==="zh-TW"&&engine===chromium&&process.env.INLINE_SCREEN)
          await page.screenshot({path:process.env.INLINE_SCREEN,fullPage:true});
        await page.selectOption("#output","patch");
        await page.fill("#left",oldDoc);
        await page.fill("#right",newDoc);
        await page.click("#compare");
        await page.fill("#patchPath",gitPath);
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+gitPatch);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.fill("#patchPath","../x");
        assert.ok(await page.isVisible("#pathError") && await page.isDisabled("#copy"));
        await page.selectOption("#output","merged");
        assert.ok(await page.isHidden("#patchPath") && await page.isEnabled("#copy"));
        await page.selectOption("#output","patch");
        assert.ok(await page.isDisabled("#copy"));
        await page.click("#clear");
        assert.equal(await page.inputValue("#patchPath"),"");
        assert.ok(await page.isHidden("#pathError"));
        await page.fill("#left"," \t標題\n\tx\n");
        await page.selectOption("#output","merged");
        for(const width of [2,4,8]){
          const pad=" ".repeat(width);
          await page.fill("#right",pad+"標題\n"+pad+" x\n");
          await page.selectOption("#whitespace","tabs"+width);
          await page.click("#copy");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n \t標題\n"+pad+" x\n");
          assert.equal(await page.$eval("#left",el=>getComputedStyle(el).tabSize),String(width));
          assert.equal(await page.$eval("pre",el=>getComputedStyle(el).tabSize),String(width));
        }
        await page.selectOption("#whitespace","leading");
        assert.equal(await page.$eval("#left",el=>getComputedStyle(el).tabSize),"4");
        assert.ok(await page.isDisabled("#copy"));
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
        assert.equal(await page.inputValue("#hunks"),"1-3");
        await page.selectOption("#output","merged");
        for(const [kind,expected] of Object.entries(byKind)){
          await page.selectOption("#scope",kind);
          assert(await page.isHidden("#hunks"));
          assert.match(await page.textContent("#selected"),/1 \/ 3/);
          await page.click("#copy");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+expected);
        }
        if(process.env.KIND_SCREEN&&locale==="zh-TW"&&engine===chromium)
          await page.screenshot({path:process.env.KIND_SCREEN,fullPage:true});
        await page.press("#scope","Escape");
        assert.equal(await page.inputValue("#hunks"),"3");
        await page.selectOption("#output","patch");
        await page.selectOption("#scope","new");
        await page.fill("#hunks","1,4");
        assert.match(await page.textContent("#selected"),/2 \/ 3/);
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+selectedPatch);
        await page.selectOption("#scope","old");
        assert.equal(await page.inputValue("#hunks"),"");
        await page.fill("#hunks","!2");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+selectedPatch);
        await page.fill("#hunks","1");
        assert(await page.isHidden("article") && await page.isDisabled("#copy"));
        for(const bad of ["0","5","1-2,2","!","!!2","4-1"]){
          await page.fill("#hunks",bad);
          assert(await page.isVisible("#rangeError") && await page.isDisabled("#copy"));
        }
        await page.selectOption("#scope","new");
        assert.equal(await page.inputValue("#hunks"),"1,4");
        assert(!await page.isDisabled("#copy"));
        await page.press("#hunks","Escape");
        assert.equal(await page.inputValue("#hunks"),"1,3");
        await page.selectOption("#scope","added");
        await page.fill("#hunks","n");
        assert.match(await page.textContent("#selected"),/2 \/ 3/);
        await page.click("#next");
        assert.match(await page.textContent("#status"),/3 \/ 3/);
        assert(await page.isDisabled("#next"));
        await page.click("#prev");
        assert.match(await page.textContent("#status"),/1 \/ 3/);
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+selectedPatch);
        await page.fill("#hunks","old");
        assert(await page.isDisabled("#copy") && await page.isHidden("article"));
        await page.selectOption("#scope","removed");
        assert(await page.isVisible("article"));
        assert.match(await page.textContent("#status"),/3 \/ 3/);
        await page.press("#hunks","Escape");
        assert.equal(await page.inputValue("#hunks"),"3");
        assert.equal(await page.inputValue("#scope"),"ranges");
        await page.click("#compare");
        await page.fill("#hunks","1-2");
        await page.click("#invert");
        assert.equal(await page.inputValue("#hunks"),"3");
        await page.fill("#hunks","!2");
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+selectedPatch);
        for(const bad of ["!2-4","1-2,2","2-1","!","1-"]){
          await page.fill("#hunks",bad);
          assert(await page.isDisabled("#copy"));
          assert(await page.isVisible("#rangeError"));
        }
        await page.press("#hunks","Escape");
        assert.equal(await page.inputValue("#hunks"),"1,3");
        assert(await page.isEnabled("#copy"));
        await page.fill("#hunks","!1-3");
        assert(await page.isDisabled("#copy"));
        await page.click("#invert");
        assert.equal(await page.inputValue("#hunks"),"1-3");
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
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
        for(const [output,expected] of [["added","insert\nnew"],["removed","old"],["merged",partial],["ranges",pickedRanges]]){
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
        // textarea 會正規化 CRLF，該案例只走前面的 CLI 與 MCP 驗證。
        for(const [left,right,n,result] of samples.slice(0,locale==="zh-TW"?-1:1)){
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
