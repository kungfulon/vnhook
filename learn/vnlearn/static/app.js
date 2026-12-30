"use strict";
// vnlearn UI: live lines from the game (server-sent events), local word
// analysis from the server, and AI explanations on demand.

const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) =>
  ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));

const S = {
  lines: new Map(),     // id -> line (with words)
  order: [],            // ids, oldest first
  cur: null,            // id of the line on screen
  follow: true,         // jump to new lines as they arrive
  sel: null,            // selected word index
  expl: new Map(),      // id -> explanation result
  explErr: new Map(),   // id -> error text
  pending: new Set(),   // ids being explained
  chat: new Map(),      // id -> [{role, content, backend}]
  detailLoaded: new Set(),
  revealed: new Set(),  // ids whose hidden official translation was shown
  settings: null,
  importing: false,     // this tab is importing a data file
  profiles: new Map(),  // game profile id -> {id, title, notes}
};

function store(key, value) { try { localStorage.setItem(key, value); } catch { /* private mode */ } }
function recall(key, fallback) { try { return localStorage.getItem(key) ?? fallback; } catch { return fallback; } }

async function api(method, path, body) {
  const r = await fetch(path, {
    method,
    headers: body ? { "Content-Type": "application/json" } : {},
    body: body ? JSON.stringify(body) : undefined,
  });
  if (!r.ok) {
    let msg = r.statusText;
    try { msg = (await r.json()).detail || msg; } catch { /* not json */ }
    throw new Error(msg);
  }
  return (r.headers.get("content-type") || "").includes("json") ? r.json() : r.text();
}

let toastTimer;
function toast(msg, err = false) {
  const t = $("#toast");
  t.textContent = msg;
  t.className = "toast" + (err ? " err" : "");
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), err ? 6000 : 2200);
}

