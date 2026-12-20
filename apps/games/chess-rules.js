const opponents = (side) => 3 - side;
function adjacent(index, size) {
    const x = index % size;
    const cells = [];
    if (x) cells.push(index - 1);
    if (x + 1 < size) cells.push(index + 1);
    if (index >= size) cells.push(index - size);
    if (index + size < size * size) cells.push(index + size);
    return cells;
}
function group(board, start, size, liberties = new Set()) {
    const stones = [start], seen = new Set(stones);
    const side = board[start];
    for (const stone of stones) for (const point of adjacent(stone, size)) {
        if (!board[point]) liberties.add(point);
        else if (board[point] === side && !seen.has(point)) {
            seen.add(point);
            stones.push(point);
        }
    }
    return { stones, liberties: liberties.size };
}
function goMove(board, history, at, side, size) {
    if (!Number.isInteger(at) || at < 0 || at >= board.length || board[at]) return null;
    const next = board.slice();
    next[at] = side;
    let captured = 0;
    for (const other of adjacent(at, size)) {
        if (next[other] !== opponents(side)) continue;
        const enemy = group(next, other, size);
        if (enemy.liberties) continue;
        captured += enemy.stones.length;
        for (const stone of enemy.stones) next[stone] = 0;
    }
    const own = group(next, at, size), key = next.join("");
    return own.liberties && !history.has(key) ? { next, captured, own, key } : null;
}
function goScore(board, size) {
    const points = [0, 0, 6.5];
    const visited = new Set();
    for (let at = 0; at < board.length; at++) {
        if (board[at]) { points[board[at]]++; continue; }
        if (visited.has(at)) continue;
        const region = [at], borders = new Set();
        visited.add(at);
        for (const cell of region) for (const neighbor of adjacent(cell, size)) {
            if (board[neighbor]) borders.add(board[neighbor]);
            else if (!visited.has(neighbor)) {
                visited.add(neighbor);
                region.push(neighbor);
            }
        }
        if (borders.size === 1) points[[...borders][0]] += region.length;
    }
    return [points[1], points[2]];
}
function alignment(board, at, side, size) {
    const x = at % size, y = Math.floor(at / size);
    let best = 0, score = 0;
    for (const [dx,dy] of [[1,0],[0,1],[1,1],[1,-1]]) {
        let count = 1, ends = 0;
        for (const sign of [-1,1]) {
            let cx = x + dx * sign, cy = y + dy * sign;
            while (cx >= 0 && cy >= 0 && cx < size && cy < size) {
                const value = board[cy * size + cx];
                if (value !== side) { if (!value) ends++; break; }
                count++;
                cx += dx * sign;
                cy += dy * sign;
            }
        }
        best = Math.max(best,count);
        score += ends ? ([0,1,8,48,350,5000][Math.min(count,5)] * ends) : 0;
    }
    return { best, score };
}
// 同一輪評分的盤面不變。相鄰棋群只走訪一次，提子時仍由正式規則算出新盤面。
function goEvaluator(board, history, side, size) {
    const groups = new Array(board.length), key = board.join("");
    const seen = new Uint16Array(board.length), allies = [];
    return at => {
        const neighbors = adjacent(at,size);
        const eye = neighbors.every(index => board[index] === side);
        let liberties = 0, stones = 1;
        allies.length = 0;
        for (const index of neighbors) {
            if (!board[index]) {
                seen[index] = at+1;
                liberties++;
                continue;
            }
            let chain = groups[index];
            if (!chain) {
                const empty = new Set();
                const members = group(board,index,size,empty).stones;
                chain = {empty,count:members.length};
                for (const member of members) groups[member] = chain;
            }
            if (board[index] !== side) {
                if (chain.empty.size !== 1) continue;
                const move = goMove(board,history,at,side,size);
                return move && {captured:move.captured, liberties:move.own.liberties,
                                stones:move.own.stones.length, eye};
            }
            if (!allies.includes(chain)) allies.push(chain);
        }
        // 計分最多只看六口氣。相連的己方棋群可能共用氣，落子處不再是氣。
        for (const chain of allies) {
            stones += chain.count;
            for (const point of chain.empty) {
                if (liberties >= 6) break;
                if (point === at || seen[point] === at+1) continue;
                seen[point] = at+1;
                liberties++;
            }
        }
        if (!liberties || history.has(key.slice(0,at)+side+key.slice(at+1))) return null;
        return {captured:0, liberties, stones, eye};
    };
}
function* rankMoves(board, history, game, side, size, passes) {
    const evaluate = game === "go" ? goEvaluator(board,history,side,size) : null;
    const ranked = [], middle = (size - 1) / 2;
    for (let at = 0; at < board.length; at++) {
        if (at && at % 8 === 0) yield;
        if (board[at]) continue;
        const x = at % size, y = Math.floor(at / size);
        let score = (size - Math.abs(x-middle) - Math.abs(y-middle)) / size;
        if (game === "go") {
            const play = evaluate(at);
            if (!play) continue;
            score += play.captured * 24 + Math.min(play.liberties,6)
                - (play.eye ? 45 : 0) - (play.liberties === 1 ? play.stones * 9 : 0);
        } else {
            const own = alignment(board,at,side,size), rival = alignment(board,at,opponents(side),size);
            score += own.best >= 5 ? 40000 : rival.best >= 5 ? 20000 : own.score + rival.score * .9;
        }
        ranked.push({ at, score });
    }
    if (game === "go") {
        const totals = passes ? goScore(board,size) : null;
        const leading = totals && totals[side-1] > totals[opponents(side)-1];
        ranked.push({ at: -1, score: leading ? 10 : -10 });
    }
    return ranked.sort((a,b) => b.score - a.score || a.at - b.at);
}

