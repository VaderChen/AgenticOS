"use strict";
const title = text("Minesweeper","踩地雷","マインスイーパー","지뢰찾기");
const mineDensities = [.12,.16,.22];
const boardElement = $("board");
boardElement.classList.add("minefield");
const label = {
    reset: text("New board","新棋盤","新しい盤面","새 보드"),
    level: text("Difficulty","難度","難易度","난이도"),
    mark: text("Flag mode","標記模式","旗モード","깃발 모드"),
    first: text("First move is safe","第一格一定安全","最初のマスは安全です","첫 칸은 안전합니다"),
    flagged: text("Flagged","已標記","旗あり","깃발 있음"),
    closed: text("Covered","未翻開","未開封","닫힘"),
    bomb: text("Mine","地雷","地雷","지뢰"),
    progress: text("Clear all safe cells","翻開所有安全格","安全なマスをすべて開く","안전한 칸을 모두 여세요"),
    won: text("Field cleared","排雷完成","クリア","지뢰밭을 정리했습니다"),
    lost: text("Mine triggered","踩到地雷","地雷を踏みました","지뢰를 밟았습니다"),
    remaining: text("Mines remaining","剩餘地雷","残りの地雷","남은 지뢰")
};
document.querySelector("h1").textContent = title;
$("level-label").textContent = label.level;
$("reset").textContent = label.reset;
const flagButton = $("flag");
flagButton.textContent = label.mark;
flagButton.hidden = false;
option(0,text("Beginner","入門","初級","초급"));
option(1,text("Intermediate","中級","中級","중급"));
option(2,text("Advanced","進階","上級","상급"));
let columns, rows, count, points, flags, opened, board, marked, revealed, hit, finished, marking;
function show() {
    $("status").textContent = finished ? (hit < 0 ? label.won : label.lost) : board ? label.progress : label.first;
    $("detail").textContent = label.remaining + " · " + (count - marked);
    flagButton.setAttribute("aria-pressed",String(marking));
    for (let i = 0; i < points.length; i++) {
        const point = points[i], mine = finished && board?.[i] === 9;
        const open = Boolean(opened[i]), flag = Boolean(flags[i]);
        point.dataset.open = open || mine;
        point.dataset.flag = flag;
        point.dataset.hit = hit === i;
        point.textContent = mine ? "✹" : flag ? "⚑" : open && board[i] ? String(board[i]) : "";
        const position = (Math.floor(i / columns) + 1) + " / " + (i % columns + 1);
        point.setAttribute("aria-label",position + " · " + (mine ? label.bomb : flag ? label.flagged : open ? board[i] : label.closed));
    }
}
function reset() {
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
    if (flags[index] || opened[index]) return;
    if (!board) board = layMines(columns,rows,count,index);
    if (board[index] === 9) { hit = index; finished = true; }
    else {
        revealed += openArea(index,board,flags,opened,columns,rows);
        finished = revealed === board.length - count;
    }
    show();
}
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
