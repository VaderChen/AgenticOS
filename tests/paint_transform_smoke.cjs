// 以不對稱色塊驗證裁切、順時針旋轉、鏡射及跨尺寸的復原。
const {webkit,chromium}=require("playwright");
const assert=require("node:assert/strict"),fs=require("node:fs");
const read=p=>fs.readFileSync(p,"utf8");
async function check(browser,locale){
  const page=await browser.newPage({locale,viewport:{width:375,height:640}});
  const errors=[];
  page.on("pageerror",e=>errors.push(e.message));
  await page.setContent(read("apps/paint/index.html").replace('<script src="/app.js"></script>',""));
  await page.addStyleTag({content:read("linux/webview/controls.css")});
  await page.addScriptTag({content:read("apps/paint/paint.js")});
  await page.addScriptTag({content:read("linux/webview/controls.js")});
  await page.evaluate(()=>{
    const c=document.getElementById("canvas").getContext("2d");
    for(let i=0;i<6;i++){
      c.fillStyle="rgb("+((i+1)*30)+",0,0)";
      c.fillRect(1+i%3,1+Math.floor(i/3),1,1);
    }
  });
  const state=()=>page.evaluate(()=>{
    const c=document.getElementById("canvas");
    const pixels=c.getContext("2d").getImageData(0,0,c.width,c.height).data;
    return [c.width,c.height,...Array.from(pixels.slice(0,24)).filter((_,i)=>i%4===0)];
  });
  const original=await state();
  await page.click("#transform");
  assert(await page.evaluate(()=>document.querySelector("#adjust").scrollWidth<=document.querySelector("#adjust").clientWidth));
  await page.selectOption("#aspect","1:1");
  assert.equal(await page.inputValue("#left"),"160");
  assert.equal(await page.inputValue("#crop-w"),"640");
  assert(await page.locator("#crop-h").evaluate(n=>n.readOnly));
  await page.selectOption("#anchor","5");
  assert.equal(await page.inputValue("#left"),"320");
  const box=await page.locator("#overview").boundingBox();
  await page.mouse.move(box.x+box.width*.7,box.y+box.height/2);
  await page.mouse.down();
  await page.mouse.move(box.x+box.width*.15,box.y+box.height/2,{steps:4});
  await page.mouse.up();
  assert.equal(await page.inputValue("#left"),"0");
  assert.equal(await page.inputValue("#anchor"),"custom");
  await page.selectOption("#aspect","16:9");
  assert.equal(await page.inputValue("#top"),"50");
  assert.equal(await page.innerText("#result-size"),"960 × 540 px");
  await page.selectOption("#anchor","7");
  assert.equal(await page.inputValue("#top"),"100");
  await page.click("#dismiss");
  assert.deepEqual(await state(),original);
  await page.click("#transform");
  assert.equal(await page.inputValue("#aspect"),"custom");
  await page.fill("#left","1");await page.fill("#top","1");
  assert(await page.isDisabled("#apply"));
  await page.fill("#crop-w","3");await page.fill("#crop-h","2");
  await page.selectOption("#rotation",{index:1});
  await page.selectOption("#flip",{index:1});
  assert.equal(await page.innerText("#result-size"),"2 × 3 px");
  await page.click("#apply");
  const expected=[2,3,30,120,60,150,90,180];
  assert.deepEqual(await state(),expected);
  await page.click("#undo");assert.deepEqual(await state(),original);
  await page.click("#redo");assert.deepEqual(await state(),expected);
  await page.click("#transform");await page.fill("#scale","50");await page.click("#apply");
  assert.deepEqual((await state()).slice(0,2),[1,2]);
  await page.click("#undo");assert.deepEqual(await state(),expected);
  await page.click("#transform");await page.click("#dismiss");
  assert.deepEqual(await state(),expected);
  await page.click("#transform");
  assert(await page.locator('#aspect option[value="16:9"]').evaluate(n=>n.disabled));
  await page.selectOption("#aspect","1:1");
  await page.selectOption("#anchor","7");
  await page.click("#apply");
  assert.deepEqual(await state(),[2,2,60,150,90,180]);
  await page.click("#undo");assert.deepEqual(await state(),expected);
  const pixel=id=>page.evaluate(id=>Array.from(document.getElementById(id).getContext("2d").getImageData(0,0,1,1).data),id);
  await page.click("#transform");
  await page.click("#tone summary");
  const tune=async(id,value)=>page.locator("#"+id).evaluate((el,value)=>{
    el.value=value;el.dispatchEvent(new Event("input",{bubbles:true}));
  },value);
  await tune("saturation",-100);
  assert.deepEqual(await pixel("sample"),[9,9,9,255]);
  await page.click("#reset-tone");
  assert.deepEqual(await pixel("sample"),[30,0,0,255]);
  assert(await page.isDisabled("#reset-tone"));
  await tune("contrast",-50);await tune("brightness",10);await tune("saturation",100);
  assert.deepEqual(await pixel("sample"),[116,86,86,255]);
  assert(await page.evaluate(()=>document.querySelector("#adjust").scrollWidth<=document.querySelector("#adjust").clientWidth));
  await page.selectOption("#filter","invert");
  assert.deepEqual(await pixel("sample"),[139,169,169,255]);
  assert.deepEqual(await state(),expected);
  await page.click("#apply");
  assert.deepEqual(await pixel("canvas"),[139,169,169,255]);
  await page.click("#undo");assert.deepEqual(await state(),expected);
  await page.click("#transform");
  await page.click("#tone summary");
  await page.locator("#brightness").press("End");
  assert.deepEqual(await pixel("sample"),[255,255,255,255]);
  await page.click("#apply");
  assert.deepEqual(await pixel("canvas"),[255,255,255,255]);
  await page.click("#undo");assert.deepEqual(await state(),expected);
  for(const [filter,strength,rgb] of [["grayscale",100,[9,9,9]],["sepia",100,[12,10,8]],["invert",50,[128,128,128]]]){
    await page.click("#transform");
    assert(await page.isDisabled("#strength"));
    await page.selectOption("#filter",filter);
    await page.fill("#strength","101");
    assert(await page.isDisabled("#apply"));
    await page.fill("#strength",String(strength));
    assert.deepEqual(await pixel("sample"),[...rgb,255]);
    assert.deepEqual(await state(),expected);
    await page.click("#apply");
    assert.deepEqual(await pixel("canvas"),[...rgb,255]);
    await page.click("#undo");assert.deepEqual(await state(),expected);
    await page.click("#redo");assert.deepEqual(await pixel("canvas"),[...rgb,255]);
    await page.click("#undo");
  }
  await page.click("#transform");
  await page.selectOption("#filter","invert");
  await page.click("#dismiss");
  assert.deepEqual(await state(),expected);
  assert.deepEqual(errors,[]);
  await page.close();
}
(async()=>{
  for(const type of [webkit,chromium]){
    const browser=await type.launch(type===webkit?{executablePath:process.env.PAINT_WEBKIT_BIN}:{});
    try{for(const locale of ["zh-TW","en","ja","ko"]){await check(browser,locale);console.log(type.name(),locale,"通過");}}
    finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
