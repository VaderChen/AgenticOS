"use strict";
(()=>{
  const lang=navigator.language.split("-")[0];
  const labels={
    zh:"檔案權限計算器|重設|八進位|權限符號 / ls -l|讀取|寫入|執行|特殊位元|擁有者|群組|其他人|新建時的權限預覽，僅供換算|檔案|目錄|複製|已複製|請手動複製|請輸入三或四位八進位數字|請輸入九個權限符號，例如 rwxr-xr-x|請輸入 000 至 777 的八進位遮罩",
    en:"File Permissions|Reset|Octal|Symbolic / ls -l|Read|Write|Execute|Special|Owner|Group|Others|Preview only, no files changed|File|Directory|Copy|Copied|Copy manually|Enter 3 or 4 octal digits|Use 9 symbols, e.g. rwxr-xr-x|Enter an octal mask from 000 to 777",
    ja:"ファイル権限|リセット|8進数|記号 / ls -l|読取|書込|実行|特殊|所有者|グループ|その他|新規作成時のプレビューのみ|ファイル|ディレクトリ|コピー|コピーしました|手動でコピーしてください|8進数を3桁か4桁で入力してください|記号を9文字で入力してください（例 rwxr-xr-x）|000〜777 の8進数を入力してください",
    ko:"파일 권한|초기화|8진수|기호 / ls -l|읽기|쓰기|실행|특수|소유자|그룹|기타|생성 시 권한 미리 보기 전용|파일|디렉터리|복사|복사됨|직접 복사하세요|8진수 3자리 또는 4자리를 입력하세요|기호 9개를 입력하세요 (예 rwxr-xr-x)|000~777 사이의 8진수를 입력하세요"
  };
  const t=(labels[lang]||labels.en).split("|"), $=id=>document.getElementById(id);
  document.title=t[0];
  document.documentElement.lang=labels[lang]?lang:"en";
  document.querySelectorAll("[data-t]").forEach(el=>el.textContent=t[el.dataset.t]);
  const fields=[$("octal"),$("symbolic")], boxes=[], presets=[];
  const oct=n=>n.toString(8).padStart(4,"0");
  function symbols(n){
    return Array.from("rwxrwxrwx",(letter,i)=>{
      const on=n&(0o400>>i);
      if(i%3===2 && (n&(0o4000>>Math.floor(i/3)))){
        const special=i===8?"t":"s";
        return on?special:special.toUpperCase();
      }
      return on?letter:"-";
    }).join("");
  }
  fields[1].placeholder="rwxr-xr-x / ls -l";
  function parse(s){
    if(/^[-dlbcps].{9}[+@.]?$/.test(s))s=s.slice(1,10);
    if(!/^[r-][w-][xsS-][r-][w-][xsS-][r-][w-][xtT-]$/.test(s))return null;
    let n=0;
    Array.from(s).forEach((c,i)=>{
      if(/[a-z]/.test(c))n|=0o400>>i;
      if(/[sStT]/.test(c))n|=0o4000>>Math.floor(i/3);
    });
    return n;
  }
  const [custom,removed]=({
    zh:["目前選擇","移除位元"],en:["Selected","Bits removed"],
    ja:["選択中","除外ビット"],ko:["선택한 권한","제거된 비트"]
  })[lang]||["Selected","Bits removed"];
  $("custom").textContent=custom;
  const [label,remember,clear,added,lost,same,invalid]=({
    zh:"比較基準|使用目前權限|清除|新增|移除|權限相同|請輸入八進位或權限符號",
    en:"Compare against|Use current mode|Clear|Added|Removed|No changes|Enter octal or symbolic permissions",
    ja:"比較元|現在の権限を使用|クリア|追加|削除|変更なし|8進数または権限記号を入力してください",
    ko:"비교 기준|현재 권한 사용|지우기|추가|제거|변경 없음|8진수 또는 권한 기호를 입력하세요"
  }[lang]||"Compare against|Use current mode|Clear|Added|Removed|No changes|Enter octal or symbolic permissions").split("|");
  const base=$("baseline"),diff=$("diff");
  $("baseline-label").textContent=label;
  $("remember").textContent=remember;
  $("clear-base").textContent=clear;
  let selected=null;
  function compare(){
    const s=base.value.trim(),before=/^[0-7]{3,4}$/.test(s)?parseInt(s,8):parse(s);
    $("remember").disabled=selected===null;
    $("clear-base").disabled=!base.value;
    base.setAttribute("aria-invalid",String(!!s && before===null));
    diff.replaceChildren();
    if(!s)return;
    if(before===null){diff.textContent=invalid;return;}
    if(selected===null)return;
    if(selected===before){diff.textContent=same;return;}
    for(const [name,bits] of [[added,selected&~before],[lost,before&~selected]]){
      if(!bits)continue;
      const line=document.createElement("div"),detail=document.createElement("small");
      line.textContent=name+" · "+oct(bits)+"  "+symbols(bits);
      detail.textContent=boxes.filter(([,bit])=>bits&bit).map(([box])=>box.getAttribute("aria-label")).join(" · ");
      line.append(detail);
      diff.append(line);
    }
  }
  const expression=$("expression");
  const [heading,previewLabel,hint,syntax]=({
    zh:"chmod 預覽|預覽|依比較基準計算，留白時取目前權限。目錄請貼上 d 開頭的權限。只預覽，不修改檔案。|請指定對象和操作，例如 u+x,g=u,o=",
    en:"chmod preview|Preview|Uses the baseline or current mode if blank. For directories, paste a mode starting with d. No files are changed.|Specify a class and action, e.g. u+x,g=u,o=",
    ja:"chmod プレビュー|プレビュー|比較元が空なら現在の権限を使用。ディレクトリは d で始まる権限を入力。ファイルは変更しません。|対象と操作を指定してください。例 u+x,g=u,o=",
    ko:"chmod 미리보기|미리보기|비교 기준이 비어 있으면 현재 권한을 사용합니다. 폴더는 d로 시작하는 권한을 입력하세요. 파일은 변경되지 않습니다.|대상과 작업을 지정하세요. 예 u+x,g=u,o="
  })[labels[lang]?lang:"en"].split("|");
  document.querySelector("#relative summary").textContent=heading;
  expression.setAttribute("aria-label",heading);
  $("relative-hint").textContent=hint;
  $("preview-mode").textContent=previewLabel;
  function relative(mode,directory,text){
    if(text.length>256)return null;
    for(const clause of text.split(",")){
      const match=/^([ugoa]+)([+=-])([rwxXst]*|[ugo])$/.exec(clause);
      if(!match)return null;
      const [,who,op,value]=match;
      const mask=[...who].reduce((m,c)=>m|({u:0o4700,g:0o2070,o:0o1007,a:0o7777})[c],0);
      if((!value&&op!=="=")||(value.includes("s")&&!(mask&0o6000))||(value.includes("t")&&!(mask&0o1000)))return null;
      const flags={r:0o444,w:0o222,x:0o111,X:directory||(mode&0o111)?0o111:0,s:0o6000,t:0o1000};
      const bits=mask&(/^[ugo]$/.test(value)?((mode>>({u:6,g:3,o:0})[value])&7)*0o111:
        [...value].reduce((n,c)=>n|flags[c],0));
      mode=op==="+"?mode|bits:op==="-"?mode&~bits:(mode&~mask)|bits;
    }
    return mode;
  }
  function expressionError(message=""){
    expression.setAttribute("aria-invalid",String(!!message));
    $("relative-error").textContent=message;
  }
  expression.oninput=()=>expressionError();
  expression.onkeydown=e=>{
    if(e.key==="Enter"&&!e.isComposing)$("preview-mode").click();
  };
  $("preview-mode").onclick=()=>{
    const source=base.value.trim()||fields[1].value.trim();
    const mode=/^[0-7]{3,4}$/.test(source)?parseInt(source,8):parse(source);
    if(mode===null){expressionError(invalid);return;}
    const next=relative(mode,source.startsWith("d"),expression.value.trim());
    if(next===null){expressionError(syntax);return;}
    if(!base.value.trim())base.value=source.startsWith("d")?source:oct(mode);
    show(next);
  };
  base.oninput=()=>{expressionError();compare();};
  $("remember").onclick=()=>{base.value=oct(selected);compare();};
  $("clear-base").onclick=()=>{base.value="";compare();};
  function show(n,source){
    expressionError();
    selected=n;
    compare();
    $("requested").textContent=n===null?"—":oct(n);
    preview();
    const valid=n!==null;
    fields.forEach((input,i)=>{
      if(input!==source)input.value=valid?(i?symbols(n):oct(n)):"";
      input.setAttribute("aria-invalid",String(!valid&&source===input));
      input.nextElementSibling.disabled=!valid;
    });
    $("status").textContent=valid?"":t[source===fields[0]?17:18];
    for(const [box,bit] of boxes){
      box.checked=valid&&!!(n&bit);
      box.disabled=!valid;
    }
    for(const button of presets)button.setAttribute("aria-pressed",String(valid&&button.textContent===oct(n)));
  }
  for(let r=0;r<3;r++){
    const row=$("matrix").insertRow(), heading=document.createElement("th");
    heading.textContent=t[8+r];heading.scope="row";row.append(heading);
    for(let c=0;c<4;c++){
      const label=document.createElement("label"), box=document.createElement("input");
      const special=c===3?["setuid","setgid","sticky"][r]:"";
      box.type="checkbox";box.setAttribute("aria-label",heading.textContent+" "+(special||t[4+c]));
      boxes.push([box,special?0o4000>>r:0o400>>(3*r+c)]);
      label.append(box,special);row.insertCell().append(label);
      box.onchange=()=>show(boxes.reduce((n,[el,bit])=>el.checked?n|bit:n,0));
    }
  }
  for(const n of [0o600,0o644,0o700,0o755,0o1777]){
    const button=document.createElement("button");
    button.className="preset";button.textContent=oct(n);button.onclick=()=>show(n);
    $("presets").append(button);presets.push(button);
  }
  fields.forEach((input,i)=>{
    input.oninput=()=>{
      const s=input.value.trim();
      const parsed=i?parse(s):/^[0-7]{3,4}$/.test(s)?parseInt(s,8):null;
      show(parsed,input);
    };
    const button=input.nextElementSibling;
    button.title=t[14]+" "+t[i+2];button.setAttribute("aria-label",button.title);
    button.innerHTML='<svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7"><rect x="8" y="8" width="13" height="13" rx="2"/><path d="M5 16H3V3h13v2"/></svg>';
    button.onclick=async()=>{
      const text=i?symbols(parse(input.value.trim())):input.value.trim();
      try{
        const bridge=window.webkit?.messageHandlers?.documentEditor;
        if(!bridge||await bridge.postMessage("clip\n"+text)!=="OK")await navigator.clipboard.writeText(text);
        $("status").textContent=t[15];
      }catch{input.select();$("status").textContent=t[16]}
    };
  });
  const mask=$("mask");
  function preview(){
    const s=mask.value.trim(), valid=/^0?[0-7]{3}$/.test(s);
    mask.setAttribute("aria-invalid",String(!valid));
    $("warning").textContent=valid?"":t[19];
    const bits=parseInt(s,8);
    $("removed").textContent=valid&&selected!==null?removed+" · "+oct(selected&bits):"";
    for(const [id,base] of [["result",selected],["file",0o666],["directory",0o777]]){
      const n=base&~bits;
      $(id).textContent=valid&&base!==null?oct(n)+"  "+symbols(n):"—";
    }
  }
  mask.oninput=preview;
  $("reset").onclick=()=>{base.value=expression.value="";$("relative").open=false;mask.value="022";show(0o644)};
  $("reset").click();
})();
