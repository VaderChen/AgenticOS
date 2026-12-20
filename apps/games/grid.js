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
    // 所有交叉點共用處理函式，避免為每格保留兩個閉包。
    function focusPoint() {
        const index = Number(this.dataset.position);
        if (index === current) return;
        buttons[current].tabIndex = -1;
        current = index;
        this.tabIndex = 0;
    }
    function playPoint() { activate(Number(this.dataset.position)); }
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
            button.addEventListener("focus", focusPoint);
            button.addEventListener("click", playPoint);
            buttons.push(button);
            cell.append(button);
            row.append(cell);
        }
        container.append(row);
    }
    container.onkeydown = (event) => {
        if (event.defaultPrevented || event.altKey || event.shiftKey
            || event.composedPath()[0] !== buttons[current]) return;
        const edge = event.key === "Home" || event.key === "End";
        const whole = event.ctrlKey || event.metaKey;
        if (!edge && whole) return;
        const x = current % columns, y = Math.floor(current / columns);
        const step = { ArrowLeft: [-1,0], ArrowRight: [1,0], ArrowUp: [0,-1], ArrowDown: [0,1],
            Home: [-x,whole ? -y : 0], End: [columns-1-x,whole ? rows-1-y : 0] }[event.key];
        if (!step) return;
        const nx=x+step[0], ny=y+step[1];
        if (nx < 0 || nx >= columns || ny < 0 || ny >= rows) return;
        const next = buttons[ny * columns + nx];
        if (!edge) {
            const from = buttons[current].getBoundingClientRect();
            const to = next.getBoundingClientRect();
            if (step[0] * (to.x - from.x) + step[1] * (to.y - from.y) <= 0) return;
        }
        event.preventDefault();
        next.focus({ preventScroll: true });
        next.scrollIntoView({ block: "nearest", inline: "nearest" });
    };
    return buttons;
}
