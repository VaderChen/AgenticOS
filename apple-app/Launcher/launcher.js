"use strict";

const byID = (id) => document.getElementById(id);
const environments = byID("environments");
const settings = byID("settings");
const status = byID("status");
const pages = ["interface", "environment", "about"];
const resolution = byID("environment-resolution");
let current = null;
let renderedRows = "";

function send(action, value) {
  window.webkit.messageHandlers.agenticOS.postMessage({ action, value });
}

function showPage(name) {
  for (const page of pages) {
    const selected = page === name;
    byID(page).hidden = !selected;
    byID(page + "-page").setAttribute("aria-pressed", String(selected));
  }
}

byID("install-agenticos").addEventListener("click", () => send("install", ""));
byID("app-settings").addEventListener("click", () => {
  showPage("interface");
  settings.showModal();
});
for (const page of pages) {
  byID(page + "-page").addEventListener("click", () => showPage(page));
}
byID("appearance-language").addEventListener("change", (event) => send("language", event.target.value));
byID("appearance-palette").addEventListener("change", (event) => send("palette", event.target.value));
resolution.addEventListener("change", () => send("resolution", resolution.value));

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function rowButton(action, label, accessible, row, disabled) {
  const button = element("button", "", label);
  button.type = "button";
  button.id = action + "-environment-" + row.id;
  button.disabled = disabled;
  button.setAttribute("aria-label", accessible);
  button.addEventListener("click", () => send(action, row.id));
  return button;
}

function renderRows(state) {
  const fingerprint = JSON.stringify([state.rows, state.busy, state.starting]);
  if (fingerprint === renderedRows) return;
  renderedRows = fingerprint;
  const focused = environments.contains(document.activeElement) ? document.activeElement.id : "";
  const fragment = document.createDocumentFragment();
  for (const row of state.rows) {
    const item = element("li", "environment");
    const copy = element("div", "environment-copy");
    copy.append(element("h2", "", row.name));
    if (row.detail) copy.append(element("p", "detail", row.detail));
    if (row.issue) copy.append(element("p", "detail issue", row.issue));
    const actions = element("div", "actions");
    const label = state.starting === row.id ? state.labels["驗證中"] : state.labels["啟動"];
    actions.append(rowButton("start", label, row.startLabel, row, state.busy || !row.canStart));
    actions.append(rowButton("delete", state.labels["刪除"], row.deleteLabel, row, state.busy));
    item.append(copy, actions);
    fragment.append(item);
  }
  environments.replaceChildren(fragment);
  if (focused) (byID(focused) || byID("install-agenticos")).focus();
}

window.renderLauncher = function (state) {
  if (!state || state.language === undefined) return;
  const languageChanged = current?.locale !== state.locale;
  current = state;
  document.documentElement.lang = state.locale;
  document.documentElement.dataset.palette = state.palette;
  document.querySelector('meta[name="color-scheme"]').content = state.palette === "dark" ? "dark" : "light";
  if (languageChanged) {
    renderedRows = "";
    const options = state.resolutions.map(({ value, label }) => {
      const option = element("option", "", label);
      option.value = value;
      return option;
    });
    resolution.replaceChildren(...options);
    document.querySelectorAll("[data-label]").forEach((node) => {
      node.textContent = state.labels[node.dataset.label] || node.dataset.label;
    });
    document.querySelectorAll("[data-accessible]").forEach((node) => {
      const label = state.labels[node.dataset.accessible] || node.dataset.accessible;
      node.setAttribute("aria-label", label);
      if (node.id === "app-settings") node.title = label;
    });
  }
  byID("appearance-language").value = state.language;
  byID("appearance-palette").value = state.palette;
  resolution.value = state.resolution;
  byID("version").textContent = state.version;
  byID("install-label").textContent = state.labels[state.installing ? "安裝中" : "安裝"];
  byID("install-agenticos").disabled = !state.loaded || state.busy;
  byID("install-hint").textContent = state.installHint;
  byID("empty").hidden = !state.loaded || state.rows.length !== 0;
  environments.hidden = state.rows.length === 0;
  status.dataset.error = String(Boolean(state.notice));
  status.textContent = state.notice || (state.loaded ? "" : state.labels["正在讀取已安裝的環境"]);
  status.hidden = !status.textContent;
  renderRows(state);
};
