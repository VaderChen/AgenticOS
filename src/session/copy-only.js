"use strict";
// 僅隨原生桌面的內建唯寫工具載入。每次只交付字串，成功與否由桌面回覆。
(() => {
  const host = window.webkit?.messageHandlers?.documentEditor;
  if (!host) return;
  async function writeText(text) {
    if (typeof text !== "string" || !text || text.includes("\0") ||
        text.length > 16384 || new TextEncoder().encode(text).length > 16384)
      throw new Error("剪貼簿內容無效或超過 16 KiB");
    if (await host.postMessage("clip\n" + text) !== "OK")
      throw new Error("桌面未接受複製要求");
  }
  Object.defineProperty(navigator, "clipboard", {value: Object.freeze({writeText})});
})();
