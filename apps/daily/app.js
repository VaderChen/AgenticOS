"use strict";
// 內建子頁由封裝端提供靜態函式。只在第一次開啟該項時建立內容。
function dailyCalculators(pages,labels){
 const lang=navigator.language.split("-")[0],locale=lang==="zh"?"zh-TW":lang;
 const title=labels[locale]||labels.en;
 document.documentElement.lang=pages[0].labels[locale]?locale:"en";
 const menu=document.getElementById("tool"),container=document.getElementById("pages");
 menu.setAttribute("aria-label",title);
 const theme=document.getElementById("theme").content;
 const mounted=new Map();
 const bridge=window.webkit?.messageHandlers?.documentEditor;
 let titles=Promise.resolve();
 let active;
 for(const page of pages)menu.add(new Option(page.labels[locale]||page.labels.en,page.id));
 if(pages.some(page=>page.id===menu.dataset.initial))menu.value=menu.dataset.initial;
 function show(){
  const page=pages[menu.selectedIndex];
  if(!page||page===active)return;
  const refocus=document.activeElement===menu;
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
   const main=source.querySelector("main");
   // 選單留在外層文件，子頁的 select 查詢與事件不會誤用它。
   main.querySelector("header h1").after(document.createElement("slot"));
   root.append(style,theme.cloneNode(true),main);
   page.mount({
    documentElement:host,
    createDocumentFragment:document.createDocumentFragment.bind(document),
    createElement:document.createElement.bind(document),
    querySelector:root.querySelector.bind(root),
    querySelectorAll:root.querySelectorAll.bind(root),
    getElementById:root.getElementById.bind(root),
    addEventListener:root.addEventListener.bind(root)
   });
   // 明細可單獨捲動，鍵盤使用者不必移動整個視窗。
   for(const area of main.querySelectorAll(".scroll")){
    if(!area.querySelector("table"))continue;
    area.tabIndex=0;
    area.setAttribute("role","region");
    area.setAttribute("aria-label",area.closest("section")?.querySelector("h2")?.textContent||host.getAttribute("aria-label"));
   }
   mounted.set(page,host);
  }
  active=page;
  host.hidden=false;
  host.append(menu);
  menu.hidden=false;
  if(refocus)menu.focus({preventScroll:true});
  window.scrollTo(0,page.scroll||0);
  const label=menu.selectedOptions[0].textContent;
  document.title=title+" · "+label;
  if(bridge)titles=titles.then(()=>bridge.postMessage("page\n"+label)).catch(()=>{});
 }
 menu.onchange=show;
 show();
}
