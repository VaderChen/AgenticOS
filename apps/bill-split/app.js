"use strict";
(()=>{
  const lang=navigator.language.split("-")[0];
  const t=({
    zh:"分帳計算機|整數|兩位小數|重設|姓名|已付|份數|新增成員|合計|每人預設一份。只代墊請填 0 份。零頭按餘額分配，同額依名單順序。|分攤明細|應分攤|應收／應付|結清建議|複製明細|已結清|成員|移除|請核對姓名、金額與份數。姓名不可重複，至少一人須有份數。|已複製|複製失敗|小數位數",
    ja:"割り勘計算|整数|小数2桁|リセット|名前|支払済み|口数|メンバーを追加|合計|立替のみの場合は0口。端数は余りの大きい順、同じ場合は入力順に配分します。|内訳|負担額|受取／支払|精算方法|内訳をコピー|精算済み|メンバー|削除|名前の重複、金額、口数を確認してください。合計1口以上が必要です。|コピーしました|コピー失敗|小数桁",
    ko:"더치페이 계산기|정수|소수점 두 자리|초기화|이름|지불액|몫|인원 추가|합계|대신 결제만 한 사람은 0으로 설정하세요. 잔액은 나머지가 큰 순서로, 같으면 입력순으로 배분합니다.|내역|부담액|받을 돈／낼 돈|정산 방법|내역 복사|정산 완료|참여자|삭제|이름 중복, 금액과 몫을 확인하세요. 총합은 1몫 이상이어야 합니다.|복사됨|복사 실패|소수 자릿수"
  }[lang]||"Bill Splitter|Whole units|Two decimals|Reset|Name|Paid|Shares|Add person|Total|Use zero shares for someone who only paid. Extra units go to the largest remainders, with ties in list order.|Breakdown|Share due|Receive / pay|Suggested payments|Copy details|All settled|Person|Remove|Check names, payments and shares. Use distinct names and at least one share in total.|Copied|Copy failed|Decimal places").split("|");
  const $=id=>document.getElementById(id), people=$("people"), precision=$("precision");
  const node=(tag,text,cls="")=>{const el=document.createElement(tag);el.textContent=text;el.className=cls;return el;};
  document.documentElement.lang=lang==="zh"?"zh-TW":["ja","ko"].includes(lang)?lang:"en";
  document.title=document.querySelector("h1").textContent=t[0];
  precision.setAttribute("aria-label",t[21]);
  precision.add(new Option(t[1],"0"));precision.add(new Option(t[2],"2"));
  for(const [id,i] of Object.entries({reset:3,add:7,sum:8,hint:9,detail:10,settle:13,copy:14}))$(id).textContent=t[i];
  for(const name of t.slice(4,7))$("labels").append(node("span",name));
  const labels=({
    zh:["分帳方式","按份數分攤","個人消費＋共同分攤","個人消費","共同費用","個人消費已含在已付總額內。剩餘金額按份數分配，填 0 份只負擔個人消費。","個人消費合計不可超過已付總額。","請核對姓名、已付金額、個人消費與份數。共同費用須有份數可分攤。"],
    ja:["精算方法","口数で分ける","個人分と共通費","個人分","共通費","支払済みの合計から個人分を引き、残りを口数で分けます。0口なら個人分のみです。","個人分の合計が支払総額を超えています。","氏名、金額、口数を確認してください。共通費には口数が必要です。"],
    ko:["정산 방식","몫으로 나누기","개인 비용과 공용 비용","개인 비용","공용 비용","지불 총액에서 개인 비용을 뺀 나머지를 몫에 따라 나눕니다. 0이면 개인 비용만 부담합니다.","개인 비용이 지불 총액보다 큽니다.","이름, 금액, 몫을 확인하세요. 공용 비용을 나누려면 몫이 필요합니다."]
  }[lang]||["Split method","By shares","Personal + shared","Personal","Shared","Personal costs are included in payments. Split the remainder by shares. Zero shares covers personal costs only.","Personal costs exceed total payments.","Check names, amounts and shares. Shared costs need at least one share."]);
  const mode=$("mode"),individual=node("span",labels[3]);
  individual.id="individual";$("labels").append(individual);
  mode.setAttribute("aria-label",labels[0]);
  mode.add(new Option(labels[1],"shares"));mode.add(new Option(labels[2],"personal"));
  const strategies=({
    zh:["結清方式","名單順序","減少轉帳","最少筆數","估算筆數"],
    ja:["精算順","名簿順","送金回数を減らす","最少回数","推定回数"],
    ko:["정산 순서","명단 순서","송금 횟수 줄이기","최소 횟수","예상 횟수"]
  }[lang]||["Settlement","List order","Fewer transfers","Minimum transfers","Estimated transfers"]);
  const strategy=$("strategy");
  strategy.setAttribute("aria-label",strategies[0]);
  strategy.add(new Option(strategies[1],"ordered"));
  strategy.add(new Option(strategies[2],"reduce"));
  // 用子集合累計和找出最多可獨立結清的群組，與本機 split_bill 使用相同順序。
  function reorder(debts,credits){
    const all=debts.concat(credits),n=all.length;
    if(n>16){
      for(const side of [debts,credits])side.sort((a,b)=>b.left-a.left);
      return;
    }
    const sums=new Float64Array(1<<n),groups=new Uint8Array(1<<n),last=new Uint8Array(1<<n);
    for(let mask=1;mask<sums.length;mask++){
      const first=31-Math.clz32(mask&-mask);
      sums[mask]=sums[mask&(mask-1)]+(first<debts.length?-1:1)*all[first].left;
      for(let bits=mask;bits;bits&=bits-1){
        const bit=bits&-bits, score=groups[mask^bit]+(sums[mask]===0);
        if(bits===mask||score>groups[mask]){
          last[mask]=31-Math.clz32(bit);
          groups[mask]=score;
        }
      }
    }
    let d=0,c=0;
    for(let mask=sums.length-1;mask;mask^=1<<last[mask]){
      const i=last[mask];
      if(i<debts.length)debts[d++]=all[i];else credits[c++]=all[i];
    }
  }
  function settle(debts,credits){
    const plan=[];
    let i=0,left=credits[0]?.left;
    for(const d of debts){
      let due=d.left;
      while(due){
        const amount=Math.min(due,left);
        plan.push([d.name+" → "+credits[i].name,amount,d.id,credits[i].id]);
        due-=amount;left-=amount;
        if(!left)left=credits[++i]?.left;
      }
    }
    return plan;
  }
  const groups=$("groups"),addGroup=$("addGroup");
  const g=({
    zh:["＋ 分組費用","項目","金額","分組","每筆費用由勾選成員均分，含 0 份者。零頭依名單順序分配，剩餘共同費用才按份數分攤。","請填寫項目、正數金額，並勾選至少兩人。","指定費用超過已付總額。"],
    ja:["＋ グループ別精算","項目","金額","グループ分","0口の人も含め、選択した人で均等に分けます。端数は名簿順、残りの共通費は口数で分けます。","項目と正の金額を入力し、2人以上選んでください。","指定額が支払総額を超えています。"],
    ko:["＋ 그룹별 정산","항목","금액","그룹 비용","0몫도 포함해 선택한 사람끼리 균등 분배합니다. 잔액은 명단 순으로, 나머지 공용 비용은 몫에 따라 나눕니다.","항목과 양수 금액을 입력하고 두 명 이상 선택하세요.","지정한 비용이 지불 총액을 초과합니다."]
  }[lang]||["+ Group expense","Item","Amount","Group costs","Checked people split each item equally, even with zero shares. Extra units follow list order. Shares apply to the remaining common costs.","Enter an item, a positive amount and at least two people.","Assigned costs exceed payments."]);
  addGroup.textContent=g[0];
  addGroup.onclick=()=>{
    if(addGroup.disabled)return;
    const box=node("fieldset",""),fields=node("div","","groupFields");
    const name=node("input",""),price=node("input",""),remove=node("button","×");
    name.placeholder=g[1];name.maxLength=32;price.placeholder=g[2];price.inputMode="decimal";
    name.setAttribute("aria-label",g[1]);price.setAttribute("aria-label",g[2]);
    remove.setAttribute("aria-label",t[17]+" "+g[3]);
    remove.onclick=()=>{box.remove();update();};
    fields.append(name,price,remove);
    box.append(node("legend",g[3]),fields,node("div","","members"));
    groups.append(box);update();name.focus();
  };
  function syncMembers(box,rows){
    const choices=box.lastChild;
    for(const label of [...choices.children])if(!label.person.isConnected)label.remove();
    rows.forEach((row,i)=>{
      let label=choices.children[i];
      if(!label){
        label=node("label","");label.person=row;
        const check=node("input","");check.type="checkbox";
        label.append(check,node("span",""));choices.append(label);
      }
      const name=row.firstChild.value.trim()||t[16]+" "+(i+1);
      if(label.lastChild.textContent!==name)label.lastChild.textContent=name;
    });
  }
  const payments=$("payments"),addPayment=$("addPayment");
  const [record,sender,recipient,invalid,netSent,mark]=({
    zh:["已轉帳","付款人","收款人","請選擇不同的付款人與收款人，並輸入正數金額。","淨轉出","記為已轉帳"],
    ja:["送金済み","送金者","受取人","異なる送金者と受取人を選び、正の金額を入力してください。","差引送金額","送金済みにする"],
    ko:["송금 완료","보낸 사람","받은 사람","서로 다른 두 사람을 선택하고 양수 금액을 입력하세요.","순송금액","송금 완료로 기록"]
  }[lang]||["Past transfer","From","To","Choose two different people and enter a positive amount.","Net sent","Mark as paid"]);
  addPayment.textContent="＋ "+record;
  function recordPayment(from="",to="",value=""){
    if(addPayment.disabled)return;
    const box=node("fieldset",""),price=node("input",""),remove=node("button","×");
    box.append(node("legend",record));
    for(const title of [sender,recipient]){
      const label=node("label",title),select=node("select","");
      select.add(new Option("—",""));label.append(select);box.append(label);
    }
    const label=node("label",g[2]);
    price.inputMode="decimal";price.value=value;label.append(price);
    remove.setAttribute("aria-label",t[17]+" "+record);
    remove.onclick=()=>{box.remove();update();};
    box.append(label,remove);payments.append(box);
    syncPayments([...people.children]);
    const [a,b]=box.querySelectorAll("select");
    a.value=from;b.value=to;update();
    if(!from)a.focus();
  }
  addPayment.onclick=()=>recordPayment();
  function syncPayments(rows){
    addPayment.disabled=payments.childElementCount>=32;
    for(const select of payments.querySelectorAll("select")){
      const selected=select.value;
      rows.forEach((row,i)=>{
        const name=row.firstChild.value.trim()||t[16]+" "+(i+1);
        const option=select.options[i+1];
        if(!option)select.add(new Option(name,row.dataset.id));
        else{
          if(option.text!==name)option.text=name;
          if(option.value!==row.dataset.id)option.value=row.dataset.id;
        }
      });
      select.length=rows.length+1;
      select.value=rows.some(row=>row.dataset.id===selected)?selected:"";
    }
  }
  let next=0,report="";
  function add(){
    const row=node("div","","row");
    const index=++next;row.dataset.id=String(index);
    for(const [i,value] of [t[16]+" "+index,"0","1"].entries()){
      const input=document.createElement("input");
      input.value=value;input.setAttribute("aria-label",t[i+4]+" "+index);
      if(i)input.inputMode=i===1?"decimal":"numeric";
      input.onfocus=()=>input.select();
      row.append(input);
    }
    const group=node("label","","personal"),cost=node("input","");
    cost.inputMode="decimal";cost.value="0";cost.onfocus=()=>cost.select();
    cost.setAttribute("aria-label",labels[3]+" "+index);
    group.append(node("span",labels[3]),cost);row.append(group);
    const remove=node("button","×");
    remove.setAttribute("aria-label",t[17]+" "+index);
    remove.onclick=()=>{row.remove();update();};
    row.append(remove);people.append(row);
  }
  function update(){
    const rows=Array.from(people.children), cents=precision.value==="2";
    const itemized=mode.value==="personal";
    $("entry").classList.toggle("itemized",itemized);
    individual.hidden=!itemized;$("hint").textContent=itemized?labels[5]:t[9];
    syncPayments(rows);
    const boxes=[...groups.children];
    addGroup.disabled=boxes.length>=32;
    if(boxes.length)$("hint").textContent=g[4];
    for(const box of boxes)syncMembers(box,rows);
    $("shared").hidden=true;
    for(const row of rows){
      row.lastChild.disabled=rows.length===2;
      row.querySelector(".personal").hidden=!itemized;
    }
    $("add").disabled=rows.length===32;
    $("result").hidden=true;$("total").textContent="—";$("status").textContent=itemized?labels[7]:t[18];report="";
    const list=[],names=new Set();
    function amount(raw){
      if(!(cents?/^\d{1,9}(?:\.\d{1,2})?$/:/^\d{1,9}$/).test(raw))return NaN;
      const [whole,part=""]=raw.split(".");
      return cents?Number(whole)*100+Number(part.padEnd(2,"0")):Number(whole);
    }
    let total=0,sum=0,personalTotal=0;
    for(const row of rows){
      const [name,raw,weight,cost]=Array.from(row.querySelectorAll("input"),el=>el.value.trim());
      if(!name||names.has(name)||[...name].length>32||/[\x00-\x1f\x7f-\x9f]/.test(name)||!/^\d{1,2}$/.test(weight))return;
      const paid=amount(raw),personal=itemized?amount(cost):0;
      if(!Number.isFinite(paid+personal))return;
      names.add(name);total+=paid;personalTotal+=personal;sum+=Number(weight);
      list.push({id:row.dataset.id,sent:0,name,paid,personal,grouped:0,w:Number(weight)});
    }
    let groupTotal=0;
    const items=[];
    for(const box of boxes){
      const [name,raw]=Array.from(box.querySelectorAll(".groupFields input"),el=>el.value.trim());
      const cost=amount(raw),members=list.filter((_,i)=>box.lastChild.children[i].firstChild.checked);
      if(!name||!(cost>0)||members.length<2){$("status").textContent=g[5];return;}
      members.forEach((p,i)=>p.grouped+=Math.floor(cost/members.length)+Number(i<cost%members.length));
      groupTotal+=cost;items.push({name,cost,members});
    }
    const shared=total-personalTotal-groupTotal;
    if(shared<0){$("status").textContent=groupTotal?g[6]:labels[6];return;}
    if(!sum&&(shared||!total))return;
    const money=n=>cents?(n<0?"-":"")+Math.floor(Math.abs(n)/100)+"."+String(Math.abs(n)%100).padStart(2,"0"):String(n);
    const divisor=sum||1;
    let extra=shared;
    for(const p of list){p.owed=Math.floor(shared*p.w/divisor);extra-=p.owed;p.rem=shared*p.w%divisor;}
    for(const p of [...list].sort((a,b)=>b.rem-a.rem).slice(0,extra))p.owed++;
    const debts=[],credits=[],lines=[t[8]+" "+money(total)];
    const ledger=payments.children;
    for(const box of ledger){
      const [a,b]=Array.from(box.querySelectorAll("select"),el=>list.find(p=>p.id===el.value));
      const value=amount(box.querySelector("input").value.trim());
      if(!a||!b||a===b||!(value>0)){$("status").textContent=invalid;return;}
      a.sent+=value;b.sent-=value;
      lines.push([record,a.name+" → "+b.name,money(value)].join("\t"));
    }
    const detailed=itemized||groupTotal>0;
    if(detailed){
      $("shared").hidden=false;
      $("shared").textContent=(groupTotal?g[3]+" "+money(groupTotal)+" · ":"")+labels[4]+" "+money(shared);
      lines.push($("shared").textContent);
      for(const item of items)lines.push([item.name,money(item.cost),item.members.map(p=>p.name).join(", ")].join("\t"));
    }
    lines.push([t[4],t[5],...(itemized?[labels[3]]:[]),...(groupTotal?[g[3]]:[]),...(detailed?[labels[4]]:[]),t[11],...(ledger.length?[netSent]:[]),t[12]].join("\t"));
    const table=$("breakdown"),plan=$("plan");
    table.replaceChildren();plan.replaceChildren();
    function line(a,b,c,cls){
      const row=node("div","","line "+cls);
      row.append(node("span",a),node("span",b,"num"),node("span",c,"num"));table.append(row);
    }
    line(t[4],t[11],t[12],"head");
    for(const p of list){
      const portion=p.owed;
      p.owed+=p.personal+p.grouped;
      const net=p.paid-p.owed+p.sent,balance=(net>0?"+":"")+money(net);
      line(p.name,money(p.owed),balance,"");
      if(groupTotal)table.lastChild.append(node("span",(itemized?labels[3]+" "+money(p.personal)+" · ":"")+g[3]+" "+money(p.grouped)+" · "+labels[4]+" "+money(portion),"parts"));
      if(p.sent)table.lastChild.append(node("span",netSent+" "+money(p.sent),"parts"));
      lines.push([p.name,money(p.paid),...(itemized?[money(p.personal)]:[]),...(groupTotal?[money(p.grouped)]:[]),...(detailed?[money(portion)]:[]),money(p.owed),...(ledger.length?[money(p.sent)]:[]),balance].join("\t"));
      if(net)(net>0?credits:debts).push({id:p.id,name:p.name,left:Math.abs(net)});
    }
    lines.push(t[13]);
    let transfers=settle(debts,credits);
    const original=transfers.length,lower=Math.max(debts.length,credits.length);
    $("saving").hidden=strategy.value!=="reduce";
    if(!$("saving").hidden){
      if(original>lower){
        reorder(debts,credits);
        const alternative=settle(debts,credits);
        if(alternative.length<original)transfers=alternative;
      }
      const exact=debts.length+credits.length<=16||transfers.length===lower;
      $("saving").textContent=strategies[exact?3:4]+" · "+original+" → "+transfers.length;
      lines.push($("saving").textContent);
    }
    for(const [pair,amount,from,to] of transfers){
      const row=node("div","","transfer");
      row.append(node("span",pair),node("strong",money(amount)));plan.append(row);
      const button=node("button",mark);
      button.disabled=addPayment.disabled||amount>999999999*(cents?100:1);
      button.onclick=()=>recordPayment(from,to,money(amount));
      row.append(button);
      lines.push(pair+" "+money(amount));
    }
    if(!debts.length){plan.textContent=t[15];lines.push(t[15]);}
    report=lines.join("\n");$("status").textContent="";$("total").textContent=money(total);$("result").hidden=false;
  }
  payments.oninput=groups.oninput=strategy.onchange=people.oninput=precision.onchange=mode.onchange=update;
  $("reset").onclick=()=>{strategy.value="ordered";mode.value="shares";next=0;payments.replaceChildren();groups.replaceChildren();people.replaceChildren();add();add();update();};
  $("add").onclick=()=>{if(people.childElementCount<32){add();update();people.lastChild.firstChild.focus();}};
  $("copy").onclick=async()=>{
    const text=report,host=window.webkit?.messageHandlers?.documentEditor;
    try{
      if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error();}
      else await navigator.clipboard.writeText(text);
      if(report===text)$("status").textContent=t[19];
    }catch{if(report===text)$("status").textContent=t[20];}
  };
  $("reset").click();
})();