// --- tiny Markdown for tutor answers (input is escaped first) ---------------------
const inline = (s) => s.replace(/\*\*(.+?)\*\*/g, "<b>$1</b>").replace(/`([^`]+)`/g, "<code>$1</code>")
  .replace(/([\u3005\u3400-\u9fff]+)《([^》]+)》/g, "<ruby>$1<rt>$2</rt></ruby>");  // 忘《わす》れる, as in the game's text
function md(text) {
  let html = "", list = null;
  for (const raw of esc(text).split("\n")) {
    const l = raw.replace(/^#+\s*/, "");
    const m = l.match(/^\s*([-*•]|\d+[.)])\s+(.*)$/);
    if (m) {
      const tag = /\d/.test(m[1]) ? "ol" : "ul";
      if (list !== tag) { if (list) html += `</${list}>`; html += `<${tag}>`; list = tag; }
      html += `<li>${inline(m[2])}</li>`;
      continue;
    }
    if (list) { html += `</${list}>`; list = null; }
    if (l.trim()) html += `<p>${inline(l)}</p>`;
  }
  return list ? html + `</${list}>` : html;
}

// --- rendering the Japanese line ---------------------------------------------------
const NOT_CLICKABLE = new Set(["補助記号", "記号", "空白"]);

function furiHTML(w, insideGameRuby) {
  return w.furigana.map(([t, r]) =>
    r && !insideGameRuby ? `<ruby>${esc(t)}<rt class="f">${esc(r)}</rt></ruby>` : esc(t)).join("");
}

function wordHTML(w, i, insideGameRuby) {
  const cls = ["w"];
  if (!NOT_CLICKABLE.has(w.pos_ja)) cls.push("c");
  if (w.content && !w.known) cls.push("unknown");
  if (S.sel === i) cls.push("sel");
  return `<span class="${cls.join(" ")}" data-i="${i}">${furiHTML(w, insideGameRuby)}</span>`;
}

function lineHTML(line) {
  const words = line.words || [], rubies = line.ruby || [];
  let html = "", i = 0;
  while (i < words.length) {
    const rb = rubies.find((r) => words[i].start >= r.start && words[i].start < r.end);
    if (rb) {  // furigana from the game spans several words
      let inner = "";
      while (i < words.length && words[i].start < rb.end) { inner += wordHTML(words[i], i, true); i++; }
      html += `<ruby class="game">${inner}<rt>${esc(rb.reading)}</rt></ruby>`;
    } else {
      html += wordHTML(words[i], i, false);
      i++;
    }
  }
  return html;
}

function speakerOf(line) {
  if (line.kind === "choice") return "Choice";
  return line.name || "Narration";
}

function renderCurrent() {
  const line = S.lines.get(S.cur);
  $("#btn-live").classList.toggle("on", S.follow);
  if (!line) return;
  $("#line-speaker").textContent = speakerOf(line);
  const when = new Date(line.created * 1000).toLocaleTimeString();
  $("#line-where").textContent = (line.scene >= 0 ? `scene ${line.scene} · line ${line.line_no} · ` : "") + when;
  const box = $("#line-text");
  box.innerHTML = lineHTML(line);
  box.classList.toggle("small-text", (line.plain || line.text).length > 60);
  box.classList.toggle("nofuri", !$("#opt-furigana").checked);
  renderOfficial(line);
  renderExplanation();
  renderChat();
  renderHistoryMarks();
}

// The game's own translation, for games that ship one. Hidden until clicked
// when the Translation toggle is off, so the Japanese can be read first.
function renderOfficial(line) {
  const box = $("#line-official");
  $("#official-toggle").hidden = !line.official;
  box.hidden = !line.official;
  if (!line.official) return;
  if ($("#opt-official").checked || S.revealed.has(line.id)) {
    const name = line.official_name ? `<span class="official-name">${esc(line.official_name)}</span>` : "";
    box.innerHTML = name + esc(line.official);
  } else {
    box.innerHTML = `<button class="link small" data-reveal>Show the official translation</button>`;
  }
}

// --- explanation -------------------------------------------------------------------------
function explHTML(e) {
  let h = `<p class="translation">${esc(e.translation)}</p>`;
  if (e.literal) h += `<p class="literal">Literally: ${esc(e.literal)}</p>`;
  if (e.breakdown?.length) {
    h += `<div class="section-title">Breakdown</div><div class="breakdown">` + e.breakdown.map((b) =>
      `<span class="chunk"><span class="jp">${esc(b.japanese)}</span><span class="rd">${esc(b.reading)}</span>` +
      `<span class="mn">${esc(b.meaning)}</span></span>`).join("") + `</div>`;
  }
  if (e.grammar?.length) {
    h += `<div class="section-title">Grammar</div><div class="grammar">` + e.grammar.map((g) =>
      `<div class="gpoint"><div><span class="pat">${esc(g.pattern)}</span>${g.jlpt ? `<span class="badge">${esc(g.jlpt)}</span>` : ""}</div>` +
      `<div class="mean">${esc(g.meaning)}</div><div>${esc(g.explanation)}</div>` +
      (g.in_line ? `<div class="inl">「${esc(g.in_line)}」</div>` : "") + `</div>`).join("") + `</div>`;
  }
  if (e.vocabulary?.length) {
    h += `<div class="section-title">Vocabulary</div><div class="vocab">` + e.vocabulary.map((v, i) =>
      `<div class="vrow"><span class="jp">${esc(v.word)}<span class="rd">${esc(v.reading)}</span></span>` +
      `<span>${esc(v.meaning)}${v.note ? `<span class="muted small"> · ${esc(v.note)}</span>` : ""}</span>` +
      `<button class="add" data-v="${i}">+ Deck</button></div>`).join("") + `</div>`;
  }
  if (e.nuance) h += `<div class="section-title">Nuance</div><div class="nuance">${esc(e.nuance)}</div>`;
  return h;
}

function renderExplanation() {
  const card = $("#explain-card"), body = $("#explain-body"), info = $("#explain-info");
  const id = S.cur, e = S.expl.get(id);
  $("#btn-explain").disabled = S.pending.has(id);
  if (S.pending.has(id)) {
    card.hidden = false;
    body.innerHTML = `<p><span class="spinner"></span>Asking ${esc(S.backendLabel || "the tutor")}…</p>`;
    info.textContent = "";
    return;
  }
  if (S.explErr.has(id)) {
    card.hidden = false;
    body.innerHTML = `<p class="error">${esc(S.explErr.get(id))}</p>`;
    info.textContent = "";
    return;
  }
  if (!e) { card.hidden = true; return; }
  card.hidden = false;
  body.innerHTML = explHTML(e);
  info.textContent = (e._cached ? "cached · " : "") + (e._info || "");
}

async function explain(force = false) {
  const id = S.cur;
  if (id == null || S.pending.has(id)) return;
  S.pending.add(id);
  S.explErr.delete(id);
  renderExplanation();
  try {
    const r = await api("POST", `/api/lines/${id}/explain`, { force });
    S.expl.set(id, r);
  } catch (err) {
    S.explErr.set(id, err.message);
  }
  S.pending.delete(id);
  if (id === S.cur) renderExplanation();
  renderHistoryMarks();
}

// --- chat ----------------------------------------------------------------------------------
const chatHTML = (msgs = []) => msgs.map((m) =>
    `<div class="msg ${m.role}">${m.role === "user" ? `<p>${esc(m.content)}</p>` : md(m.content)}` +
    (m.backend ? `<span class="info">${esc(m.backend)}</span>` : "") + `</div>`).join("");

function renderChat() {
  $("#chat").innerHTML = chatHTML(S.chat.get(S.cur));
}

async function ask(question) {
  const id = S.cur;
  if (id == null) return;
  const msgs = S.chat.get(id) || [];
  msgs.push({ role: "user", content: question }, { role: "assistant", content: "…", pending: true });
  S.chat.set(id, msgs);
  renderChat();
  try {
    const r = await api("POST", `/api/lines/${id}/ask`, { question });
    msgs.splice(-1, 1, { role: "assistant", content: r.answer, backend: r._info });
  } catch (err) {
    msgs.splice(-2, 2);
    toast(err.message, true);
  }
  if (id === S.cur) renderChat();
}

// --- word inspector ----------------------------------------------------------------------
// The word panel shows the first few forms and senses; the Dictionary page all of them.
function entryHTML(e, { forms: nForms = 3, senses: nSenses = 4, extra = "" } = {}) {
  const forms = (e.kanji.length ? e.kanji.slice(0, nForms).join("・") + "【" + e.kana.slice(0, nForms).join("・") + "】"
    : e.kana.slice(0, nForms).join("・"));
  const senses = e.senses.slice(0, nSenses).map((s) =>
    `<li>${s.pos.length ? `<span class="pos">${esc(s.pos.join(", "))}</span><br>` : ""}${esc(s.glosses.join("; "))}` +
    (s.misc.length ? ` <span class="muted small">(${esc(s.misc.join(", "))})</span>` : "") + `</li>`).join("");
  return `<div class="entry"><div class="forms">${esc(forms)}${e.common ? `<span class="common">common</span>` : ""}${extra}</div>` +
    hanvietHTML(e.hanviet) + `<ol>${senses}</ol></div>`;
}

// Sino-Vietnamese reading of the entry's kanji spelling; hover a syllable for
// its kanji and the other readings that kanji has.
function hanvietHTML(hv) {
  if (!hv || !S.settings?.show_hanviet) return "";
  const parts = hv.chars.map((c) => {
    const others = c.all.filter((v) => v !== c.vi);
    const tip = `${c.kanji}: ${c.vi || "?"}` + (others.length ? ` (also ${others.join(", ")})` : "");
    return `<span class="hvk" title="${esc(tip)}">${esc(c.vi || "?")}</span>`;
  }).join(" ");
  return `<div class="hv"><span class="hv-label">Hán Việt</span> ${parts}</div>`;
}

async function selectWord(i) {
  const line = S.lines.get(S.cur);
  if (!line) return;
  const w = line.words[i];
  S.sel = i;
  $$("#line-text .w").forEach((el) => el.classList.toggle("sel", +el.dataset.i === i));
  $("#word-empty").hidden = true;
  const body = $("#word-body");
  body.hidden = false;
  const chips = [`<span class="chip">${esc(w.pos)}</span>`]
    .concat(w.conj.map((c) => `<span class="chip conj">${esc(c)}</span>`)).join("");
  const lemma = w.lemma !== w.surface ? `<span class="wd-lemma">${esc(w.lemma)}（${esc(w.lemma_reading)}）</span>` : "";
  body.innerHTML = `
    <div class="wd-head"><span class="wd-surface">${furiHTML(w, false)}</span>${lemma}</div>
    <div class="chips">${chips}</div>
    <div class="wd-actions">
      <button class="primary" id="wd-explain">Explain in context</button>
      <button class="ghost" id="wd-deck">+ Deck</button>
      <button class="ghost" id="wd-known">${w.known ? "✓ Known" : "Mark known"}</button>
      <button class="ghost" id="wd-search" title="Search the Dictionary page for this word">Dictionary</button>
    </div>
    <div id="wd-dict"><span class="spinner"></span></div>
    <div id="wd-ai"></div>`;
  $("#wd-explain").onclick = () => explainWord(i);
  $("#wd-known").onclick = () => setKnown([w.lemma], !w.known);
  $("#wd-search").onclick = () => openDict(w.lemma || w.surface);
  let entries = [];
  $("#wd-deck").onclick = () => addCard({
    word: w.lemma || w.surface, reading: w.lemma_reading || w.reading,
    meaning: entries[0] ? entries[0].senses.slice(0, 2).map((s) => s.glosses.slice(0, 3).join(", ")).join("; ") : "",
  }, $("#wd-deck"));
  try {
    const q = new URLSearchParams({ lemma: w.lemma, reading: w.lemma_reading, surface: w.surface });
    entries = await api("GET", `/api/dict?${q}`);
    if (S.sel === i) $("#wd-dict").innerHTML = entries.length ? entries.map(entryHTML).join("")
      : `<p class="muted small">Not in JMdict. Try “Explain in context”.</p>`;
  } catch (err) {
    $("#wd-dict").innerHTML = `<p class="error">${esc(err.message)}</p>`;
  }
}

async function explainWord(i) {
  const id = S.cur, box = $("#wd-ai");
  box.innerHTML = `<div class="ai-word"><span class="spinner"></span>Thinking…</div>`;
  try {
    const r = await api("POST", `/api/lines/${id}/word`, { index: i });
    if (S.cur !== id || S.sel !== i) return;
    box.innerHTML = `<div class="ai-word"><p><b>${esc(r.meaning_here)}</b></p><p>${esc(r.explanation)}</p>` +
      (r.examples?.length ? `<div class="section-title">Examples</div>` + r.examples.map((x) =>
        `<p class="ex">${esc(x.japanese)} <span class="muted small">${esc(x.reading)}</span><span class="en">${esc(x.translation ?? x.english)}</span></p>`).join("") : "") +
      (r.related?.length ? `<div class="section-title">Related</div>` + r.related.map((x) =>
        `<div><span class="jp">${esc(x.word)}</span> <span class="muted small">${esc(x.reading)}</span> · ${esc(x.meaning)}</div>`).join("") : "") +
      `<p class="muted small">${esc((r._cached ? "cached · " : "") + (r._info || ""))}</p></div>`;
  } catch (err) {
    box.innerHTML = `<div class="ai-word error">${esc(err.message)}</div>`;
  }
}

// --- dictionary page ------------------------------------------------------------------
const MAX_RECENT = 12;
let dictTimer, dictSeq = 0, dictHint = "";
const dictEntries = [];  // entries on screen, by data-e index

function recentSearches() {
  try { return JSON.parse(recall("dictRecent", "[]")).filter((q) => typeof q === "string"); } catch { return []; }
}

function rememberSearch(q) {
  q = q.trim();
  if (!q) return;
  store("dictRecent", JSON.stringify([q, ...recentSearches().filter((x) => x !== q)].slice(0, MAX_RECENT)));
  renderRecent();
}

function renderRecent() {
  const list = recentSearches();
  $("#dict-recent").innerHTML = list.length ? `<span class="muted small">Recent</span>` +
    list.map((q) => `<button type="button" class="chip" data-q="${esc(q)}">${esc(q)}</button>`).join("") +
    `<button type="button" class="link small" data-clear>Clear</button>` : "";
}

function dictGroupHTML(g) {
  const chips = (g.conj || []).map((c) => `<span class="chip conj">${esc(c)}</span>`).join("");
  const entries = g.entries.map((e) => {
    const i = dictEntries.push(e) - 1;
    return entryHTML(e, { forms: 8, senses: 99, extra: `<button class="add" data-e="${i}">+ Deck</button>` });
  }).join("");
  return `<section class="dict-group ${g.kind}"><div class="dict-title"><span class="jp">${esc(g.title)}</span>${chips}</div>${entries}</section>`;
}

async function dictSearch(q) {
  clearTimeout(dictTimer);
  q = q.trim();
  try { history.replaceState(null, "", q ? `#dict=${encodeURIComponent(q)}` : location.pathname); } catch { /* file: */ }
  const box = $("#dict-results"), seq = ++dictSeq;
  if (!q) { box.innerHTML = dictHint; return; }
  try {
    const r = await api("GET", `/api/dict/search?${new URLSearchParams({ q })}`);
    if (seq !== dictSeq) return;  // a newer search is on its way
    dictEntries.length = 0;
    box.innerHTML = r.groups.length ? r.groups.map(dictGroupHTML).join("")
      : `<p class="muted">Nothing found for “${esc(q)}”.</p>`;
  } catch (err) {
    if (seq === dictSeq) box.innerHTML = `<p class="error">${esc(err.message)}</p>`;
  }
}

