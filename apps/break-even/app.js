"use strict";
(()=>{
  const labels={
    zh:"損益兩平試算|重設|複製 JSON|固定成本|銷售單價|單位變動成本|預估銷量|目標利潤|兩平銷量|達標銷量|預估損益|營收|總成本|每件貢獻|同期間、同幣別。單價與單位變動成本固定，銷量向上取整。匯出金額以分計。|無法達成|金額請輸入非負數，整數最多七位、小數最多兩位。銷量須為 0 至 1,000,000 的整數。|套用至預估銷量|已複製|複製失敗",
    en:"Break-even Calculator|Reset|Copy JSON|Fixed costs|Unit price|Variable cost per unit|Sales volume|Target profit|Break-even units|Target units|Estimated profit|Revenue|Total cost|Contribution per unit|Use one period and currency. Unit price and variable cost stay constant. Units round up. Exported amounts are in cents.|Unreachable|Enter nonnegative amounts with up to seven whole digits and two decimals. Volume must be an integer from 0 to 1,000,000.|Set sales volume to|Copied|Copy failed",
    ja:"損益分岐点計算|リセット|JSON をコピー|固定費|販売単価|単位変動費|販売数量|目標利益|損益分岐数量|目標達成数量|予想損益|売上高|総費用|単位限界利益|期間と通貨は統一し、単価と単位変動費は一定とします。数量は切り上げ、出力金額は通貨単位の100分の1です。|達成不可|金額は整数7桁、小数2桁までの非負数、数量は0〜1,000,000の整数です。|販売数量に適用|コピー済み|コピー失敗",
    ko:"손익분기점 계산기|초기화|JSON 복사|고정비|판매 단가|단위 변동비|예상 판매량|목표 이익|손익분기 수량|목표 수량|예상 손익|매출|총비용|단위 공헌이익|같은 기간과 통화를 사용합니다. 단가와 단위 변동비는 일정하며 수량은 올림합니다. 내보내는 금액 단위는 통화의 1/100입니다.|달성 불가|금액은 정수 7자리와 소수 2자리까지 음수가 아닌 수, 판매량은 0부터 1,000,000까지 정수로 입력하세요.|판매량에 적용|복사됨|복사 실패"
  };
  const t=(labels[navigator.language.split("-")[0]]||labels.en).split("|");
  const el=id=>document.getElementById(id);
  const number=new Intl.NumberFormat(navigator.language,{maximumFractionDigits:2});
  document.title=t[0];
  document.querySelectorAll("[data-t]").forEach(node=>node.textContent=t[node.dataset.t]);
  const inputs=Array.from(document.querySelectorAll("input"));
  let data;
  function parse(field){
    const s=field.value.trim();
    if(field.id==="units")return /^\d{1,7}$/.test(s)&&Number(s)<=1000000?Number(s):null;
    const m=/^(\d{1,7})(?:\.(\d{1,2}))?$/.exec(s);
    return m?Number(m[1])*100+Number((m[2]||"").padEnd(2,"0")):null;
  }
  function update(){
    const values=inputs.map(parse);
    inputs.forEach((f,i)=>f.setAttribute("aria-invalid",String(values[i]===null)));
    const invalid=values.includes(null);
    el("copy").textContent=t[2];
    el("copy").disabled=el("result").hidden=invalid;
    el("error").hidden=!invalid;
    data=null;
    if(invalid)return;
    const [fixed,price,variable,units,target]=values;
    const margin=price-variable, revenue=units*price, cost=fixed+units*variable;
    const threshold=n=>n===0?0:margin>0?Math.ceil(n/margin):null;
    data={fixed_cents:fixed,price_cents:price,variable_cents:variable,units,target_cents:target,
      contribution_cents:margin,revenue_cents:revenue,cost_cents:cost,profit_cents:revenue-cost,
      break_even_units:threshold(fixed),target_units:threshold(fixed+target),target_met:revenue-cost>=target};
    for(const [id,btn,n] of [["threshold","atBreak",data.break_even_units],["goal","atTarget",data.target_units]]){
      el(id).textContent=n===null?t[15]:number.format(n);
      el(btn).disabled=n===null||n>1000000;
      el(btn).onclick=()=>{el("units").value=n;update()};
    }
    for(const [id,amount] of Object.entries({profit:revenue-cost,revenue,cost,margin}))
      el(id).textContent=number.format(amount/100);
    el("profit").dataset.loss=String(revenue<cost);
    const scale=Math.max(revenue,cost,1);
    el("sales").style.width=100*revenue/scale+"%";
    el("expenses").style.width=100*cost/scale+"%";
  }
  el("copy").onclick=async()=>{
    if(!data)return;
    const snapshot=data, text=JSON.stringify(snapshot);
    let status=18;
    try{
      const host=window.webkit?.messageHandlers?.documentEditor;
      if(host){
        if(await host.postMessage("clip\n"+text)!=="OK")status=19;
      }else await navigator.clipboard.writeText(text);
    }catch{status=19}
    if(data===snapshot)el("copy").textContent=t[status];
  };
  el("reset").onclick=()=>{inputs.forEach(f=>f.value=f.defaultValue);update()};
  document.querySelector("main").addEventListener("input",update);
  update();
})();
