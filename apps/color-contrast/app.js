"use strict";
(()=>{
  const lang=navigator.language.split("-")[0];
  const labels={
    en:"Color Contrast|Swap|Reset|Foreground|Background|Normal|Large|Pass|Fail|Copy CSS|Copied|Select and copy the CSS below|Use 3 or 6 hex digits|Sample text|The quick brown fox",
    zh:"色彩對比|對調|重設|前景色|背景色|一般文字|大字|通過|未達標|複製 CSS|已複製|請手動複製選取的 CSS|請輸入三或六位十六進位色碼|文字預覽|清晨的陽光穿過窗戶",
    ja:"色のコントラスト|入れ替え|リセット|文字色|背景色|通常の文字|大きな文字|合格|未達|CSS をコピー|コピーしました|選択した CSS をコピーしてください|3 桁または 6 桁の 16 進数を入力してください|文字の見本|朝の光が窓から差し込む",
    ko:"색상 대비|바꾸기|초기화|글자색|배경색|일반 글자|큰 글자|통과|미달|CSS 복사|복사됨|선택한 CSS를 복사하세요|16진수 3자리 또는 6자리를 입력하세요|글자 미리보기|아침 햇살이 창문을 비춥니다"
  };
  const t=(labels[lang]||labels.en).split("|"), $=id=>document.getElementById(id);
  document.documentElement.lang=lang==="zh"?"zh-TW":Object.hasOwn(labels,lang)?lang:"en";
  document.title=document.querySelector("h1").textContent=t[0];
  for(const [id,i] of Object.entries({swap:1,reset:2,normal:5,large:6,copy:9,sample:13,caption:14}))$(id).textContent=t[i];
  const hex=rgb=>"#"+rgb.map(n=>n.toString(16).padStart(2,"0")).join("").toUpperCase();
  const panels=["foreground","background"].map((id,i)=>{
    const panel=document.createElement("article");
    const title=document.createElement("strong"),entry=document.createElement("div");
    title.textContent=t[3+i];
    entry.className="entry";
    const swatch=document.createElement("span"),input=document.createElement("input");
    swatch.className="swatch";
    input.id=id;input.className="hex";input.spellcheck=false;
    input.setAttribute("aria-label",title.textContent+" HEX");
    entry.append(swatch,input);
    panel.append(title,entry);
    const sliders=[..."RGB"].map(channel=>{
      const label=document.createElement("label"),slider=document.createElement("input"),out=document.createElement("output");
      slider.type="range";slider.min=0;slider.max=255;
      slider.setAttribute("aria-label",title.textContent+" "+channel);
      slider.oninput=()=>{
        input.value=hex(sliders.map(s=>s.valueAsNumber));
        render();
      };
      label.append(channel,slider,out);panel.append(label);
      return slider;
    });
    document.querySelector(".colors").append(panel);
    input.oninput=render;
    return {input,swatch,sliders};
  });
  function read({input,swatch,sliders}){
    let s=input.value.trim().replace(/^#/,"");
    const valid=/^(?:[a-f0-9]{3}|[a-f0-9]{6})$/i.test(s);
    input.setAttribute("aria-invalid",String(!valid));
    swatch.style.backgroundColor=valid?"#"+s:"";
    if(!valid)return null;
    if(s.length===3)s=[...s].map(c=>c+c).join("");
    return sliders.map((slider,i)=>{
      const n=parseInt(s.slice(i*2,i*2+2),16);
      slider.value=n;slider.nextElementSibling.value=n;
      return n;
    });
  }
  function light(rgb){
    const [r,g,b]=rgb.map(n=>n/255).map(x=>x<=.04045?x/12.92:((x+.055)/1.055)**2.4);
    return .2126*r+.7152*g+.0722*b;
  }
  let generation=0;
  function render(){
    ++generation;
    const [fg,bg]=panels.map(read),ok=!!(fg&&bg);
    $("status").textContent=ok?"":t[12];
    $("copy").disabled=!ok;
    $("css").value=ok?"color: "+hex(fg)+"; background-color: "+hex(bg)+";":"";
    $("preview").style.cssText=$("css").value;
    $("preview").style.visibility=ok?"visible":"hidden";
    const a=ok?light(fg):0,b=ok?light(bg):0;
    const ratio=(Math.max(a,b)+.05)/(Math.min(a,b)+.05);
    $("ratio").textContent=ok?(Math.floor(ratio*1000)/1000)+" : 1":"—";
    document.querySelectorAll("td").forEach((cell,i)=>{
      const pass=ratio>=[4.5,7,3,4.5][i];
      cell.textContent=ok?t[pass?7:8]:"—";
      cell.dataset.pass=ok?String(pass):"";
    });
  }
  $("swap").onclick=()=>{
    const [a,b]=panels.map(p=>p.input);
    [a.value,b.value]=[b.value,a.value];render();
  };
  $("reset").onclick=()=>{
    $("foreground").value="#1556A5";$("background").value="#FFFFFF";render();
  };
  $("copy").onclick=async()=>{
    const id=++generation,css=$("css").value;
    try{
      const host=window.webkit?.messageHandlers?.documentEditor;
      if(host){
        if(await host.postMessage("clip\n"+css)!=="OK")throw Error();
      }else await navigator.clipboard.writeText(css);
      if(id===generation)$("status").textContent=t[10];
    }catch{
      if(id===generation){$("css").select();$("status").textContent=t[11];}
    }
  };
  $("reset").click();
})();