function choices(...args) {
    const moves = rankMoves(...args);
    let state;
    do { state = moves.next(); } while (!state.done);
    return state.value;
}

function notation(at,n) {
    return at === -1 ? "pass" : String.fromCharCode(65 + at % n) + (n - Math.floor(at / n));
}

// 回放沿用落子與計分規則。每個快照只保存盤面、落子與提子數，不保留 AI 狀態。
function replayBoard(record,game,allowed) {
    const [name,width,...moves] = record.split(/[ \t\r\n\f]+/).filter(Boolean);
    if (name !== game || !allowed.includes(width) || moves.length > 4096 ||
        new TextEncoder().encode(record).length > 24576) throw 0;
    const n = Number(width);
    let cells = new Uint8Array(n*n), winner = null, score = null;
    const history = new Set([cells.join("")]), captures = [0,0];
    const frames = [{cells,at:-1,captures:[0,0]}];
    // 試下時沿用已驗證的盤面與劫爭歷史，每次只計算新增的一手。
    function append(token) {
        const index = frames.length-1;
        if (index >= 4096) throw 0;
        const side = 1 + index % 2;
        if (winner) throw index+1;
        let at = -1;
        if (game === "go" && /^pass$/i.test(token)) {
            if (index && frames[index].at === -1) {
                score = goScore(cells,n);
                winner = score[0] > score[1] ? 1 : 2;
            }
        } else {
            if (!/^[a-s][1-9][0-9]?$/i.test(token)) throw index+1;
            const x = token.toUpperCase().charCodeAt(0)-65, y = n-Number(token.slice(1));
            at = y*n+x;
            if (x >= n || y < 0 || cells[at]) throw index+1;
            if (game === "go") {
                const move = goMove(cells,history,at,side,n);
                if (!move) throw index+1;
                captures[side-1] += move.captured;
                history.add(move.key);
                cells = move.next;
            } else {
                cells = cells.slice();
                cells[at] = side;
                if (alignment(cells,at,side,n).best >= 5) winner = side;
                else if (index+1 === cells.length) winner = 3;
            }
        }
        frames.push({cells,at,captures:captures.slice(),winner,score});
    }
    function pop() {
        if (frames.length <= 1) return;
        const removed = frames.pop(), current = frames.at(-1);
        if (game === "go" && removed.at >= 0) history.delete(removed.cells.join(""));
        cells = current.cells;
        [captures[0],captures[1]] = current.captures;
        winner = current.winner;
        score = current.score;
    }
    moves.forEach(append);
    return {n,frames,append,pop};
}
