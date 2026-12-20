"use strict";
const title = text("Minesweeper","踩地雷","マインスイーパー","지뢰찾기");
const mineDensities = [.12,.16,.22];
const boardElement = $("board");
boardElement.classList.add("minefield");
const label = {
    reset: text("New board","新棋盤","新しい盤面","새 보드"),
    level: text("Difficulty","難度","難易度","난이도"),
    mark: text("Flag mode","標記模式","旗モード","깃발 모드"),
    first: text("First move is safe · Right-click to flag","第一格一定安全 · 右鍵插旗或拔旗","最初は安全 · 右クリックで旗を切替","첫 칸은 안전합니다 · 우클릭으로 깃발 전환"),
    flagged: text("Flagged","已標記","旗あり","깃발 있음"),
    closed: text("Covered","未翻開","未開封","닫힘"),
    bomb: text("Mine","地雷","地雷","지뢰"),
    won: text("Field cleared","排雷完成","クリア","지뢰밭을 정리했습니다"),
    lost: text("Mine triggered","踩到地雷","地雷を踏みました","지뢰를 밟았습니다"),
    hint: text("Hint","提示","ヒント","힌트"),
    time: text("Time","用時","タイム","시간"),
    wrong: text("Incorrect flag","錯誤標記","誤った旗","잘못 놓은 깃발"),
    open: text("If the flags are correct, open the highlighted cells.","若標記正確，可翻開框選格。","旗が正しければ枠内のマスを開けます。","깃발이 맞다면 표시된 칸을 여세요."),
    flag: text("If the flags are correct, flag every highlighted cell.","若標記正確，框選格都應插旗。","旗が正しければ枠内の全マスに旗を立てます。","깃발이 맞다면 표시된 칸에 모두 깃발을 놓으세요."),
    conflict: text("Check the flags around the highlighted numbers.","請核對橘框數字周圍的旗子。","枠内の数字の周りの旗を確認してください。","표시된 숫자 주변의 깃발을 확인하세요."),
    none: text("No certain move found.","目前找不到能確定的下一步。","確実な手が見つかりません。","확실한 수를 찾지 못했습니다."),
    linked: text("Linked numbers","聯合判斷的數字","組み合わせた数字","함께 확인한 숫자"),
    controls: text("Right-click or F to flag · Click a matched number to expand","右鍵或 F 插旗 · 旗數吻合時點數字展開鄰格","右クリックか F で旗 · 旗の数が合う数字を押して周囲を開く","우클릭 또는 F 깃발 · 깃발 수가 맞는 숫자를 눌러 주변 열기"),
    remaining: text("Mines remaining","剩餘地雷","残りの地雷","남은 지뢰")
};
document.querySelector("h1").textContent = title;
$("level-label").textContent = label.level;
$("reset").textContent = label.reset;
const flagButton = $("flag");
flagButton.textContent = label.mark;
flagButton.hidden = false;
const hintButton = document.createElement("button");
hintButton.id = "hint";
hintButton.type = "button";
hintButton.className = "control aos-button";
hintButton.textContent = label.hint;
$("reset").before(hintButton);
option(0,text("Beginner","入門","初級","초급"));
option(1,text("Intermediate","中級","中級","중급"));
option(2,text("Advanced","進階","上級","상급"));
let columns, rows, count, points, flags, opened, board, marked, revealed, hit, finished, marking;
let started, timer, elapsed, highlighted = [];
function updateDetail() {
    if (started !== null) elapsed = Math.floor((performance.now() - started) / 1000);
    const clock = Math.floor(elapsed / 60) + ":" + String(elapsed % 60).padStart(2,"0");
    $("detail").textContent = label.remaining + " · " + (count - marked) + "　" + label.time + " · " + clock;
}
function clearHint() {
    for (const point of highlighted) point.style.boxShadow = "";
    highlighted = [];
}
function hint() {
    if (!board || finished) return;
    clearHint();
    const clue = findMineClue(board,flags,opened,columns,rows);
    if (!clue) { $("status").textContent = label.none; return; }
    const sources = (clue.sources || [clue.index]).map(i=>points[i]);
    if (clue.second !== undefined) sources.push(points[clue.second]);
    const cells = clue.action === "conflict" ? [] : clue.covered.map(i => points[i]);
    highlighted = [...sources,...cells];
    for (const source of sources) source.style.boxShadow = "inset 0 0 0 3px #d78a16";
    for (const cell of cells) cell.style.boxShadow = "inset 0 0 0 2px #14868b";
    sources[0].focus();
    const reason = sources.length > 2 ? label.linked + " × " + sources.length :
        sources.map(source=>source.getAttribute("aria-label")).join(" + ");
    $("status").textContent = reason + " · " + label[clue.action];
}
function show() {
    clearHint();
    hintButton.disabled = !board || finished;
    updateDetail();
    if (finished) {
        clearInterval(timer);
        started = null;
    }
    $("status").textContent = finished ? (hit < 0 ? label.won : label.lost) : board ? label.controls : label.first;
    flagButton.setAttribute("aria-pressed",String(marking));
    for (let i = 0; i < points.length; i++) {
        const point = points[i], mine = finished && board?.[i] === 9;
        const open = Boolean(opened[i]), flag = Boolean(flags[i]);
        const wrong = finished && flag && !mine;
        const state = mine ? label.bomb : wrong ? label.wrong : flag ? label.flagged : open ? board[i] : label.closed;
        if (point.dataset.state === String(state)) continue;
        point.dataset.state = state;
        point.dataset.open = open || mine;
        point.dataset.flag = flag;
        point.dataset.hit = hit === i;
        point.textContent = wrong ? "✕" : mine && !flag ? "✹" : flag ? "⚑" : open && board[i] ? String(board[i]) : "";
        const position = (Math.floor(i / columns) + 1) + " / " + (i % columns + 1);
        point.setAttribute("aria-label",position + " · " + state);
    }
}
function reset() {
    clearInterval(timer);
    started = null;
    elapsed = 0;
    columns = rows = Number(sizes.value);
    count = Math.round(rows * columns * mineDensities[Number(levels.value)]);
    points = makeGrid(boardElement,columns,rows,title,reveal);
    board = null;
    opened = new Uint8Array(points.length);
    flags = new Uint8Array(points.length);
    marked = revealed = 0;
    hit = -1;
    finished = marking = false;
    show();
}
function flag(index) {
    if (finished || opened[index] || (!flags[index] && marked >= count)) return;
    flags[index] ^= 1;
    marked += flags[index] ? 1 : -1;
    show();
}
function reveal(index) {
    if (finished) return;
    if (marking) { flag(index); return; }
    if (flags[index]) return;
    if (!board) {
        board = layMines(columns,rows,count,index);
        started = performance.now();
        timer = setInterval(updateDetail,1000);
    }
    let targets = [index];
    if (opened[index]) {
        const clue = mineClue(index,board,flags,opened,columns,rows);
        if (clue?.action !== "open") return;
        targets = clue.covered;
    }
    for (const target of targets) {
        if (board[target] === 9) { hit = target; break; }
        revealed += openArea(target,board,flags,opened,columns,rows);
    }
    finished = hit >= 0 || revealed === board.length - count;
    show();
}
hintButton.addEventListener("click",hint);
boardElement.addEventListener("keydown",event => {
    if (event.altKey || event.ctrlKey || event.metaKey || event.key.toLowerCase() !== "f") return;
    const index = Number(event.target.dataset.position);
    if (!Number.isInteger(index)) return;
    event.preventDefault();
    if (!event.repeat) flag(index);
});
flagButton.addEventListener("click",() => { if (!finished) { marking = !marking; show(); } });
boardElement.addEventListener("contextmenu",(event) => {
    const index = Number(event.target.dataset.position);
    if (!Number.isInteger(index)) return;
    event.preventDefault();
    flag(index);
});
levels.addEventListener("change",reset);
sizes.addEventListener("change",reset);
$("reset").addEventListener("click",reset);
reset();
