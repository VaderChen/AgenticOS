"use strict";

const locale = (navigator.language || "en").split("-")[0];
const words = JSON.parse(document.getElementById("translations").content.textContent);
const t = words[locale] || words.en;
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const ids = {inbox:0,compose:1,refresh:2,accounts:3,lock:4,"unlock-title":5,"phrase-label":6,"unlock-hint":7,unlock:8,
  "to-label":9,"subject-label":10,"body-label":11,send:12,add:13,"provider-label":14,"email-label":15,
  "imap-port-label":16,"smtp-port-label":17,"secret-label":18,"account-hint":19,"save-account":20,
  "inbox-title":0,"compose-title":1,"accounts-title":45,reply:28,more:29,cancel:33,"confirm-action":34};
Object.entries(ids).forEach(([id,index]) => { $(id).textContent = t[index]; });
document.documentElement.lang = locale === "zh" ? "zh-TW" : (words[locale] ? locale : "en");
$("account-choice").setAttribute("aria-label",t[45]);
const form = $("account-form"), confirm = $("confirm");
const dateFormat = new Intl.DateTimeFormat(navigator.language,{dateStyle:"medium",timeStyle:"short"});
let data = [], current = "", preferred = "", before = null, validity = null;
let busy = false, unlocked = false, section = "unlock", activeMessage = null, wantsSettings = false;
let linkPending = false;
const status = text => { $("status").textContent = text; };
const button = (text,action) => {
  const element = document.createElement("button");
  element.type = "button"; element.textContent = text; element.onclick = action;
  return element;
};
const errors = {locked:39,short_phrase:40,authentication:41,delivery_unknown:42,disabled:43};
const hasDraft = () => $("to").value || $("subject").value || $("body").value;

