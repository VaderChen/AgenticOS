"use strict";
const $ = (id) => document.getElementById(id);
const locale = String(navigator.language || "en").toLowerCase();
const language = locale.startsWith("zh") ? 1 : locale.startsWith("ja") ? 2 : locale.startsWith("ko") ? 3 : 0;
document.documentElement.lang = ["en", "zh-TW", "ja", "ko"][language];
const text = (...values) => values[language];
const levels = $("level");
const sizes = $("board-size");
$("board-size-label").textContent = text("Board size","棋盤大小","盤の大きさ","판 크기");
function option(value, title) {
    const item = document.createElement("option");
    item.value = value;
    item.textContent = title;
    levels.append(item);
}
function makeGrid(container, columns, rows, name, activate) {
    const buttons = [];
    let current = 0;
    container.replaceChildren();
    container.style.setProperty("--cols", columns);
    container.setAttribute("aria-label", name);
    for (let y = 0; y < rows; y++) {
        const row = document.createElement("div");
        row.setAttribute("role", "row");
        for (let x = 0; x < columns; x++) {
            const position = y * columns + x;
            const cell = document.createElement("div");
            cell.setAttribute("role", "gridcell");
            const button = document.createElement("button");
            button.className = "point";
            button.type = "button";
            button.tabIndex = position === current ? 0 : -1;
            button.dataset.position = position;
            button.addEventListener("focus", () => {
                buttons[current].tabIndex = -1;
                current = position;
                button.tabIndex = 0;
            });
            button.addEventListener("click", () => activate(position));
            buttons.push(button);
            cell.append(button);
            row.append(cell);
        }
        container.append(row);
    }
    container.onkeydown = (event) => {
        if (event.defaultPrevented || event.ctrlKey || event.altKey || event.metaKey || event.shiftKey
            || event.composedPath()[0] !== buttons[current]) return;
        const step = { ArrowLeft: [-1,0], ArrowRight: [1,0], ArrowUp: [0,-1], ArrowDown: [0,1] }[event.key];
        if (!step) return;
        const x = current % columns + step[0];
        const y = Math.floor(current / columns) + step[1];
        if (x < 0 || x >= columns || y < 0 || y >= rows) return;
        const next = buttons[y * columns + x];
        const from = buttons[current].getBoundingClientRect();
        const to = next.getBoundingClientRect();
        if (step[0] * (to.x - from.x) + step[1] * (to.y - from.y) <= 0) return;
        event.preventDefault();
        next.focus({ preventScroll: true });
        next.scrollIntoView({ block: "nearest", inline: "nearest" });
    };
    return buttons;
}