function openDict(q) {
  showTab("dict");
  const input = $("#dict-q");
  if (q != null) { input.value = q; dictSearch(q); rememberSearch(q); }
  input.focus();
  input.select();
}

function addDictCard(e, button) {
  const meaning = e.senses.slice(0, 2).map((s) => s.glosses.slice(0, 3).join(", ")).join("; ");
  api("POST", "/api/deck", { word: e.kanji[0] || e.kana[0], reading: e.kanji.length ? e.kana[0] || "" : "", meaning, sentence: "" })
    .then(() => { button.textContent = "✓ Added"; button.classList.add("done"); loadDeck(); })
    .catch((err) => toast(err.message, true));
}

// --- word frequency page --------------------------------------------------------------
// How often each word comes up in the lines the game has shown, one game (or all) at a time.
const W = {
  rows: [],      // the words on screen, most frequent first
  game: null,    // the game picked; null: the server's choice, the game being played
  seq: 0,
  timer: null,
};
const WORDS_PAGE = 100;
const hira = (s) => s.replace(/[ァ-ヶ]/g, (c) => String.fromCharCode(c.charCodeAt(0) - 0x60));
const pct = (x) => (x * 100).toFixed(x > 0 && x < 0.1 ? 1 : 0) + "%";
const num = (x) => x.toLocaleString();

async function loadWords(more = false) {
  const seq = ++W.seq;
  const q = new URLSearchParams({
    limit: more ? WORDS_PAGE : Math.max(WORDS_PAGE, W.rows.length),  // a refresh keeps what "Show more" added
    offset: more ? W.rows.length : 0,
    hide_known: $("#words-hide-known").checked,
  });
  if (W.game != null) q.set("game", W.game);
  try {
    const r = await api("GET", `/api/words?${q}`);
    if (seq !== W.seq) return;  // a newer request is on its way
    W.rows = more ? W.rows.concat(r.words) : r.words;
    renderWords(r);
  } catch (err) {
    if (seq === W.seq) $("#words-stats").innerHTML = `<span class="error">${esc(err.message)}</span>`;
  }
}

function renderWords(r) {
  $("#words-game").innerHTML = `<option value="*">All games</option>` + r.games.map((g) =>
    `<option value="${esc(g.id)}">${esc(g.title)} · ${num(g.lines)} lines</option>`).join("");
  $("#words-game").value = r.game;
  const s = r.stats;
  $("#words-stats").textContent = s.words ? `${num(s.lines)} lines, ${num(s.words)} words, ${num(s.distinct_words)} different. ` +
    `You know ${pct(s.known_words / s.words)} of the words in them (${num(s.known_distinct)} different).` : "";
  $("#words-body").innerHTML = W.rows.map(wordRowHTML).join("");
  const empty = $("#words-empty");
  empty.hidden = W.rows.length > 0;
  empty.textContent = s.words ? "You know every word here." : "No words yet: they are counted from the lines the game shows.";
  $("#words-more").hidden = W.rows.length >= r.total;
  $("#words-more").textContent = `Show more (${num(r.total - W.rows.length)} left)`;
}

