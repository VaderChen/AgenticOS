"use strict";
// 內建子頁由封裝端提供靜態函式。只在第一次開啟該項時建立內容。
function dailyCalculators(pages){
 const lang=navigator.language.split("-")[0],locale=lang==="zh"?"zh-TW":lang;
 const title=({zh:"生活試算",ja:"暮らしの計算",ko:"생활 계산기"})[lang]||"Everyday Calculators";
 document.documentElement.lang=pages[0].labels[locale]?locale:"en";
 document.title=document.querySelector("nav span").textContent=title;
 const menu=document.getElementById("tool"),container=document.getElementById("pages");
 const mounted=new Map();
 let active;
 for(const page of pages)menu.add(new Option(page.labels[locale]||page.labels.en,page.id));
 function show(){
  const page=pages[menu.selectedIndex];
  if(!page||page===active)return;
  if(active){
   active.scroll=window.scrollY;
   mounted.get(active).hidden=true;
  }
  let host=mounted.get(page);
  if(!host){
   host=document.createElement("article");
   host.setAttribute("aria-label",menu.selectedOptions[0].textContent);
   container.append(host);
   const root=host.attachShadow({mode:"open"});
   const source=new DOMParser().parseFromString(page.html,"text/html");
   const style=source.querySelector("style");
   style.textContent=style.textContent.replaceAll(":root",":host");
   root.append(style,source.querySelector("main"));
   page.mount({
    documentElement:host,
    createElement:document.createElement.bind(document),
    querySelector:root.querySelector.bind(root),
    querySelectorAll:root.querySelectorAll.bind(root),
    getElementById:root.getElementById.bind(root),
    addEventListener:root.addEventListener.bind(root)
   });
   mounted.set(page,host);
  }
  active=page;
  host.hidden=false;
  window.scrollTo(0,page.scroll||0);
 }
 menu.onchange=show;
 show();
}
