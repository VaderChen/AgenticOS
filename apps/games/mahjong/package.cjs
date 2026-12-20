const fs=require('node:fs')
process.chdir(__dirname)
const read=file=>fs.readFileSync(file,'utf8')
const html=read('index.html').replace('/* 牌面 */',()=>require('./faces.cjs')).replace(/url\(([\w-]+\.webp)\)/g,(_,f)=>'url(data:image/webp;base64,'+fs.readFileSync(f).toString('base64')+')')
const script='(()=>{\n'+read('rules.js')+'\n'+read('story.js')+'\n'+read('reactions.js')+'\n'+read('app.js')+'\n})()'
const manifest={...JSON.parse(read('manifest.json')),view:{type:'web',html,script}}
fs.writeFileSync('../../mahjong.aosapp',JSON.stringify(manifest,null,2)+'\n')
const out='../../../build/mahjong/全民打麻將'
fs.mkdirSync('../../../build/mahjong',{recursive:true})
fs.writeFileSync(out+'.html',html.replace(' src="/app.js">',()=> '>'+script))

// 僅在要求輸出圖鑑時使用瀏覽器。從打包後的單檔直接擷取，以免維護另一套牌面。
async function exportSheet(){
 const {pathToFileURL}=require('node:url')
 const browser=await require('playwright-core').chromium.launch()
 try{
  const page=await browser.newPage({viewport:{width:2200,height:1480},deviceScaleFactor:2,offline:true})
  await page.goto(pathToFileURL(out+'.html').href+'#tiles')
  const sheet=page.locator('.atlasSheet')
  const faces=await sheet.evaluate(async el=>{
   el.querySelector(':checked').checked=false
   const urls=new Set([...el.querySelectorAll('.print,.motif')].map(p=>getComputedStyle(p).backgroundImage.slice(5,-2)))
   await Promise.all([...urls].map(url=>{const img=new Image();img.src=url;return img.decode()}))
   await document.fonts.ready
   return [...el.querySelectorAll('.tile')].map(t=>t.title)
  })
  if(faces.length!==42||new Set(faces).size!==42)throw Error('全牌圖鑑須有 42 種牌')
  // 以完整像素作為邊界，避免連同周圍的金框和圓角一起輸出。
  await sheet.evaluate(el=>el.closest('dialog').style.borderRadius='0')
  const box=await sheet.boundingBox()
  const clip={x:Math.ceil(box.x),y:Math.ceil(box.y),width:Math.floor(box.width)-1,height:Math.floor(box.height)-1}
  for(const [suffix,scale] of [['','css'],['-2x','device']]){
   const path=out+'-全牌'+suffix+'.png'
   await page.screenshot({path,scale,clip})
   console.log(path)
  }
 }finally{await browser.close()}
}
if(process.argv.includes('--sheet'))exportSheet().catch(e=>{console.error(e);process.exitCode=1})