function wordRowHTML(w, i) {
  // する, not 為る: the word as the game mostly writes it; the reading and the dictionary form beside it.
  const notes = [hira(w.word) !== w.reading ? w.reading : "", w.lemma !== w.word ? w.lemma : "", w.pos].filter(Boolean);
  const ex = w.example ? `<span class="ex jp" title="${esc(w.example.text)}">${esc(w.example.text)}</span>` : "";
  return `<tr data-i="${i}"${w.known ? ` class="known"` : ""}><td class="num muted">${w.rank}</td>` +
    `<td><button class="link word" data-dict title="Look it up in the Dictionary">${esc(w.word)}</button>` +
    `<div class="notes muted small">${esc(notes.join(" · "))}</div></td>` +
    `<td>${w.meaning ? esc(w.meaning) : `<span class="muted">not in JMdict</span>`}${ex}</td>` +
    `<td class="num">${num(w.count)}</td><td class="num muted">${pct(w.coverage)}</td>` +
    `<td class="acts"><button class="add" data-known>${w.known ? "✓ Known" : "Mark known"}</button> ` +
    `<button class="add" data-deck>+ Deck</button></td></tr>`;
}

function addWordCard(w, button) {
  api("POST", "/api/deck", {
    word: w.word, reading: hira(w.word) !== w.reading ? w.reading : "", meaning: w.meaning, sentence: w.example?.text || "",
    translation: w.example?.official || "", line_id: w.example?.line_id ?? null, note: "",
  }).then(() => { button.textContent = "✓ Added"; button.classList.add("done"); })
    .catch((err) => toast(err.message, true));
}

// New lines and known words change the counts: refresh the page if it is open
// (a moment later, to take several lines at once), else when it opens.
function wordsChanged() {
  if (!$("#tab-words").classList.contains("active")) return;
  clearTimeout(W.timer);
  W.timer = setTimeout(() => loadWords(), 1500);
}

// --- phrases page ---------------------------------------------------------------------
// Collocations, set phrases and grammar patterns found in the lines the game has
// shown; the tutor teaches one for use outside the game and checks a sentence with it.
const P = { rows: [], kind: "collocation", game: null, seq: 0, timer: null, sel: null, lines: [], lesson: null, chat: new Map() };  // chat: phraseId -> messages
const PHRASES_PAGE = 100;
const PHRASE_HINTS = {
  collocation: "Words that go together: learn them as one piece. The more often one comes up, the surer it is.",
  phrase: "Expressions the dictionary lists as a whole, in whatever form the game used them.",
  grammar: "Patterns to build your own sentences with.",
};
const phraseId = (c) => `${c.kind}|${c.key}`;

async function loadPhrases(more = false) {
  const seq = ++P.seq;
  const q = new URLSearchParams({
    kind: P.kind, limit: more ? PHRASES_PAGE : Math.max(PHRASES_PAGE, P.rows.length),
    offset: more ? P.rows.length : 0, hide_known: $("#ph-hide-known").checked,
  });
  if (P.game != null) q.set("game", P.game);
  try {
    const r = await api("GET", `/api/chunks?${q}`);
    if (seq !== P.seq) return;  // a newer request is on its way
    P.rows = more ? P.rows.concat(r.chunks) : r.chunks;
    renderPhrases(r);
  } catch (err) {
    if (seq === P.seq) toast(err.message, true);
  }
}

function renderPhrases(r) {
  $("#ph-game").innerHTML = `<option value="*">All games</option>` + r.games.map((g) =>
    `<option value="${esc(g.id)}">${esc(g.title)} · ${num(g.lines)} lines</option>`).join("");
  $("#ph-game").value = r.game;
  for (const b of $$("#ph-kinds button")) {
    b.classList.toggle("on", b.dataset.kind === r.kind);
    b.setAttribute("aria-pressed", b.dataset.kind === r.kind);
    $(".count", b).textContent = num(r.totals[b.dataset.kind]);
  }
  $("#ph-hint").textContent = PHRASE_HINTS[r.kind];
  renderPhraseList();
  const empty = $("#ph-empty");
  empty.hidden = P.rows.length > 0;
  empty.textContent = r.totals[r.kind] ? "You know every one here." : "None yet: they are found in the lines the game shows.";
  $("#ph-more").hidden = P.rows.length >= r.total;
  $("#ph-more").textContent = `Show more (${num(r.total - P.rows.length)} left)`;
}

function renderPhraseList() {
  const sel = P.sel && phraseId(P.sel);
  $("#ph-list").innerHTML = P.rows.map((c, i) =>
    `<li><button type="button" data-i="${i}" class="${[c.known ? "known" : "", phraseId(c) === sel ? "sel" : ""].join(" ").trim()}">` +
    `<span class="jp">${esc(c.text)}</span><span class="mean small">${esc(c.meaning)}</span>` +
    `<span class="n small" title="Lines it is in">${c.known ? "✓ " : ""}×${num(c.count)}</span></button></li>`).join("");
}

async function selectPhrase(c) {
  P.sel = c;
  P.lines = [];
  P.lesson = null;
  renderPhraseList();
  $("#ph-none").hidden = true;
  const body = $("#ph-body");
  body.hidden = false;
  body.innerHTML = `
    <div class="ph-text">${esc(c.text)}</div>
    ${c.reading ? `<div class="muted">${esc(c.reading)}</div>` : ""}
    <p>${esc(c.meaning)}</p>
    <div class="wd-actions">
      <button class="primary" data-act="explain">How do I use it?</button>
      <button class="ghost" data-act="deck">+ Deck</button>
      <button class="ghost" data-act="known">${c.known ? "✓ Known" : "Mark known"}</button>
    </div>
    <div id="ph-lesson"></div>
    <div class="section-title">Ask about it</div>
    <div id="ph-chat" class="chat"></div>
    <form id="ph-ask" class="ask-form">
      <textarea rows="2" aria-label="Your question" placeholder="e.g. Can I say this to my boss? How is it different from …?  (Ctrl+Enter to send)"></textarea>
      <div class="ask-row">
        <button type="submit" class="primary">Ask</button>
        <button type="button" class="link small" data-act="clear-chat">Clear</button>
      </div>
    </form>
    <div class="section-title">In the game</div>
    <div id="ph-lines"><span class="spinner"></span></div>
    <div class="section-title">Your turn</div>
    <form id="ph-practice" class="ph-practice">
      <textarea rows="2" lang="ja" aria-label="Your sentence" placeholder="Write a sentence about your own life with it (Ctrl+Enter to check)"></textarea>
      <div class="ask-row"><button type="submit" class="primary">Check my sentence</button></div>
    </form>
    <div id="ph-result"></div>`;
  $("#ph-practice").onsubmit = (e) => { e.preventDefault(); checkSentence(c); };
  $("#ph-ask").onsubmit = (e) => {
    e.preventDefault();
    const box = $("#ph-ask textarea"), q = box.value.trim();
    if (q && !$("#ph-ask button").disabled) { box.value = ""; askPhrase(c, q); }
  };
  for (const form of [$("#ph-practice"), $("#ph-ask")]) {
    $("textarea", form).onkeydown = (e) => { if (e.key === "Enter" && (e.ctrlKey || e.metaKey)) form.requestSubmit(); };
  }
  renderPhraseChat();
  try {
    const q = new URLSearchParams({ kind: c.kind, key: c.key });
    if ($("#ph-game").value) q.set("game", $("#ph-game").value);
    const d = await api("GET", `/api/chunks/detail?${q}`);
    if (P.sel !== c) return;
    P.lines = d.lines;
    $("#ph-lines").innerHTML = d.lines.map((l) =>
      `<p class="ph-line"><span class="jp">${l.name ? `<span class="muted small">${esc(l.name)}</span> ` : ""}` +
      `${esc(l.text).replace(esc(l.surface), (m) => `<b>${m}</b>`)}</span> ` +
      `<button class="link small" data-line="${l.id}">Open</button>` +
      (l.official ? `<span class="en">${esc(l.official)}</span>` : "") + `</p>`).join("");
    if (d.lesson && !P.lesson) showLesson(d.lesson);
    if (!P.chat.has(phraseId(c))) { P.chat.set(phraseId(c), d.chat); renderPhraseChat(); }
  } catch (err) {
    if (P.sel === c) $("#ph-lines").innerHTML = `<p class="error">${esc(err.message)}</p>`;
  }
}