function view(name) {
  section = name;
  for (const [index,id] of ["unlock-pane","grid","compose-pane","accounts-pane"].entries())
    $(id).hidden = index !== ["unlock","inbox","compose","accounts"].indexOf(name);
  controls();
  if (name === "unlock") $("phrase").focus();
}
function controls() {
  const selected = data.find(account => account.id === current)?.enabled;
  ["inbox","compose","refresh"].forEach(id => { $(id).disabled = busy || !unlocked || !selected; });
  ["accounts","lock"].forEach(id => { $(id).disabled = busy || !unlocked; });
  $("account-choice").hidden = !unlocked || !selected;
  $("unlock").disabled = $("send").disabled = $("save-account").disabled = busy;
  $("more").disabled = busy;
  ["to","subject","body"].forEach(id => { $(id).readOnly = busy; });
}
async function request(message) {
  if (!host) { status(t[46]); return null; }
  if (busy) return null;
  busy = true; controls(); status(t[31]);
  try {
    const raw = await host.postMessage(message);
    const reply = raw.startsWith("E\t") ? {ok:false,code:raw.slice(2)} : JSON.parse(raw);
    if (!reply.ok) {
      if (reply.code === "locked") resetMail();
      status(t[errors[reply.code] ?? 38]); return null;
    }
    status(""); return message === "mail-lock" ? true : reply.value;
  } catch { status(t[38]); return null; }
  finally { busy = false; controls(); }
}
const mail = command => request("mail\n"+JSON.stringify(command));
function ask(text) {
  if (confirm.open) return Promise.resolve(false);
  $("confirm-text").textContent = text; confirm.returnValue = "";
  return new Promise(resolve => {
    confirm.addEventListener("close",() => resolve(confirm.returnValue === "yes"),{once:true});
    confirm.showModal();
  });
}
$("cancel").onclick = () => confirm.close();
$("confirm-action").onclick = () => confirm.close("yes");
function apply(value) {
  data = value.accounts; preferred = value.preferred;
  const selected = data.find(item => item.enabled && item.id === current)
    ?? data.find(item => item.enabled && item.id === preferred)
    ?? data.find(item => item.enabled);
  const next = selected?.id || "";
  if (next !== current) resetInbox();
  current = next;
  $("account-label").textContent = selected?.email || t[45];
  $("account-options").replaceChildren(...data.map(account => {
    const option = button(account.email,() => switchAccount(account.id));
    option.disabled = !account.enabled; return option;
  }));
  $("accounts-list").replaceChildren(...data.map(account => {
    const entry = document.createElement("li"), title = document.createElement("strong"), controls = document.createElement("div");
    title.textContent = account.email + (account.id === preferred ? " · "+t[24] : "");
    controls.className = "actions"; entry.append(title,controls);
    controls.append(
      button(t[account.enabled ? 21 : 22],() => change({op:"set_enabled",id:account.id,enabled:!account.enabled})),
      button(t[23],async () => { if (await ask(t[35])) change({op:"remove",id:account.id}); }),
    );
    if (account.enabled && account.id !== preferred)
      controls.append(button(t[25],() => change({op:"set_default",id:account.id})));
    return entry;
  }));
  controls();
}
async function change(command) {
  const result = await mail(command);
  if (result) { apply(result); openLinkDraft(); }
}
$("unlock-form").onsubmit = async event => {
  event.preventDefault();
  const phrase = $("phrase").value;
  $("phrase").value = "";
  const result = await request("mail-unlock\n"+phrase);
  if (!result) return;
  unlocked = true; apply(result);
  if (openLinkDraft()) return;
  if (wantsSettings || !current) {
    wantsSettings = false; view("accounts"); if (!data.length) showAdd();
  } else await loadInbox(true);
};
function showAdd() { form.hidden = false; $("provider-gmail").focus(); }
$("add").onclick = showAdd;
function providerFields() {
  const custom = form.elements.provider.value === "imap";
  $("servers").hidden = !custom;
  for (const input of $("servers").querySelectorAll("input")) {
    input.disabled = !custom; input.required = custom;
  }
}
$("providers").onchange = providerFields;
providerFields();
form.onsubmit = async event => {
  event.preventDefault();
  if (busy) return;
  const account = Object.fromEntries(new FormData(form));
  if (account.imap_port) account.imap_port = Number(account.imap_port);
  if (account.smtp_port) account.smtp_port = Number(account.smtp_port);
  form.elements.secret.value = "";
  const result = await mail({op:"add",account});
  account.secret = "";
  if (!result) return;
  apply(result); form.reset(); providerFields(); form.hidden = true;
  openLinkDraft();
};
function date(value) { return Number.isFinite(value) ? dateFormat.format(new Date(value*1000)) : ""; }
async function loadInbox(reset) {
  if (!current || busy || (!reset && before === null)) return;
  if (!data.find(account => account.id === current)?.enabled) { view("accounts"); status(t[43]); return; }
  if (reset) {
    resetInbox(); view("inbox");
  }
  const result = await mail({op:"inbox",id:current,before,validity});
  if (!result) return;
  before = result.before ?? null; validity = result.validity;
  $("empty").hidden = !!(result.messages.length || $("list").children.length);
  $("empty").textContent = t[26]; $("more").hidden = before === null;
  for (const mail of result.messages) {
    const row = document.createElement("li"), main = document.createElement("span"), sub = document.createElement("span");
    const open = button("",() => openMessage(mail.uid,open));
    main.className = "line"; main.textContent = mail.subject || "—";
    sub.className = "line sub"; sub.textContent = [mail.from || mail.address,date(mail.date)].filter(Boolean).join(" · ");
    open.classList.toggle("unread",!mail.seen); open.append(main,sub); row.append(open); $("list").append(row);
  }
}
function clearReader() {
  activeMessage = null;
  $("subject-value").textContent = t[27]; $("reply").hidden = true;
  ["from-value","date-value","reader-body","attachment-value"].forEach(id => { $(id).textContent = ""; });
}
function resetInbox() {
  before = validity = null;
  $("list").replaceChildren();
  $("empty").hidden = $("more").hidden = true;
  clearReader();
}
async function openMessage(uid,entry) {
  const result = await mail({op:"read",id:current,uid,validity});
  if (!result) return;
  activeMessage = result;
  $("list").querySelector('[aria-current="true"]')?.removeAttribute("aria-current");
  entry.setAttribute("aria-current","true");
  $("subject-value").textContent = result.subject || "—";
  $("from-value").textContent = [result.from,result.address].filter(Boolean).join(" · ");
  $("date-value").textContent = date(result.date); $("reader-body").textContent = result.body;
  $("attachment-value").textContent = result.attachments ? t[44]+" · "+result.attachments : "";
  $("reply").hidden = !result.reply_to;
}
function compose(reply) {
  if (reply) {
    $("to").value = reply.reply_to;
    $("subject").value = /^re:/i.test(reply.subject) ? reply.subject : "Re: "+reply.subject;
  }
  view("compose"); $("to").focus();
}
function openLinkDraft() {
  if (!linkPending || !unlocked || !current) return false;
  linkPending = false;
  compose(null);
  return true;
}
$("compose").onclick = () => compose(null);
$("reply").onclick = () => compose(activeMessage);
$("compose-form").onsubmit = async event => {
  event.preventDefault();
  if (busy) return;
  const fields = Object.fromEntries(new FormData($("compose-form")));
  if (!(await ask(t[36]+fields.to+"?"))) return;
  const result = await mail({op:"send",id:current,...fields});
  if (!result) return;
  $("compose-form").reset(); view("inbox"); status(t[32]);
};
$("inbox").onclick = $("refresh").onclick = () => loadInbox(true);
$("more").onclick = () => loadInbox(false);
$("accounts").onclick = () => view("accounts");
async function switchAccount(target) {
  $("account-choice").open = false;
  if (busy || target === current || (hasDraft() && !(await ask(t[37])))) return;
  linkPending = false;
  $("compose-form").reset(); current = target; apply({accounts:data,preferred}); loadInbox(true);
}
function resetMail() {
  resetInbox();
  $("account-choice").open = false;
  $("account-label").textContent = t[45];
  $("account-options").replaceChildren();
  $("accounts-list").replaceChildren();
  $("compose-form").reset(); form.reset(); providerFields(); form.hidden = true;
  linkPending = wantsSettings = false;
  unlocked = false; current = preferred = ""; data = []; view("unlock");
}
$("lock").onclick = async () => {
  if (await request("mail-lock")) resetMail();
};
window.addEventListener("agenticos-editor-open",async () => {
  try {
    const raw = await host?.postMessage("mail-draft");
    if (raw === "C" || raw === "E\tlocked") {
      if (unlocked) view("accounts");
      else { wantsSettings = true; $("phrase").focus(); }
      return;
    }
    if (!raw || raw.startsWith("E\t")) return;
    const draft = JSON.parse(raw);
    if (hasDraft() && !(await ask(t[37]))) return;
    for (const id of ["to","subject","body"]) $(id).value = draft[id];
    linkPending = true; wantsSettings = false;
    if (!openLinkDraft() && unlocked) { view("accounts"); if (!data.length) showAdd(); }
  } catch { status(t[38]); }
});
window.addEventListener("agenticos-editor-close",async () => {
  if (host) {
    const close = !busy && (!hasDraft() || await ask(t[37]));
    await host.postMessage(close ? "close" : "stay").catch(() => {});
  }
});
view("unlock");
