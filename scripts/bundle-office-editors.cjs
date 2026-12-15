"use strict";

// 編輯器使用原始 JS 開發，桌面內嵌可離線使用的編譯結果。
const { spawnSync } = require("node:child_process");
const { createHash } = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");

const root = path.resolve(__dirname, "..");
const checkOnly = process.argv.includes("--check");
const history = "apps/office-suite/edit-history.js";
const ribbon = "apps/office-suite/ribbon.js";
for (const editor of ["apps/office/office.js", "apps/spreadsheet/sheet.js", "apps/table-tools/table.js"]) {
  // 比對桌面組裝後的 HTML，包含共用工具列、搜尋面板和格式標記。
  const read = file => fs.readFileSync(path.join(root, file), "utf8");
  let html = read(path.join(path.dirname(editor), "index.html"))
    .replaceAll("/* AGENTIC_OFFICE_CHROME */", () => read("apps/office-suite/ribbon.css"))
    .replaceAll("<!-- AGENTIC_OFFICE_FIND -->", () => read("apps/office-suite/find.html"));
  if (editor === "apps/office/office.js") html = html.replaceAll("<body>", '<body data-office-format="docx">');
  const bytes = Buffer.byteLength(html);
  if (bytes > 64 * 1024 * 1024) throw Error(editor + " 組裝後的 HTML 超過 WebView 上限 " + bytes + " / 64 MiB");
  const files = editor === "apps/table-tools/table.js" ? [editor] : [history, editor, ribbon, "apps/office-suite/find.js"];
  const source = files.map(read).join("\n");
  const local = process.env.ESBUILD_BINARY_PATH;
  if (local && spawnSync(local, ["--version"], {encoding:"utf8"}).stdout?.trim() !== "0.25.12")
    throw Error("離線封裝需要 esbuild 0.25.12");
  const args = local ? [] : ["exec", "--yes", "--package=esbuild@0.25.12", "--", "esbuild"];
  const built = spawnSync(local || "npm", [...args,
    "--format=iife", "--target=es2022", "--minify", "--charset=utf8", "--legal-comments=none"], {
    cwd: root, maxBuffer: 64 * 1024 * 1024, input: source, encoding: "utf8", stdio: ["pipe", "pipe", "inherit"],
  });
  if (built.error) throw built.error;
  if (built.status !== 0) throw Error("無法封裝 " + editor);
  const hash = createHash("sha256").update(source).digest("hex");
  const result = "// source-sha256 " + hash + "\n" + built.stdout;
  if (Buffer.byteLength(result) > 64 * 1024 * 1024) throw Error("編輯器超出 WebView 腳本容量：" + editor);
  const target = path.join(root, editor.replace(/\.js$/, ".bundle.js"));
  if (checkOnly) {
    if (fs.readFileSync(target, "utf8") !== result) throw Error("編輯器封裝需要更新：" + editor);
  } else {
    fs.writeFileSync(target, result);
  }
}