const exampleHTML = (x) => `<p class="ph-ex">${x.situation ? `<span class="muted small">${esc(x.situation)}</span><br>` : ""}` +
  `<span class="jp">${esc(x.japanese)}</span> <span class="muted small">${esc(x.reading)}</span>` +
  `<span class="en">${esc(x.translation ?? x.meaning)}</span></p>`;

// A lesson's points as a list. Lessons cached before they were lists are text:
// one long paragraph is split into its sentences.
const SENTENCE_END = /(?<=[.!?。！？]["”’」』)）]*)(?<!\b(?:e\.g|i\.e|vs|etc|v\.d|VD)\.)\s+(?=["“‘「『(（*～〜]*[\p{Lu}\p{Lo}])/u;
function pointsHTML(x) {
  if (typeof x === "string") {
    if (x.trim().includes("\n")) return md(x);
    x = x.split(SENTENCE_END);
  }
  x = (x || []).map((p) => p.trim().replace(/^(?:[-•]|\d+[.)])\s+/, "")).filter(Boolean);
  if (x.length < 2) return x.map(md).join("");
  return `<ul class="points">${x.map((p) => `<li>${inline(esc(p))}</li>`).join("")}</ul>`;
}

function showLesson(r) {
  P.lesson = r;
  const part = (title, html) => (html ? `<div class="section-title">${title}</div>${html}` : "");
  const button = $("#ph-body [data-act=explain]");
  button.hidden = true;
  $("#ph-lesson").innerHTML = `<p class="translation">${esc(r.meaning)}</p>` +
    part("How it works", pointsHTML(r.usage)) +
    part("In real life", r.real_life?.length && `<div class="ph-real">${pointsHTML(r.real_life)}</div>`) +
    part("Variations", r.variations.map(exampleHTML).join("")) +
    part("Everyday examples", r.examples.map((x, i) =>
      exampleHTML(x).replace("</p>", ` <button class="add" data-ex="${i}">+ Deck</button></p>`)).join("")) +
    part("Watch out", pointsHTML(r.mistakes)) +
    part("Related", r.related.map(exampleHTML).join("")) +
    `<div class="card-foot"><span class="muted small">${esc((r._cached ? "cached · " : "") + (r._info || ""))}</span>` +
    `<button class="link small" data-act="again">Regenerate</button></div>`;
}

async function explainPhrase(c, force = false) {
  const box = $("#ph-lesson"), button = $("#ph-body [data-act=explain]");
  button.disabled = true;
  box.innerHTML = `<p><span class="spinner"></span>Asking ${esc(S.backendLabel || "the tutor")}…</p>`;
  try {
    const r = await api("POST", "/api/chunks/explain", { kind: c.kind, key: c.key, force });
    if (P.sel === c) showLesson(r);
  } catch (err) {
    if (P.sel === c) { box.innerHTML = `<p class="error">${esc(err.message)}</p>`; button.hidden = false; }
  }
  button.disabled = false;
}

function renderPhraseChat() {
  const msgs = P.chat.get(phraseId(P.sel)) || [];
  $("#ph-chat").innerHTML = chatHTML(msgs);
  $("#ph-ask button").disabled = msgs.some((m) => m.pending);
  $("#ph-ask [data-act=clear-chat]").hidden = !msgs.length || msgs.some((m) => m.pending);
}

async function askPhrase(c, question) {
  const id = phraseId(c), msgs = P.chat.get(id) || [];
  msgs.push({ role: "user", content: question }, { role: "assistant", content: "…", pending: true });
  P.chat.set(id, msgs);
  renderPhraseChat();
  let failed = false;
  try {
    const r = await api("POST", "/api/chunks/ask", { kind: c.kind, key: c.key, question });
    msgs.splice(-1, 1, { role: "assistant", content: r.answer, backend: r._info });
  } catch (err) {
    msgs.splice(-2, 2);
    failed = true;
    toast(err.message, true);
  }
  if (phraseId(P.sel) !== id) return;
  renderPhraseChat();
  const box = $("#ph-ask textarea");
  if (failed && !box.value) box.value = question;  // to try again
}

async function checkSentence(c) {
  const sentence = $("#ph-practice textarea").value.trim(), box = $("#ph-result"), button = $("#ph-practice button");
  if (!sentence || button.disabled) return;
  button.disabled = true;
  box.innerHTML = `<p><span class="spinner"></span>Checking…</p>`;
  try {
    const r = await api("POST", "/api/chunks/practice", { kind: c.kind, key: c.key, sentence });
    if (P.sel !== c) return;
    const verdict = { natural: "Natural", understandable: "Understandable, but not quite", wrong: "Not right yet" }[r.verdict] || r.verdict;
    box.innerHTML = `<p class="verdict ${esc(r.verdict)}">${esc(verdict)}</p>` +
      exampleHTML({ japanese: r.corrected, reading: r.reading, translation: r.translation }) + md(r.feedback) +
      `<button class="add" data-act="mine">+ Deck</button>`;
    P.mine = { sentence: r.corrected, translation: r.translation };
  } catch (err) {
    if (P.sel === c) box.innerHTML = `<p class="error">${esc(err.message)}</p>`;
  }
  button.disabled = false;
}

// A card for the phrase, with a line of the game or an everyday sentence.
function addPhraseCard(c, button, { sentence, translation, line_id = null }) {
  api("POST", "/api/deck", { word: c.text, reading: c.reading, meaning: P.lesson?.meaning || c.meaning, sentence, translation, line_id, note: "" })
    .then(() => { button.textContent = "✓ Added"; button.classList.add("done"); })
    .catch((err) => toast(err.message, true));
}

