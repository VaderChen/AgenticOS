const kind = document.body.dataset.game;
const go = kind === "go";
const labels = JSON.parse($("translations").content.textContent);
const label = Object.fromEntries(Object.entries(labels).map(([key,values]) => [key,values[language]]));
const title = label[kind];
document.querySelector("h1").textContent = title;
$("level-label").textContent = label.difficulty;
$("reset").textContent = label.reset;
$("pass").textContent = label.pass;
$("pass").hidden = !go;
option("easy",label.easy);
option("normal",label.normal);
option("system",label.system);
levels.value = "normal";

const boardElement = $("board");
let size, points, board, history, last, passes, over, thinking, generation = 0, outcome;
let aiNote = "";
function detail() {
    if (aiNote) return aiNote;
    if (levels.value === "system") return label.connected;
    return go ? label.goRules : label.gomokuRules;
}
function show() {
    $("status").textContent = over ? outcome : thinking ? label.thinking : label.turn;
    $("working").hidden = !thinking;
    $("detail").textContent = detail();
    boardElement.setAttribute("aria-busy",String(thinking));
    $("pass").disabled = over || thinking;
    for (let index = 0; index < board.length; index++) {
        const button = points[index], side = board[index];
        button.dataset.side = side;
        button.dataset.last = index === last;
        const coordinate = String.fromCharCode(65 + index % size) + (size - Math.floor(index / size));
        button.setAttribute("aria-label",coordinate + " · " + (side === 1 ? label.black : side === 2 ? label.white : label.empty));
        button.setAttribute("aria-disabled",String(Boolean(side || over || thinking)));
    }
}
function restart() {
    generation++;
    if (size !== Number(sizes.value)) {
        size = Number(sizes.value);
        points = makeGrid(boardElement,size,size,title,human);
        for (const button of points) {
            const stone = document.createElement("span");
            stone.className = "stone";
            stone.setAttribute("aria-hidden","true");
            button.append(stone);
        }
    }
    board = new Uint8Array(size * size);
    history = new Set([board.join("")]);
    last = -1;
    passes = 0;
    over = thinking = false;
    outcome = aiNote = "";
    show();
}
function finish(result) { over = true; outcome = result; }
function play(at, side) {
    if (at === -1 && go) {
        last = -1;
        if (++passes === 2) {
            const [black,white] = goScore(board,size);
            finish((black > white ? label.won : black < white ? label.lost : label.draw) +
                   " · " + label.black + " " + black + " / " + label.white + " " + white);
        }
        return true;
    }
    if (go) {
        const move = goMove(board,history,at,side,size);
        if (!move) return false;
        board = move.next;
        history.add(move.key);
    } else {
        if (at < 0 || at >= board.length || board[at]) return false;
        board[at] = side;
        if (alignment(board,at,side,size).best >= 5) finish(side === 1 ? label.won : label.lost);
        else if (board.every(Boolean)) finish(label.draw);
    }
    last = at;
    passes = 0;
    return true;
}
async function systemMove(ranked) {
    const bridge = window.webkit?.messageHandlers?.gameAI;
    try { return bridge ? await bridge.postMessage(board.join("") + "|" + ranked.map(({at}) => at).join(",")) : -2; }
    catch { return -2; }
}
async function computer(expected) {
    if (expected !== generation) return;
    const ranked = choices(board,history,kind,2,size,passes);
    const mode = levels.value;
    let move = ranked[0]?.at ?? -1;
    if (mode === "easy" && ranked.length > 1 && ranked[0].score < 20000) {
        const candidates = ranked.slice(0,Math.min(7,ranked.length));
        move = candidates[Math.floor(Math.random() * candidates.length)].at;
    }
    if (mode === "system" && ranked.length) {
        const selected = ranked.slice(0,12);
        const result = await systemMove(selected);
        if (expected !== generation) return;
        if (selected.some(({at}) => at === result)) move = result;
        else aiNote = label.fallback;
    }
    if (!play(move,2)) finish(label.draw);
    thinking = false;
    show();
}
function human(at) {
    if (over || thinking) return;
    if (!play(at,1)) { $("status").textContent = label.illegal; return; }
    if (over) { show(); return; }
    aiNote = "";
    thinking = true;
    show();
    const expected = generation;
    setTimeout(() => computer(expected),55);
}
$("level").addEventListener("change",() => { aiNote = ""; show(); });
sizes.addEventListener("change",restart);
$("reset").addEventListener("click",restart);
$("pass").addEventListener("click",() => human(-1));
restart();
