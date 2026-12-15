"use strict";

const locale = (navigator.language || "en").split("-")[0];
const words = JSON.parse(document.getElementById("translations").content.textContent);
const t = words[locale] || words.en;
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const ids = {inbox:0,compose:1,refresh:2,accounts:3,lock:4,"unlock-title":5,"phrase-label":6,"unlock-hint":7,unlock:8,
  "to-label":9,"cc-label":65,"bcc-label":66,"subject-label":10,"body-label":11,send:12,add:13,"provider-label":14,"email-label":15,
  "imap-port-label":16,"smtp-port-label":17,"secret-label":18,"account-hint":19,"save-account":20,
  "compose-title":1,"accounts-title":45,reply:28,more:29,cancel:33,"confirm-action":34,
  search:48,attach:53,forget:54};
Object.entries(ids).forEach(([id,index]) => { $(id).textContent = t[index]; });
document.documentElement.lang = locale === "zh" ? "zh-TW" : (words[locale] ? locale : "en");
$("account-choice").setAttribute("aria-label",t[45]);
$("folder").setAttribute("aria-label",t[47]);
$("search-query").setAttribute("aria-label",t[49]);
$("search-query").placeholder = t[49];
const form = $("account-form"), confirm = $("confirm");
const dateFormat = new Intl.DateTimeFormat(navigator.language,{dateStyle:"medium",timeStyle:"short"});
let data = [], current = "", preferred = "", before = null, validity = null;
let folder = "INBOX", query = "", attachments = [], replyId = null;
let busy = false, unlocked = false, activeMessage = null, wantsSettings = false;
let linkPending = false;
let resolveConfirmation = null;
const status = text => { $("status").textContent = text; };
const button = (text,action) => {
  const element = document.createElement("button");
  element.type = "button"; element.textContent = text; element.onclick = action;
  return element;
};
const errors = {locked:39,short_phrase:40,authentication:41,delivery_unknown:42,disabled:43,
  search_charset:56,message_limit:57,attachment_input:58,attachment_limit:59,attachment_save:60,changed:61,flag_read_only:62};
const recipientFields = ["to","cc","bcc"];
const draftFields = [...recipientFields,"subject","body"];
const hasDraft = () => draftFields.some(id => $(id).value) || attachments.length;