async function openLine(id) {
  try {
    if (!S.lines.has(id)) {
      const line = await api("GET", `/api/lines/${id}`);
      S.lines.set(id, line);
      S.order.push(id);
      S.order.sort((a, b) => a - b);
      renderHistory();
    }
    showTab("study");
    show(id);
  } catch (err) { toast(err.message, true); }
}

async function onPhraseClick(e) {
  const b = e.target.closest("button"), c = P.sel;
  if (!b || !c || b.classList.contains("done")) return;
  const act = b.dataset.act, first = P.lines[0];
  if (b.dataset.line) openLine(+b.dataset.line);
  else if (b.dataset.ex) addPhraseCard(c, b, { sentence: P.lesson.examples[+b.dataset.ex].japanese, translation: P.lesson.examples[+b.dataset.ex].translation });
  else if (act === "explain") explainPhrase(c);
  else if (act === "again") explainPhrase(c, true);
  else if (act === "clear-chat") {
    try {
      await api("DELETE", `/api/chunks/chat?${new URLSearchParams({ kind: c.kind, key: c.key })}`);
      P.chat.set(phraseId(c), []);
      renderPhraseChat();
    } catch (err) { toast(err.message, true); }
  }
  else if (act === "mine") addPhraseCard(c, b, P.mine);
  else if (act === "deck") addPhraseCard(c, b, { sentence: first?.text || "", translation: first?.official || "", line_id: first?.id ?? null });
  else if (act === "known") {
    try {
      await api("POST", "/api/chunks/known", { kind: c.kind, key: c.key, known: !c.known });
      c.known = !c.known;
      b.textContent = c.known ? "✓ Known" : "Mark known";
      loadPhrases();
    } catch (err) { toast(err.message, true); }
  }
}

function phrasesChanged() {
  if (!$("#tab-phrases").classList.contains("active")) return;
  clearTimeout(P.timer);
  P.timer = setTimeout(() => loadPhrases(), 1500);
}

// --- known words & deck ----------------------------------------------------------------
async function setKnown(lemmas, known) {
  try { await api("POST", "/api/known", { lemmas, known }); } catch (err) { toast(err.message, true); }
}

function applyKnown(lemmas, known) {
  const set = new Set(lemmas);
  for (const line of S.lines.values()) for (const w of line.words || []) if (set.has(w.lemma)) w.known = known;
  const sel = S.sel;
  renderCurrent();
  if (sel != null) { S.sel = sel; selectWord(sel); }
}

async function addCard(card, button) {
  const line = S.lines.get(S.cur);
  try {
    await api("POST", "/api/deck", {
      sentence: line ? line.plain || line.text : "",
      translation: line?.official || S.expl.get(S.cur)?.translation || "",
      line_id: S.cur, note: "", ...card,
    });
    if (button) { button.textContent = "✓ Added"; button.classList.add("done"); }
    loadDeck();
  } catch (err) { toast(err.message, true); }
}

async function loadDeck() {
  const cards = await api("GET", "/api/deck");
  $("#deck-count").textContent = cards.length ? cards.length : "";
  $("#deck-empty").hidden = cards.length > 0;
  $("#deck-body").innerHTML = cards.map((c) => {
    const sentence = esc(c.sentence).replace(esc(c.word), `<b>${esc(c.word)}</b>`);
    return `<tr><td class="jp"><b>${esc(c.word)}</b><br><span class="muted small">${esc(c.reading)}</span></td>` +
      `<td>${esc(c.meaning)}${c.note ? `<br><span class="muted small">${esc(c.note)}</span>` : ""}</td>` +
      `<td><span class="jp">${sentence}</span>${c.translation ? `<br><span class="muted small">${esc(c.translation)}</span>` : ""}</td>` +
      `<td><button class="link small" data-del="${c.id}">Remove</button></td></tr>`;
  }).join("");
}

// --- history & navigation ------------------------------------------------------------
function renderHistory() {
  const items = S.order.slice(-300).reverse().map((id) => {
    const l = S.lines.get(id);
    return `<li data-id="${id}"><span class="hn">${esc(l.kind === "choice" ? "▸" : l.name || "")}</span>` +
      `<span class="ht">${esc(l.plain || l.text)}</span><span class="hx"></span></li>`;
  });
  $("#history").innerHTML = items.join("");
  renderHistoryMarks();
}

function renderHistoryMarks() {
  for (const li of $$("#history li")) {
    const id = +li.dataset.id;
    li.classList.toggle("cur", id === S.cur);
    const l = S.lines.get(id);
    $(".hx", li).textContent = S.expl.has(id) || l?.explained ? "✓" : "";
  }
}

async function show(id, { follow = false } = {}) {
  if (!S.lines.has(id)) return;
  S.cur = id;
  S.sel = null;
  S.follow = follow;
  $("#word-body").hidden = true;
  $("#word-empty").hidden = false;
  renderCurrent();
  if (!S.detailLoaded.has(id)) {
    S.detailLoaded.add(id);
    try {
      const d = await api("GET", `/api/lines/${id}`);
      if (d.explanation && !S.expl.has(id)) S.expl.set(id, d.explanation);
      if (d.chat?.length && !S.chat.has(id)) S.chat.set(id, d.chat);
      if (S.cur === id) { renderExplanation(); renderChat(); }
    } catch { S.detailLoaded.delete(id); }
  }
}

function step(delta) {
  const i = S.order.indexOf(S.cur);
  const j = Math.max(0, Math.min(S.order.length - 1, i + delta));
  if (S.order[j] != null) show(S.order[j], { follow: j === S.order.length - 1 });
}

function upsertLine(line) {
  const existing = S.lines.get(line.id);
  if (existing && existing.text !== line.text) {  // a longer version of the same message
    S.expl.delete(line.id);
    S.explErr.delete(line.id);
    S.detailLoaded.delete(line.id);
  }
  S.lines.set(line.id, line);
  if (!existing) S.order.push(line.id);
}

// --- live events ------------------------------------------------------------------------
function connectEvents() {
  const es = new EventSource("/api/events");
  es.onmessage = (msg) => {
    const ev = JSON.parse(msg.data);
    if (ev.type === "hook") {
      $("#hook-dot").classList.toggle("on", ev.connected);
      $("#hook-text").textContent = ev.connected ? ev.message : `${ev.message} — run vnhook-inject`;
    } else if (ev.type === "line") {
      upsertLine(ev.line);
      renderHistory();
      if (S.follow || S.cur == null) show(ev.line.id, { follow: true });
      else if (ev.line.id === S.cur) renderCurrent();
      wordsChanged();
      phrasesChanged();
    } else if (ev.type === "explain") {
      if (ev.status === "pending") S.pending.add(ev.line_id);
      else {
        S.pending.delete(ev.line_id);
        if (ev.status === "done") { S.expl.set(ev.line_id, ev.result); S.explErr.delete(ev.line_id); }
        else S.explErr.set(ev.line_id, ev.error);
      }
      if (ev.line_id === S.cur) renderExplanation();
      renderHistoryMarks();
    } else if (ev.type === "known") {
      applyKnown(ev.lemmas, ev.known);
      wordsChanged();
    } else if (ev.type === "deck") {
      loadDeck();
    } else if (ev.type === "imported") {
      if (!S.importing) location.replace(location.pathname);  // every id on the page is the old history's
    }
  };
  es.onerror = () => {
    $("#hook-dot").classList.remove("on");
    $("#hook-text").textContent = "vnlearn server unreachable…";
  };
}

