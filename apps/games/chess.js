const kind = document.body.dataset.game;
const go = kind === "go";
const labels = JSON.parse($("translations").content.textContent);
const label = Object.fromEntries(Object.entries(labels).map(([key,values]) => [key,values[language]]));
const title = label[kind];
document.querySelector("h1").textContent = title;
$("level-label").textContent = label.opponent;
$("reset").textContent = label.reset;
$("pass").textContent = label.pass;
$("pass").hidden = !go;
option("easy",label.easy);
option("normal",label.normal);
option("system",label.system);
option("local",label.local);
const twoPlayers = () => levels.value === "local";
levels.value = "normal";

const turns = [], moves = [];
const undo = $("undo");
undo.hidden = false;
undo.textContent = label.undo;
undo.setAttribute("aria-keyshortcuts","Control+Z Meta+Z");
const boardElement = $("board");
let nextSide, size, points, board, history, last, passes, over, thinking, generation = 0, outcome;
let aiNote = "";
function detail() {
    if (aiNote) return aiNote;
    if (levels.value === "system") return label.connected;
    return go ? label.goRules : label.gomokuRules;
}
function show() {
    undo.disabled = turns.length === 0;
    reviewButton.disabled = thinking;
    const turn = twoPlayers() ? (nextSide === 1 ? label.blackTurn : label.whiteTurn) : label.turn;
    const passed = passes ? (nextSide === 1 ? label.white : label.black) + " " + label.passed + " · " : "";
    $("status").textContent = over ? outcome : passed + (thinking ? label.thinking : turn);
    $("working").hidden = !thinking;
    $("detail").textContent = detail();
    boardElement.setAttribute("aria-busy",String(thinking));
    $("pass").disabled = over || thinking;
    for (let index = 0; index < board.length; index++) {
        const button = points[index], side = board[index];
        button.dataset.side = side;
        button.dataset.last = index === last;
        const coordinate = notation(index,size);
        button.setAttribute("aria-label",coordinate + " · " + (side === 1 ? label.black : side === 2 ? label.white : label.empty));
        button.setAttribute("aria-disabled",String(Boolean(side || over || thinking)));
    }
}
function restart() {
    nextSide = 1;
    turns.length = moves.length = 0;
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
function blackWin() { return twoPlayers() ? label.blackWon : label.won; }
function play(at, side) {
    if (at === -1 && go) {
        last = -1;
        if (++passes === 2) {
            const [black,white] = goScore(board,size);
            finish((black > white ? blackWin() : black < white ? label.lost : label.draw) +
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
        if (alignment(board,at,side,size).best >= 5) finish(side === 1 ? blackWin() : label.lost);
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
    if (!place(move)) finish(label.draw);
    thinking = false;
    show();
}
// 每手保存一次，雙人可逐手撤回，電腦對局則回到上次黑棋落子前。
function place(at) {
    const turn = {board:board.slice(),last,passes,note:aiNote,historySize:history.size,at,side:nextSide};
    if (!play(at,nextSide)) return false;
    turns.push(turn);
    moves.push(at);
    // 成對淘汰，確保最舊的一筆仍是黑棋。
    if (turns.length > 128) turns.splice(0,2);
    nextSide = opponents(nextSide);
    return true;
}
function undoTurn() {
    const previousLength = turns.length;
    let turn = turns.pop();
    if (!twoPlayers() && turn?.side === 2) turn = turns.pop();
    if (!turn) return;
    moves.length -= previousLength-turns.length;
    generation++;
    nextSide = turn.side;
    board = turn.board;
    last = turn.last;
    passes = turn.passes;
    aiNote = levels.value === "system" ? turn.note : "";
    if (go) for (const key of Array.from(history).slice(turn.historySize)) history.delete(key);
    over = thinking = false;
    outcome = "";
    show();
    if (turn.at >= 0) points[turn.at].focus({preventScroll:true});
    else $("pass").focus();
}
undo.addEventListener("click",undoTurn);
document.addEventListener("keydown",event => {
    if (review.open || event.defaultPrevented || event.altKey || event.shiftKey || !(event.ctrlKey || event.metaKey)
        || event.key.toLowerCase() !== "z" || !turns.length) return;
    event.preventDefault();
    if (!event.repeat) undoTurn();
});
function continueGame() {
    aiNote = "";
    thinking = !over && !twoPlayers() && nextSide === 2;
    show();
    if (thinking) {
        const expected = generation;
        setTimeout(() => computer(expected),55);
    }
}
function human(at) {
    if (over || thinking) return;
    if (!place(at)) { $("status").textContent = label.illegal; return; }
    continueGame();
}
levels.addEventListener("change",() => {
    // 更換對手時保留棋局，撤銷舊對手尚未送回的白棋。
    generation++;
    continueGame();
});
sizes.addEventListener("change",restart);
$("reset").addEventListener("click",restart);
$("pass").addEventListener("click",() => human(-1));

const review = document.createElement("dialog");
review.id = "review";
review.setAttribute("aria-label",label.review);
review.style.cssText = "color:inherit;background:var(--aos-surface,Canvas);border:1px solid var(--aos-border,#9eb3c7);border-radius:14px;width:min(96vw,42rem);max-width:96vw;max-height:96dvh;padding:12px";
const reviewButton = document.createElement("button");
reviewButton.type = "button";
reviewButton.id = "review-open";
reviewButton.className = "control aos-button";
reviewButton.textContent = label.review;
$("pass").before(reviewButton);
review.innerHTML = '<header><h1></h1><button class="control aos-button" id="review-close"></button></header>' +
    '<p id="review-info" role="status" style="margin:.5rem 0"></p>' +
    '<div id="review-grid" role="grid" class="game-grid" style="width:min(100%,max(15rem,calc(96dvh - 17rem)));margin:auto"></div>' +
    '<div style="display:flex;align-items:center;gap:8px;margin:.6rem 0"><button class="control aos-button" id="review-back">‹</button>' +
    '<input type="range" min="0" step="1" id="review-step" style="min-width:0;flex:1"><output for="review-step"></output>' +
    '<button class="control aos-button" id="review-next">›</button></div>' +
    '<div class="controls" style="margin-bottom:.5rem"><button class="control aos-button" id="branch"></button>' +
    '<button class="control aos-button" id="branch-undo" hidden></button><button class="control aos-button" id="branch-pass" hidden></button></div>' +
    '<div style="display:flex;gap:8px"><input type="text" autocomplete="off" spellcheck="false" id="review-text" maxlength="24576" style="flex:1;min-width:0;font:inherit;padding:6px">' +
    '<button class="control aos-button" id="review-load"></button></div><p role="alert" id="review-error"></p>';
document.body.append(review);
const scrub = $("review-step"), record = $("review-text");
review.querySelector("h1").textContent = title+" · "+label.review;
$("review-close").textContent = label.close;
$("review-load").textContent = label.load;
for (const [element,name] of [[record,label.record],[scrub,label.review],[$("review-back"),label.previous],[$("review-next"),label.next]]) {
    element.title = name;
    element.setAttribute("aria-label",name);
}
const branch = $("branch"), trialUndo = $("branch-undo"), trialPass = $("branch-pass");
trialUndo.textContent = label.undo;
trialPass.textContent = label.pass;
let replay, tiles, original = null, loaded = "";
function trialMode() {
    const trial = !!original;
    branch.textContent = trial ? label.original : label.branch;
    trialUndo.hidden = !trial;
    trialPass.hidden = !trial || !go;
    record.readOnly = trial;
    $("review-load").hidden = trial;
    scrub.disabled = trial;
    $("review-error").textContent = "";
}
function updateTrial() {
    record.value = prefix(replay.frames.length-1);
    scrub.max = replay.frames.length-1;
    $("review-error").textContent = "";
    seek(replay.frames.length-1);
}
function tryMove(at) {
    if (!original || replay.frames.at(-1).winner) return;
    try {
        replay.append(notation(at,replay.n));
    } catch (step) {
        if (typeof step !== "number") throw step;
        $("review-error").textContent = step ? label.illegal+" · #"+step : label.recordError;
        return;
    }
    updateTrial();
}
branch.onclick = ()=>{
    if (original) {
        const {source,step} = original;
        original = null;
        replay = source;
        record.value = loaded;
        trialMode();
        scrub.max = replay.frames.length-1;
        seek(step);
        scrub.focus();
    } else {
        const step = scrub.valueAsNumber;
        original = {source:replay,step};
        replay = replayBoard(prefix(step),kind,[String(replay.n)]);
        trialMode();
        updateTrial();
        tiles.find(b=>b.tabIndex===0)?.focus({preventScroll:true});
    }
};
record.oninput = ()=>seek(scrub.valueAsNumber);
trialUndo.onclick = ()=>{
    if (!original || replay.frames.length-1 <= original.step) return;
    replay.pop();
    updateTrial();
};
trialPass.onclick = ()=>tryMove(-1);
function seek(index) {
    scrub.value = index;
    const step = scrub.valueAsNumber, frame = replay.frames[step];
    const trial = !!original;
    branch.disabled = !trial && (record.value!==loaded || !!frame.winner || step>=4096);
    confirmReplace.hidden = cancelReplace.hidden = true;
    resume.hidden = false;
    saveFile.disabled = !trial && record.value !== loaded;
    resume.disabled = saveFile.disabled || !!frame.winner || step >= 4096;
    openFile.disabled = trial;
    trialUndo.disabled = !trial || step <= original.step;
    trialPass.disabled = !!frame.winner || step>=4096;
    $("review-back").disabled = trial || step === 0;
    $("review-next").disabled = trial || step === replay.frames.length-1;
    review.querySelector("output").value = step+" / "+scrub.max;
    const parts = [step ? (step%2 ? label.black : label.white)+" "+
        (frame.at < 0 ? label.passed : notation(frame.at,replay.n)) : label.start];
    if (trial) {
        parts.unshift(label.variation+" +"+(step-original.step));
        if (!frame.winner) parts.push(step%2 ? label.whiteTurn : label.blackTurn);
    }
    if (go) parts.push(label.captured+" · "+label.black+" "+frame.captures[0]+" / "+label.white+" "+frame.captures[1]);
    if (frame.winner) parts.push([null,label.blackWon,label.lost,label.draw][frame.winner]);
    if (frame.score) parts.push(label.black+" "+frame.score[0]+" / "+label.white+" "+frame.score[1]);
    $("review-info").textContent = parts.join("　");
    tiles.forEach((button,i)=>{
        const side = frame.cells[i];
        const available = trial && !frame.winner && step<4096 && !side;
        button.setAttribute("aria-disabled",String(!available));
        button.style.cursor = available ? "pointer" : "default";
        if (button.dataset.side !== String(side)) {
            button.dataset.side = side;
            button.setAttribute("aria-label",notation(i,replay.n)+" · "+[label.empty,label.black,label.white][side]);
        }
        const active = frame.at === i;
        if (active !== (button.dataset.last === "true")) button.dataset.last = active;
    });
}
function loadRecord(source = record.value) {
    try {
        replay = replayBoard(source,kind,Array.from(sizes.options,o=>o.value));
    } catch (step) {
        if (typeof step !== "number") throw step;
        $("review-error").textContent = step ? label.illegal+" · #"+step : label.recordError;
        return;
    }
    $("review-error").textContent = "";
    loaded = record.value = prefix(replay.frames.length-1);
    trialMode();
    if (tiles?.length !== replay.n*replay.n) {
        tiles = makeGrid($("review-grid"),replay.n,replay.n,label.review,tryMove);
        for (const button of tiles) {
            button.innerHTML = '<span class="stone" aria-hidden="true"></span>';
        }
    }
    scrub.max = replay.frames.length-1;
    seek(replay.frames.length-1);
}
reviewButton.onclick = ()=>{
    record.value = [kind,size,...moves.map(at=>notation(at,size))].join(" ");
    loadRecord();
    review.showModal();
    scrub.focus();
};
$("review-close").onclick = ()=>review.close();
review.onclose = ()=>{
    original = replay = tiles = null;
    loaded = "";
    $("review-grid").replaceChildren();
    record.value = "";
};
$("review-load").onclick = ()=>loadRecord();
const actions = document.createElement("div");
actions.className = "controls";
actions.style.cssText = "margin-top:.5rem;flex-wrap:wrap";
$("review-error").before(actions);
function action(id, caption, click) {
    const button = document.createElement("button");
    button.id = "review-"+id;
    button.className = "control aos-button";
    button.textContent = caption;
    button.onclick = click;
    actions.append(button);
    return button;
}
function prefix(step) {
    return [kind,replay.n,...replay.frames.slice(1,step+1).map(f=>notation(f.at,replay.n))].join(" ");
}
const files = window.webkit?.messageHandlers?.documentEditor;
const openFile = action("file",label.openFile,()=>pickRecord(false));
const saveFile = action("save",label.saveStep,()=>pickRecord(true));
openFile.hidden = saveFile.hidden = !files;
review.oncancel = event=>{ if (review.inert) event.preventDefault(); };
async function pickRecord(save) {
    if (review.inert) return;
    review.inert = true;
    const status = $("review-error");
    status.textContent = "";
    try {
        const reply = await files.postMessage(save ? "copy\ntxt\n"+prefix(scrub.valueAsNumber) : "open");
        if (reply === "C") return;
        if (!save && reply.startsWith("D\t") && reply.includes("\n")) loadRecord(reply.slice(reply.indexOf("\n")+1));
        else if (save && /^[SU]\t/.test(reply)) status.textContent = reply[0]==="S" ? label.savedRecord : label.syncWarning;
        else status.textContent = label.fileError;
    } catch {
        status.textContent = label.fileError;
    } finally {
        review.inert = false;
        (save ? saveFile : openFile).focus();
    }
}
const resume = action("resume",label.resume,()=>{
    if (!moves.length) return resumeGame();
    resume.hidden = true;
    confirmReplace.hidden = cancelReplace.hidden = false;
    cancelReplace.focus();
});
const confirmReplace = action("confirm",label.replace,resumeGame);
const cancelReplace = action("cancel",label.cancelAction,()=>seek(scrub.valueAsNumber));
function resumeGame() {
    if (resume.disabled) return;
    const steps = replay.frames.slice(1,scrub.valueAsNumber+1);
    sizes.value = String(replay.n);
    restart();
    for (const frame of steps) place(frame.at);
    review.close();
    continueGame();
}
record.onfocus = ()=>record.select();
record.onkeydown = event=>{ if (!original && event.key==="Enter" && !event.isComposing) loadRecord(); };
scrub.oninput = ()=>seek(scrub.valueAsNumber);
$("review-back").onclick = ()=>seek(scrub.valueAsNumber-1);
$("review-next").onclick = ()=>seek(scrub.valueAsNumber+1);
restart();