function view(name) {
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
  for (const id of ["more","folder","search","seen","attach","forget"]) $(id).disabled = busy;
  draftFields.forEach(id => { $(id).readOnly = busy; });
}
async function request(message) {
  if (!host) { status(t[46]); return null; }
  if (busy) return null;
  busy = true; controls(); status(t[31]);
  try {
    const raw = await host.postMessage(message);
    if (raw === "C") { status(""); return null; }
    if (raw.startsWith("A\t")) { status(""); return raw.slice(2); }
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
  $("confirm-text").textContent = text;
  return new Promise(resolve => {
    resolveConfirmation = resolve;
    confirm.showModal();
  });
}
function finishConfirmation(accepted) {
  confirm.close();
  const resolve = resolveConfirmation;
  resolveConfirmation = null;
  resolve?.(accepted);
}
$("cancel").onclick = () => finishConfirmation(false);
$("confirm-action").onclick = () => finishConfirmation(true);
confirm.oncancel = event => {
  event.preventDefault();
  finishConfirmation(false);
};
function apply(value) {
  data = value.accounts; preferred = value.preferred;
  const selected = data.find(item => item.enabled && item.id === current)
    ?? data.find(item => item.enabled && item.id === preferred)
    ?? data.find(item => item.enabled);
  const next = selected?.id || "";
  if (next !== current) resetMailbox();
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
  } else await reloadMailboxes();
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
  if (!openLinkDraft()) await reloadMailboxes();
};
function date(value) { return Number.isFinite(value) ? dateFormat.format(new Date(value*1000)) : ""; }
function setFolders(items) {
  $("folder").replaceChildren(...items.map(item => new Option(item.kind === "inbox" ? t[0] : item.name,item.id)));
  $("folder").value = folder;
}
function resetMailbox() {
  folder = "INBOX"; query = $("search-query").value = "";
  setFolders([{kind:"inbox",id:folder}]); resetInbox();
}
async function reloadMailboxes() {
  if (!current || busy) return;
  const result = await mail({op:"folders",id:current});
  if (!unlocked) return;
  if (result) {
    if (!result.folders.some(item => item.id === folder)) resetMailbox();
    setFolders(result.folders);
  }
  if (await loadInbox(true) && result?.truncated) status(t[64]);
}
async function loadInbox(reset) {
  if (!current || busy || (!reset && before === null)) return;
  if (!data.find(account => account.id === current)?.enabled) { view("accounts"); status(t[43]); return; }
  if (reset) {
    resetInbox(); view("inbox");
  }
  const result = await mail({op:"inbox",id:current,folder,query,before,validity});
  if (!result) return;
  before = result.before ?? null; validity = result.validity;
  $("empty").hidden = !!(result.messages.length || $("list").children.length);
  $("empty").textContent = t[query ? 50 : 26]; $("more").hidden = before === null;
  for (const mail of result.messages) {
    const row = document.createElement("li"), main = document.createElement("span"), sub = document.createElement("span");
    const open = button("",() => openMessage(mail.uid,open));
    main.className = "line"; main.textContent = mail.subject || "—";
    sub.className = "line sub"; sub.textContent = [mail.from || mail.address,date(mail.date)].filter(Boolean).join(" · ");
    open.classList.toggle("unread",!mail.seen); open.append(main,sub); row.append(open); $("list").append(row);
  }
  return true;
}
function clearReader() {
  activeMessage = null;
  $("subject-value").textContent = t[27]; $("reply").hidden = true;
  $("seen").hidden = $("attachment-list").hidden = true;
  ["from-value","date-value","reader-body","attachment-value","attachment-list"].forEach(id => { $(id).textContent = ""; });
}
function resetInbox() {
  before = validity = null;
  $("list").replaceChildren();
  $("empty").hidden = $("more").hidden = true;
  clearReader();
}
async function openMessage(uid,entry) {
  const key = {id:current,folder,uid,validity};
  const result = await mail({op:"read",...key});
  if (!result) return;
  activeMessage = {...result,key,entry};
  $("list").querySelector('[aria-current="true"]')?.removeAttribute("aria-current");
  entry.setAttribute("aria-current","true");
  $("subject-value").textContent = result.subject || "—";
  $("from-value").textContent = [result.from,result.address].filter(Boolean).join(" · ");
  $("date-value").textContent = date(result.date); $("reader-body").textContent = result.body;
  const files = result.attachments;
  $("attachment-value").textContent = files.length
    ? t[44]+" · "+result.attachment_count + (result.attachment_count > files.length ? " · "+t[63] : "")
    : "";
  $("attachment-list").hidden = !files.length;
  $("attachment-list").replaceChildren(...files.map(file => {
    const item = document.createElement("li");
    item.append(button(file.name,async () => {
      const command = JSON.stringify({op:"save_attachment",...key,index:file.index});
      if (await request("mail-save\n"+file.name+"\n"+command)) status(t[55]);
    }));
    return item;
  }));
  $("reply").hidden = !result.reply_to;
  updateSeen(result.seen);
}
function updateSeen(seen) {
  activeMessage.seen = seen;
  activeMessage.entry.classList.toggle("unread",!seen);
  $("seen").hidden = false; $("seen").textContent = t[seen ? 52 : 51];
}
$("seen").onclick = async () => {
  if (!activeMessage) return;
  const result = await mail({op:"set_seen",...activeMessage.key,seen:!activeMessage.seen});
  if (result) updateSeen(result.seen);
};
function compose(reply) {
  if (reply) {
    replyId = reply.reply_id;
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
$("reply").onclick = async () => {
  if (!activeMessage || busy || (hasDraft() && !(await ask(t[37])))) return;
  const reply = activeMessage;
  if (await clearDraft()) compose(reply);
};
function setAttachments(items) {
  attachments = items;
  $("draft-attachments").replaceChildren(...items.map(name => {
    const item = document.createElement("li"); item.textContent = name; return item;
  }));
  $("forget").hidden = $("draft-attachments").hidden = !items.length;
}
$("attach").onclick = async () => {
  const encoded = await request("mail-attach");
  if (!encoded) return;
  const decode = new TextDecoder();
  setAttachments(encoded.trimEnd().split("\n").map(hex =>
    decode.decode(Uint8Array.from(hex.match(/../g), octet => parseInt(octet,16)))));
};
$("forget").onclick = async () => {
  if (await request("mail-forget")) setAttachments([]);
};
function resetDraft() {
  $("compose-form").reset(); replyId = null; setAttachments([]);
}
async function clearDraft() {
  if (attachments.length && !(await request("mail-forget"))) return false;
  resetDraft();
  return true;
}
$("compose-form").onsubmit = async event => {
  event.preventDefault();
  if (busy) return;
  const fields = Object.fromEntries(new FormData($("compose-form")));
  if (!fields.body.trim() && !attachments.length) { status(t[38]); $("body").focus(); return; }
  const seen = new Set(), lines = [];
  for (const id of recipientFields) {
    if (!fields[id]) continue;
    const addresses = fields[id].split(",").map(value => value.trim());
    for (const address of addresses) {
      const key = address.toLowerCase();
      if (seen.has(key) || seen.size >= 20) { status(t[67]); $(id).focus(); return; }
      seen.add(key);
    }
    lines.push($(id+"-label").textContent+" · "+addresses.join(", "));
  }
  if (!(await ask(t[36].trim()+"?\n\n"+lines.join("\n")))) return;
  const result = await request("mail-send\n"+JSON.stringify({op:"send",id:current,reply_id:replyId,...fields}));
  if (!result) return;
  resetDraft(); view("inbox");
  if (validity === null) await reloadMailboxes();
  if (unlocked) status(t[32]);
};
$("inbox").onclick = () => {
  folder = $("folder").value = "INBOX"; query = $("search-query").value = ""; reloadMailboxes();
};
$("refresh").onclick = reloadMailboxes;
$("folder").onchange = event => {
  folder = event.target.value; query = $("search-query").value = ""; loadInbox(true);
};
$("search-form").onsubmit = event => {
  event.preventDefault();
  if (busy) return;
  query = $("search-query").value.trim(); loadInbox(true);
};
$("more").onclick = () => loadInbox(false);
$("accounts").onclick = () => view("accounts");
async function switchAccount(target) {
  $("account-choice").open = false;
  if (busy || target === current || (hasDraft() && !(await ask(t[37])))) return;
  if (!(await clearDraft())) return;
  linkPending = false;
  resetMailbox(); current = target; apply({accounts:data,preferred}); reloadMailboxes();
}
function resetMail() {
  resetMailbox();
  $("account-choice").open = false;
  $("account-label").textContent = t[45];
  $("account-options").replaceChildren();
  $("accounts-list").replaceChildren();
  resetDraft(); form.reset(); providerFields(); form.hidden = true;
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
    if (!(await clearDraft())) return;
    for (const id of ["to","cc","subject","body"]) $(id).value = draft[id] || "";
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
resetMailbox();