// --- settings ------------------------------------------------------------------------------
function fillSettings(s) {
  const f = $("#settings-form");
  for (const el of f.elements) {
    if (!el.name || !(el.name in s)) continue;
    if (el.type === "radio") el.checked = s[el.name] === el.value;
    else if (el.type === "checkbox") el.checked = !!s[el.name];
    else el.value = s[el.name];
  }
  showBackendFields(s.backend);
  showGameFields(s.game_profile);
  $("#opt-auto").checked = !!s.auto_explain;
}

function showBackendFields(backend) {
  $$("#settings-form .grid[data-for]").forEach((g) => (g.hidden = g.dataset.for !== backend));
}

// Game profiles from the server, then "Custom" for the title and notes fields.
function fillProfiles(list) {
  S.profiles = new Map(list.map((p) => [p.id, p]));
  $("#game-profile").innerHTML = list.map((p) => `<option value="${esc(p.id)}">${esc(p.title)}</option>`).join("")
    + `<option value="custom">Custom…</option>`;
}

// A profile's notes are shown read-only; "Custom" (or a profile that is gone) edits the fields.
function showGameFields(id) {
  const p = S.profiles.get(id);
  if (!p) $("#game-profile").value = "custom";
  $("#profile-notes-box").hidden = !p;
  $("#profile-notes").value = p ? p.notes : "";
  $$("#settings-form [data-custom]").forEach((el) => (el.hidden = !!p));
}

function readSettings() {
  const out = {};
  for (const el of $("#settings-form").elements) {
    if (!el.name) continue;
    if (el.type === "radio") { if (el.checked) out[el.name] = el.value; }
    else if (el.type === "checkbox") out[el.name] = el.checked;
    else out[el.name] = el.value;
  }
  return out;
}

async function saveSettings(changes) {
  const r = await api("PUT", "/api/settings", changes);
  S.settings = r.settings;
  S.backendLabel = r.backend;
  $("#backend-label").textContent = r.backend;
  fillSettings(r.settings);
  return r;
}

// --- export and import --------------------------------------------------------------------
async function importData(file) {
  const out = $("#import-result");
  if (!confirm(`Replace the history, explanations, chats, deck and known words here with those in ${file.name}?\n\n` +
    "What is here now is saved to data/backups first.")) return;
  S.importing = true;
  $("#btn-import").disabled = true;
  out.innerHTML = `<span class="spinner"></span>Importing…`;
  try {
    const r = await fetch("/api/data/import", {
      method: "POST", headers: { "Content-Type": "application/vnd.sqlite3" }, body: file,
    });
    const d = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(d.detail || r.statusText);
    try {
      sessionStorage.setItem("imported", `Imported. Lines: ${d.lines}, cards: ${d.cards}, known words: ${d.known}.` +
        (d.backup ? ` The previous data is in ${d.backup}` : ""));
    } catch { /* private mode */ }
    location.replace(location.pathname);
  } catch (err) {
    out.innerHTML = `<span class="error">${esc(err.message)}</span>`;
    S.importing = false;
    $("#btn-import").disabled = false;
  }
}

function showImported() {
  let msg = null;
  try { msg = sessionStorage.getItem("imported"); sessionStorage.removeItem("imported"); } catch { /* private mode */ }
  if (!msg) return;
  $("#import-result").textContent = msg;
  $('.tab[data-tab="settings"]').click();
}

// --- wiring ---------------------------------------------------------------------------------
function showTab(name) {
  $$(".tab").forEach((t) => t.classList.toggle("active", t.dataset.tab === name));
  $$(".tab-page").forEach((p) => p.classList.toggle("active", p.id === `tab-${name}`));
  if (name === "deck") loadDeck();
  if (name === "dict") $("#dict-q").focus();
  if (name === "words") loadWords();
  if (name === "phrases") loadPhrases();
}

