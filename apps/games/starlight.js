const circuits = JSON.parse($("translations").content.textContent);
const title = text("Starlight Circuit","星光迴路","星の回路","별빛 회로");
document.querySelector("h1").textContent = title;
$("level-label").textContent = text("Difficulty","難度","難易度","난이도");
option(0, text("Easy","入門","初級","초급"));
option(1, text("Medium","進階","中級","중급"));
option(2, text("Hard","挑戰","上級","고급"));
$("reset").textContent = text("New puzzle","新局","新しい問題","새 게임");
$("undo").hidden = false;
$("undo").textContent = text("Undo","復原","戻す","실행 취소");
$("detail").textContent = text(
    "Light every star. Press a star to flip it and its arrow neighbours.",
    "點亮所有星星。按下星星會切換自己與箭頭所指的相鄰星星。",
    "すべての星を点灯。押した星と矢印の先の隣の星が切り替わります。",
    "모든 별을 켜세요. 누른 별과 화살표 방향의 이웃 별이 바뀝니다.");
function control(id, label, action, parent = document.querySelector(".controls")) {
    const button = document.createElement("button");
    button.className = "control aos-button";
    button.id = id;
    button.textContent = label;
    button.onclick = action;
    parent.append(button);
    return button;
}
const code = document.createElement("input");
code.id = "code";
code.readOnly = true;
code.onclick = () => code.select();
const panel = document.createElement("details");
const summary = document.createElement("summary");
summary.textContent = text("Board code","盤面代碼","盤面コード","보드 코드");
code.setAttribute("aria-label", summary.textContent);
const entry = document.createElement("input");
entry.id = "puzzle";
entry.placeholder = text("Paste board code","貼上盤面代碼","盤面コードを貼り付け","보드 코드 붙여넣기");
entry.setAttribute("aria-label",entry.placeholder);
entry.autocomplete = "off";
const warning = document.createElement("div");
warning.setAttribute("role","alert");
const loader = document.createElement("div");
loader.className = "loader";
loader.append(entry);
control("load",text("Load","載入","読み込む","불러오기"),loadBoard,loader);
entry.onkeydown = event => {
    if (event.key==="Enter" && !event.isComposing) loadBoard();
};
entry.oninput = () => { warning.textContent = ""; };
panel.append(summary,code,loader,warning);
$("detail").after(panel);

let n, links, lit, points, initial, target;
const turns = [], future = [];
const coord = i => String.fromCharCode(65+i%n) + (1+Math.floor(i/n));
function flip(i) {
    for (const j of links[i]) lit[j] = !lit[j];
}
function paint(hint = -1) {
    const won = lit.every(Boolean);
    const rows = [];
    for (let i=0; i<n*n; i+=n) rows.push(lit.slice(i,i+n).map(Number).join(""));
    code.value = rows.join("/");
    points.forEach((p,i) => {
        p.classList.toggle("lit",lit[i]);
        p.classList.toggle("hint",i===hint);
        p.firstChild.textContent = lit[i] ? "★" : "☆";
        p.setAttribute("aria-pressed",String(lit[i]));
        p.setAttribute("aria-disabled",String(won));
    });
    $("undo").disabled = turns.length===0;
    $("redo").disabled = future.length===0;
    $("hint").disabled = won;
    $("retry").disabled = turns.length===0;
    const lead = won ? text("Solved","全部點亮","クリア","성공") :
        hint>=0 ? text("Hint","提示","ヒント","힌트")+" "+coord(hint) :
        text("Lit","已點亮","点灯","켜짐")+" "+lit.filter(Boolean).length+"/"+lit.length;
    $("status").textContent = lead+" · "+text("Moves","步數","手数","횟수")+" "+turns.length+
        " / "+text("Best possible","最少","最短","최소")+" "+target;
}
function preview(i) {
    points.forEach((p,j) => p.classList.toggle("near",i>=0 && links[i].includes(j)));
}
function loadBoard() {
    const rows = entry.value.trim().split("/");
    const size = rows.length;
    if (!circuits[size] || !rows.every(row=>row.length===size && /^[01]+$/.test(row))) {
        warning.textContent = text("Use a 4–6 square of 0s and 1s with / between rows.",
            "請輸入 4 至 6 階正方形盤面，只用 0 和 1，以 / 分列。",
            "0 と 1 の 4〜6 行の正方形を / で区切ってください。","0과 1로 된 4~6칸 정사각형의 행을 /로 구분하세요.");
        return;
    }
    sizes.value = String(size);
    n = size;
    links = circuits[n];
    lit = Array.from(rows.join(""),c=>c==="1");
    // 每個開關只能改變自身與後續格，依序消去暗格可得最短步數。
    const original = lit.slice();
    target = 0;
    for (let i=0;i<lit.length;i++) {
        if (!lit[i]) { flip(i); target++; }
    }
    lit = original;
    entry.value = "";
    mount();
    points[0].focus();
}
function start() {
    n = Number(sizes.value);
    links = circuits[n];
    lit = Array(n*n).fill(true);
    const pool = lit.map((_,i)=>i);
    target = Math.round(n*n*[.18,.35,.55][Number(levels.value)]);
    for (let k=0;k<target;k++) flip(pool.splice(Math.floor(Math.random()*pool.length),1)[0]);
    mount();
}
function mount() {
    warning.textContent = "";
    initial = lit.slice();
    future.length = 0;
    turns.length = 0;
    points = makeGrid($("board"),n,n,title,i=>{
        if (lit.every(Boolean)) return;
        future.length = 0;
        turns.push(i);
        flip(i);
        paint();
    });
    points.forEach((p,i)=>{
        const arrows = document.createElement("small");
        const symbols = {1:"→",[n-1]:"↙",[n]:"↓",[n+1]:"↘"};
        arrows.textContent = links[i].slice(1).map(j=>symbols[j-i]).join("");
        p.append(document.createElement("span"),arrows);
        p.setAttribute("aria-label",links[i].map(coord).join(", "));
        p.onpointerenter = p.onfocus = () => preview(i);
        p.onpointerleave = p.onblur = () => preview(-1);
    });
    paint();
}
control("hint",text("Hint","提示","ヒント","힌트"),()=>paint(lit.indexOf(false)));
control("retry",text("Retry","重試","やり直す","다시 풀기"),()=>{
    future.length = 0;
    lit = initial.slice();
    turns.length = 0;
    paint();
});
$("undo").onclick = () => {
    if (!turns.length) return;
    const i = turns.pop();
    future.push(i);
    flip(i);
    paint();
};
const redo = control("redo",text("Redo","重做","やり直し","다시 실행"),()=>{
    if (!future.length) return;
    const i = future.pop();
    turns.push(i);
    flip(i);
    paint();
},document.querySelector("header"));
$("undo").after(redo);
document.addEventListener("keydown",event=>{
    if (event.defaultPrevented || event.isComposing || event.altKey || !(event.ctrlKey || event.metaKey)
        || event.target.matches("input,textarea,select") || event.target.isContentEditable) return;
    const key = event.key.toLowerCase();
    if (key!=="z" && key!=="y") return;
    event.preventDefault();
    (key==="y" || event.shiftKey ? redo : $("undo")).click();
});
levels.onchange = sizes.onchange = $("reset").onclick = start;
start();
