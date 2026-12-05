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
function group(board, start, size) {
    const stones = [start], seen = new Set(stones), liberties = new Set();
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
function choices(board, history, game, side, size, passes) {
    const ranked = [], middle = (size - 1) / 2;
    for (let at = 0; at < board.length; at++) {
        if (board[at]) continue;
        const x = at % size, y = Math.floor(at / size);
        let score = (size - Math.abs(x-middle) - Math.abs(y-middle)) / size;
        if (game === "go") {
            const play = goMove(board,history,at,side,size);
            if (!play) continue;
            const eye = adjacent(at,size).every((index) => board[index] === side);
            score += play.captured * 24 + Math.min(play.own.liberties,6)
                - (eye ? 45 : 0) - (play.own.liberties === 1 ? play.own.stones.length * 9 : 0);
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
