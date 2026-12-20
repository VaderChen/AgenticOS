"use strict";
(()=>{
const labels={
 zh:"壓縮檔管理員|壓縮檔案|壓縮資料夾|開啟壓縮檔|全部解壓縮|解壓縮所選檔案|測試|名稱|大小|壓縮後|節省|上一頁|下一頁|搜尋整個壓縮檔|尚未開啟壓縮檔|開啟 ZIP、TAR、7z / TAR.XZ / TAR.BZ2 / TAR.GZ 或 TAR.ZST，也可以選擇檔案或資料夾建立 ZIP。|沒有符合的項目|處理中…|已建立|已解壓縮至|測試通過|項目|無法完成操作。請確認檔案格式、存取權限、剩餘空間或重新開啟檔案。|壓縮檔已變更，請重新開啟。|會在來源資料夾建立 ZIP，保留原檔與同名檔案。|資料夾|連結|檔案|加入檔案|移除所選|清除選取|確定從壓縮檔移除所選檔案？|取消|確認移除|最多選取 64 個檔案|已更新壓縮檔|加入至",
 en:"Archive Manager|Zip files|Zip folder|Open archive|Extract all|Extract selection|Test|Name|Size|Packed|Saved|Previous|Next|Search entire archive|No archive open|Open ZIP, TAR, 7z / TAR.XZ / TAR.BZ2 / TAR.GZ or TAR.ZST, or choose files or a folder to create a ZIP.|No entries found|Working…|Created|Extracted to|Test passed|items|Check the format, permissions and free space, or reopen the archive.|Archive changed. Reopen it.|ZIPs are created beside the originals. Existing files are kept.|Folder|Link|File|Add files|Remove selected|Clear selection|Remove selected files from archive?|Cancel|Remove|Select up to 64 files|Archive updated|Add to",
 ja:"アーカイブ管理|ファイルを圧縮|フォルダーを圧縮|開く|すべて展開|選択ファイルを展開|テスト|名前|サイズ|圧縮後|削減|前へ|次へ|アーカイブ全体を検索|未選択|ZIP、TAR、7z / TAR.XZ / TAR.BZ2 / TAR.GZ、TAR.ZST を開くか、ファイルやフォルダーから ZIP を作成できます。|一致なし|処理中…|作成完了|展開先|テスト成功|件|形式、権限、空き容量を確認するか再度開いてください。|変更されました。再度開いてください。|元の場所に ZIP を作成し、既存のファイルを保持します。|フォルダー|リンク|ファイル|ファイルを追加|選択を削除|選択解除|選択したファイルをアーカイブから削除しますか？|キャンセル|削除|最大64個まで選択可能|更新しました|追加先",
 ko:"압축 파일 관리자|파일 압축|폴더 압축|압축 파일 열기|모두 풀기|선택 파일 풀기|검사|이름|크기|압축 크기|절약|이전|다음|전체 압축 파일 검색|열린 파일 없음|ZIP, TAR, 7z / TAR.XZ / TAR.BZ2 / TAR.GZ, TAR.ZST를 열거나 파일 또는 폴더로 ZIP을 만드세요.|결과 없음|처리 중…|생성됨|압축 해제 위치|검사 통과|항목|형식, 권한 및 여유 공간을 확인하거나 다시 여세요.|파일이 변경되었습니다. 다시 열어 주세요.|원본과 같은 위치에 ZIP을 만들며 기존 파일은 유지합니다.|폴더|링크|파일|파일 추가|선택 삭제|선택 해제|압축 파일에서 선택한 파일을 삭제할까요?|취소|삭제|최대 64개 선택 가능|압축 파일 업데이트 완료|추가 대상"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|"),$=id=>document.getElementById(id);
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";document.title=t[0];
const previewLabels=({zh:["預覽文字","僅顯示開頭","關閉","無法預覽，請確認檔案版本及 UTF-8 文字格式。"],ja:["テキストを表示","冒頭のみ","閉じる","ファイルのバージョンと UTF-8 形式を確認してください。"],ko:["텍스트 미리보기","앞부분만 표시","닫기","파일 버전과 UTF-8 형식을 확인하세요."]})[lang]||["Preview text","Beginning only","Close","Cannot preview. Check the archive version and UTF-8 text format."];
$("preview").textContent=previewLabels[0];
$("dismiss").setAttribute("aria-label",previewLabels[2]);
$("dismiss").onclick=()=>$("reader").close();
$("reader").onclose=()=>{$("plain").textContent=""};
const volumes=({
 zh:["分卷備份","每卷上限","選擇檔案","選取同一資料夾內最多 64 個檔案。每卷為獨立 ZIP，保留原始大小並計入標頭。備份與 SHA256SUMS 會儲存在來源旁的新資料夾。","無法建立備份。請確認每個檔案加上標頭均放得進一卷、來源未變更，且有足夠空間及寫入權限。"],
 ja:["分割バックアップ","上限","ファイルを選択","同じフォルダーのファイルを最大 64 個選択。ヘッダーを含む無圧縮の独立した ZIP と SHA256SUMS を元の場所の新規フォルダーに保存します。","各ファイルとヘッダーのサイズ、変更の有無、空き容量と権限を確認してください。"],
 ko:["분할 백업","용량 한도","파일 선택","같은 폴더에서 파일을 최대 64개 선택하세요. 헤더를 포함한 독립적인 무압축 ZIP 파일과 SHA256SUMS를 원본 옆의 새 폴더에 저장합니다.","헤더를 포함한 파일 크기, 원본 변경, 여유 공간과 권한을 확인하세요."]
})[lang]||["Backup volumes","Limit per volume","Choose files","Select up to 64 files in one folder. Each independent ZIP stores files without compression. Headers count toward the limit. A new folder beside the originals holds the ZIPs and SHA256SUMS.","Check that each file fits with its headers, sources are unchanged, and you have space and write access."];
$("volumeTitle").textContent=$("volumes").textContent=volumes[0];
$("volumeLimit").textContent=volumes[1];
$("volumePick").textContent=volumes[2];
$("volumeNote").textContent=volumes[3];
$("volumeCancel").textContent=t[32];
$("volumes").onclick=()=>{$("volumeDialog").showModal();$("mib").select()};
$("volumeCancel").onclick=()=>$("volumeDialog").close();
$("volumeForm").onsubmit=e=>{
 e.preventDefault();
 const limit=$("mib").valueAsNumber;
 if(!Number.isInteger(limit)||limit<1||limit>4294967295)return;
 $("volumeDialog").close();
 run("volumes "+limit);
};
const paths={
 volumes:"M3 4h13v13H3z M7 8h5 M7 12h3 M20 8v13H7",
 pack:"M3 7h18v14H3z M2 3h20v4H2z M12 10v8 M8 14h8",
 folder:"M2 5h8l2 3h10v13H2z M12 11v7 M9 14h6",
 open:"M3 19V5h7l2 3h8v3 M2 20l3-9h17l-3 9z",
 extract:"M4 4h16v6 M12 3v13 M7 11l5 5 5-5 M3 16v5h18v-5",
 one:"M4 3h11l5 5v13H4z M12 9v8 M8 13l4 4 4-4",
 verify:"M3 12l6 6L21 5",file:"M5 2h9l5 5v15H5z M14 2v6h5 M8 12h8 M8 16h6",
 link:"M10 7l3-3a5 5 0 017 7l-3 3 M14 17l-3 3a5 5 0 01-7-7l3-3 M8 16l8-8",
 archive:"M4 3h16v18H4z M11 3v3h2v3h-2v3h2 M10 14h4v4h-4z"
};
function icon(key){
 const svg=document.createElementNS("http://www.w3.org/2000/svg","svg");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");
 const path=document.createElementNS(svg.namespaceURI,"path");path.setAttribute("d",paths[key]);svg.append(path);return svg;
}
$("volumes").prepend(icon("volumes"));
document.querySelectorAll("[data-i]").forEach(el=>{el.textContent=t[el.dataset.i];if(paths[el.id])el.prepend(icon(el.id))});
$("filter").placeholder=t[13];$("filter").setAttribute("aria-label",t[13]);
$("folder").title=$("pack").title=t[24];
const body=document.querySelector("tbody"),bridge=window.webkit?.messageHandlers?.documentEditor;
let offer="",queuedOpen=false;
let query="",timer,searching=false;
let page=null,busy=false,previous=[];
const selected=new Set();
function status(message,error=false){$("status").textContent=message;$("status").className=error?"error":""}
function controls(){
 $("accept").disabled=$("reject").disabled=busy;
 if(offer){
   for(const el of document.querySelectorAll("body>header button,nav button,section footer button,#filter"))el.disabled=true;
   return;
 }
 for(const key of ["open","folder","pack","volumes"])$(key).disabled=busy;
 const editable=/\.(zip|7z)$/i.test(page?.name||"");
 $("add").hidden=$("remove").hidden=!editable;
 $("clear").hidden=!selected.size;
 $("clear").disabled=busy;
 const pending=query!==$("filter").value;
 $("filter").disabled=(busy&&!searching)||!page;
 $("verify").disabled=busy||!page;
 $("extract").disabled=busy||!page;
 $("add").disabled=busy||pending;
 $("remove").disabled=busy||pending||!selected.size;
 $("preview").disabled=busy||pending||selected.size!==1;
 $("one").disabled=busy||pending||!selected.size;
 $("one").lastChild.textContent=t[5]+(selected.size?" ("+selected.size+")":"");
 $("prev").disabled=busy||pending||!previous.length;
 $("next").disabled=busy||pending||page?.next_start==null;
}
function size(bytes){
 if(bytes==null)return "—";
 let i=0;while(bytes>=1024&&i<5){bytes/=1024;i++}
 return bytes.toFixed(i?1:0)+" "+["B","KiB","MiB","GiB","TiB","PiB"][i];
}
function render(){
 body.replaceChildren();
 $("filename").textContent=page?.name||t[14];

 for(const item of page?.entries||[]){

   const row=body.insertRow(),name=row.insertCell();
   const dir=item.kind==="d",link=item.kind==="l";
   name.append(icon(dir?"open":link?"link":"file"),item.name);
   name.title=t[dir?25:link?26:27]+" · "+item.name;
   row.insertCell().textContent=dir?"—":size(item.size);
   row.insertCell().textContent=dir?"—":size(item.compressed_size);
   row.insertCell().textContent=!item.size||item.compressed_size==null?"—":Math.round(100*(1-item.compressed_size/item.size))+"%";
   if(item.kind==="f"){
     const mark=document.createElement("input");
     mark.type="checkbox";mark.tabIndex=-1;mark.setAttribute("aria-label",item.name);
     mark.onclick=e=>{e.stopPropagation();row.click();mark.checked=selected.has(item.index)};
     name.prepend(mark);
     row.tabIndex=0;
     mark.checked=selected.has(item.index);
     row.setAttribute("aria-selected",String(mark.checked));
     row.onclick=()=>{
       if(busy||offer)return;
       $("confirm").hidden=true;
       if(selected.has(item.index))selected.delete(item.index);
       else if(selected.size===64)status(t[34],true);
       else selected.add(item.index);
       row.setAttribute("aria-selected",String(selected.has(item.index)));
       mark.checked=selected.has(item.index);
       controls();
     };
     row.onkeydown=e=>{if(e.key==="Enter"||e.key===" "){e.preventDefault();row.click()}};
   }
 }
 $("empty").hidden=!!body.rows.length;$("empty").replaceChildren(icon("archive"),page?t[16]:t[15]);
 $("range").textContent=page?.total?(page.start+1)+"–"+(page.start+page.entries.length)+" / "+page.total+" "+t[21]:"";
 document.querySelector(".scroll").scrollTop=0;
 controls();
}
async function run(op){
 if(busy){if(op==="selected")queuedOpen=true;return}
 if(offer && !["selected","drop","discard-drop"].includes(op))return;
 if($("volumeDialog").open)$("volumeDialog").close();
 if($("reader").open)$("reader").close();
 const serial=offer;
 offer="";$("dropPanel").hidden=true;$("dropNames").replaceChildren();
 $("confirm").hidden=true;clearTimeout(timer);
 searching=op==="search";
 const term=searching?$("filter").value:query;
 busy=true;controls();status(t[17]);
 try{
   let request=op;
   if(searching||op==="prev"||op==="next"){
     const start=searching?0:op==="prev"?previous.at(-1):page.next_start;
     request=(term?"search ":"page ")+start+"\n"+page.revision+(term?"\n"+term:"");
   }
   if(op==="one"||op==="extract")request="extract "+(op==="one"?[...selected].join(","):"all")+"\n"+page.revision;
   if(op==="preview")request="preview "+[...selected][0]+"\n"+page.revision;
   if(op==="add")request="add\n"+page.revision;
   if(op==="remove")request="remove "+[...selected].join(",")+"\n"+page.revision;
   if(op==="drop")request="drop "+serial+"\n"+page.revision;
   const raw=await bridge.postMessage(request);
   if(op==="selected"&&raw?.startsWith("D\t")){
     const [id,...names]=raw.slice(2).split("\n");
     if(!page||!/^\d+$/.test(id)||!names.length||names.length>64)throw Error();
     offer=id;
     $("filter").value=query;
     $("dropTitle").textContent=t[36]+" "+page.name+" · "+names.length+" "+t[21];
     for(const name of names){
       const li=document.createElement("li");li.textContent=name;$("dropNames").append(li);
     }
     $("dropPanel").hidden=false;status("");return;
   }
   if(raw==="C"){status("");return}
   if(!raw||raw.startsWith("E\t"))throw Error();
   if(op==="pack"||op==="folder"||op==="one"||op==="extract"||op.startsWith("volumes ")){
     status(t[op==="one"||op==="extract"?19:18]+" · "+raw);return;
   }
   const result=JSON.parse(raw);
   if(op==="preview"){
     if(result.revision!==page.revision||!selected.has(result.entry.index)){status(t[23],true);return}
     $("entryName").textContent=result.entry.name;
     $("partial").textContent=result.truncated?previewLabels[1]:"";
     $("plain").textContent=result.text;
     $("reader").showModal();$("plain").scrollTop=0;status("");return;
   }
   if(op==="verify"){
     if(result.revision!==page.revision){status(t[23],true);return}
     status(t[20]+" · "+result.checked_entries+" "+t[21]+" · "+size(result.checked_bytes)+(result.crc32?" · CRC32":""));return;
   }
   if(op==="next")previous.push(page.start);
   else if(op==="prev")previous.pop();
   else previous=[];
   if(op!=="next"&&op!=="prev")selected.clear();
   const edited=op==="drop"||op==="add"||op==="remove";
   if(edited||op==="open"||op==="selected")query=$("filter").value="";
   else query=term;
   page=result;render();status(edited?t[35]:"");
 }catch{
   if(searching&&$("filter").value===term)$("filter").value=query;
   status(op==="preview"?previewLabels[3]:op.startsWith("volumes ")?volumes[4]:t[22],true);
 }finally{
   busy=searching=false;controls();
   if(queuedOpen){queuedOpen=false;run("selected")}
   else if(offer)$("reject").focus();
   else if(page&&$("filter").value!==query)schedule();
 }
}
for(const key of ["preview","add","open","pack","folder","extract","one","verify","prev","next"])$(key).onclick=()=>run(key);
$("clear").onclick=()=>{selected.clear();$("confirm").hidden=true;render();status("")};
$("remove").onclick=()=>{$("amount").textContent=selected.size+" "+t[21];$("confirm").hidden=false;$("cancel").focus()};
$("cancel").onclick=()=>{$("confirm").hidden=true;$("remove").focus()};
$("apply").onclick=()=>run("remove");
$("accept").onclick=()=>run("drop");
$("reject").onclick=()=>run("discard-drop");
document.addEventListener("keydown",e=>{if(offer&&e.key==="Escape")run("discard-drop")});
function schedule(){
 $("confirm").hidden=true;clearTimeout(timer);controls();
 if(!busy&&page&&$("filter").value!==query)timer=setTimeout(()=>run("search"),300);
}
$("filter").oninput=e=>{if(!e.isComposing)schedule()};
$("filter").oncompositionstart=()=>clearTimeout(timer);
$("filter").oncompositionend=schedule;
$("filter").onkeydown=e=>{
 if(!e.isComposing&&e.key==="Enter"&&$("filter").value!==query)run("search");
};
window.addEventListener("agenticos-editor-open",()=>run("selected"));
render();status(t[24]);
})();