function wire() {
  $$(".tab").forEach((b) => (b.onclick = () => showTab(b.dataset.tab)));

  const dq = $("#dict-q");
  dictHint = $("#dict-results").innerHTML;
  dq.oninput = () => { clearTimeout(dictTimer); dictTimer = setTimeout(() => dictSearch(dq.value), 250); };
  $("#dict-form").onsubmit = (e) => { e.preventDefault(); dictSearch(dq.value); rememberSearch(dq.value); };
  dq.onkeydown = (e) => { if (e.key === "Escape") { dq.value = ""; dictSearch(""); } };
  $("#dict-recent").onclick = (e) => {
    const b = e.target.closest("button");
    if (!b) return;
    if (b.dataset.clear != null) { store("dictRecent", "[]"); renderRecent(); }
    else openDict(b.dataset.q);
  };
  $("#dict-results").onclick = (e) => {
    const b = e.target.closest("button[data-e]");
    if (b && !b.classList.contains("done")) { addDictCard(dictEntries[+b.dataset.e], b); rememberSearch(dq.value); }
  };

  $("#words-game").onchange = (e) => { W.game = e.target.value; W.rows = []; loadWords(); };
  const hideKnown = $("#words-hide-known");
  hideKnown.checked = recall("wordsHideKnown", "0") === "1";
  hideKnown.onchange = () => { store("wordsHideKnown", hideKnown.checked ? "1" : "0"); W.rows = []; loadWords(); };
  $("#words-more").onclick = () => loadWords(true);
  $("#words-body").onclick = (e) => {
    const b = e.target.closest("button"), tr = e.target.closest("tr[data-i]");
    if (!b || !tr) return;
    const i = +tr.dataset.i, w = W.rows[i];
    if (b.dataset.dict != null) openDict(w.word);
    else if (b.dataset.known != null) {
      w.known = !w.known;  // at once; the refresh that the known event brings confirms it
      tr.outerHTML = wordRowHTML(w, i);
      setKnown([w.lemma], w.known);
    } else if (b.dataset.deck != null && !b.classList.contains("done")) addWordCard(w, b);
  };

  const kind = recall("phrasesKind", "collocation");
  if (kind in PHRASE_HINTS) P.kind = kind;
  $("#ph-kinds").onclick = (e) => {
    const b = e.target.closest("button[data-kind]");
    if (b) { P.kind = b.dataset.kind; store("phrasesKind", P.kind); P.rows = []; loadPhrases(); }
  };
  $("#ph-game").onchange = (e) => { P.game = e.target.value; P.rows = []; loadPhrases(); };
  const hidePhrases = $("#ph-hide-known");
  hidePhrases.checked = recall("phrasesHideKnown", "0") === "1";
  hidePhrases.onchange = () => { store("phrasesHideKnown", hidePhrases.checked ? "1" : "0"); P.rows = []; loadPhrases(); };
  $("#ph-more").onclick = () => loadPhrases(true);
  $("#ph-list").onclick = (e) => {
    const b = e.target.closest("button[data-i]");
    if (!b) return;
    selectPhrase(P.rows[+b.dataset.i]);
    // In a narrow window the details are below the list.
    if (matchMedia("(max-width: 920px)").matches) $(".ph-detail").scrollIntoView({ behavior: "smooth" });
  };
  $("#ph-body").onclick = onPhraseClick;

  $("#line-text").onclick = (e) => {
    const el = e.target.closest(".w.c");
    if (el) selectWord(+el.dataset.i);
  };
  $("#btn-explain").onclick = () => explain(false);
  $("#btn-reexplain").onclick = () => explain(true);
  $("#btn-prev").onclick = () => step(-1);
  $("#btn-next").onclick = () => step(1);
  $("#btn-live").onclick = () => { if (S.order.length) show(S.order[S.order.length - 1], { follow: true }); };
  $("#btn-known-all").onclick = () => {
    const line = S.lines.get(S.cur);
    if (line) setKnown([...new Set(line.words.filter((w) => w.content).map((w) => w.lemma))], true);
  };
  const furi = $("#opt-furigana");
  furi.checked = recall("furigana", "1") === "1";
  furi.onchange = () => { store("furigana", furi.checked ? "1" : "0"); $("#line-text").classList.toggle("nofuri", !furi.checked); };
  const official = $("#opt-official");
  official.checked = recall("official", "1") === "1";
  official.onchange = () => {
    store("official", official.checked ? "1" : "0");
    S.revealed.clear();
    const line = S.lines.get(S.cur);
    if (line) renderOfficial(line);
  };
  $("#line-official").onclick = (e) => {
    if (!e.target.closest("[data-reveal]") || S.cur == null) return;
    S.revealed.add(S.cur);
    renderOfficial(S.lines.get(S.cur));
  };
  $("#opt-auto").onchange = (e) => saveSettings({ auto_explain: e.target.checked }).catch((err) => toast(err.message, true));

  $("#explain-body").onclick = (e) => {
    const b = e.target.closest("button[data-v]");
    if (!b) return;
    const v = S.expl.get(S.cur).vocabulary[+b.dataset.v];
    addCard({ word: v.word, reading: v.reading, meaning: v.meaning, note: v.note }, b);
  };
  $("#history").onclick = (e) => {
    const li = e.target.closest("li[data-id]");
    if (li) show(+li.dataset.id, { follow: +li.dataset.id === S.order[S.order.length - 1] });
  };
  $("#ask-form").onsubmit = (e) => {
    e.preventDefault();
    const q = $("#ask-input").value.trim();
    if (q) { $("#ask-input").value = ""; ask(q); }
  };
  $("#ask-input").onkeydown = (e) => { if (e.key === "Enter" && (e.ctrlKey || e.metaKey)) $("#ask-form").requestSubmit(); };
  $("#btn-clear-chat").onclick = async () => {
    if (S.cur == null) return;
    await api("DELETE", `/api/lines/${S.cur}/chat`);
    S.chat.set(S.cur, []);
    renderChat();
  };
  $("#paste-form").onsubmit = async (e) => {
    e.preventDefault();
    const text = $("#paste-text").value.trim();
    if (!text) return;
    S.follow = true;
    await api("POST", "/api/lines", { text, name: $("#paste-name").value.trim() });
    $("#paste-text").value = "";
  };
  $("#deck-body").onclick = async (e) => {
    const b = e.target.closest("button[data-del]");
    if (b) { await api("DELETE", `/api/deck/${b.dataset.del}`); loadDeck(); }
  };

  $("#settings-form").onchange = (e) => {
    if (e.target.name === "backend") showBackendFields(e.target.value);
    if (e.target.name === "game_profile") showGameFields(e.target.value);
  };
  $("#settings-form").onsubmit = async (e) => {
    e.preventDefault();
    try {
      await saveSettings(readSettings());
      $("#save-result").textContent = "Saved.";
      if (S.sel != null) selectWord(S.sel);  // re-render the dictionary panel
    } catch (err) { $("#save-result").textContent = err.message; }
  };
  $("#btn-test").onclick = async () => {
    const out = $("#test-result");
    out.innerHTML = `<span class="spinner"></span>Saving and testing…`;
    try {
      await saveSettings(readSettings());
      const r = await api("POST", "/api/backend/test");
      out.textContent = `OK: 猫 = “${r.answer}” (${r.info})`;
    } catch (err) {
      out.innerHTML = `<span class="error">${esc(err.message)}</span>`;
    }
  };

  $("#btn-import").onclick = () => $("#import-file").click();
  $("#import-file").onchange = (e) => {
    const file = e.target.files[0];
    e.target.value = "";  // so that the same file can be chosen again
    if (file) importData(file);
  };

  document.addEventListener("keydown", (e) => {
    if (e.target.closest("input, textarea, select") || e.ctrlKey || e.altKey || e.metaKey) return;
    if (e.key === "/") { e.preventDefault(); openDict(); return; }
    if (!$("#tab-study").classList.contains("active")) return;
    if (e.key === "ArrowLeft") step(-1);
    else if (e.key === "ArrowRight") step(1);
    else if (e.key === "e") explain(false);
    else if (e.key === "l") $("#btn-live").click();
    else if (e.key === "f") { furi.checked = !furi.checked; furi.onchange(); }
    else if (e.key === "t") { official.checked = !official.checked; official.onchange(); }
  });
}

async function init() {
  wire();
  const st = await api("GET", "/api/state");
  S.settings = st.settings;
  S.backendLabel = st.backend;
  $("#backend-label").textContent = st.backend;
  fillProfiles(st.profiles);
  fillSettings(st.settings);
  const lines = await api("GET", "/api/lines?limit=200");
  for (const l of lines) upsertLine(l);
  renderHistory();
  renderRecent();
  const dictLink = location.hash.match(/^#dict=(.+)$/);  // deep link: #dict=<query>
  if (dictLink) { try { openDict(decodeURIComponent(dictLink[1])); } catch { /* bad escape */ } }
  const linked = +(location.hash.match(/^#line=(\d+)$/) || [])[1];  // deep link: #line=<id>
  if (S.lines.has(linked)) show(linked);
  else if (S.order.length) show(S.order[S.order.length - 1], { follow: true });
  connectEvents();
  loadDeck();
  showImported();
}

init().catch((err) => toast(err.message, true));
