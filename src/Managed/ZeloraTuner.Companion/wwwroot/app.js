// Zelora Tuner web companion - live telemetry, benchmark library and remote hotkeys.
// No external libraries; talks only to the hub that served this page.
"use strict";

const LOGIN_TEXT = {
  tr: { title: "Erişim belirteci", hint: "Kontrol panelinde Ayarlar → Web eşlikçisi bölümündeki bağlantıyı açın veya belirteci yapıştırın.", button: "Bağlan", error: "Belirteç geçersiz veya çok fazla deneme yapıldı." },
  en: { title: "Access token", hint: "Open the link from Settings → Web companion in the control panel, or paste the token.", button: "Connect", error: "Invalid token or too many attempts." },
  de: { title: "Zugriffstoken", hint: "Öffnen Sie den Link unter Einstellungen → Web-Begleiter im Kontrollzentrum oder fügen Sie das Token ein.", button: "Verbinden", error: "Ungültiges Token oder zu viele Versuche." },
};

const TILES = ["FpsInstant", "FpsLow1", "FrameTime", "GpuLoad", "GpuHotspot", "GpuTemp", "CpuMaxCoreLoad", "CpuPackageTemp", "GpuVramUsed", "NetPing"];
const CATEGORIES = ["Frames", "Cpu", "Gpu", "Memory", "Disk", "Network"];

const state = { token: null, meta: null, strings: {}, numberFormats: new Map(), ws: null, retry: 1000, frames: [], selectedRun: null };
const $ = (id) => document.getElementById(id);
const t = (key, ...args) => {
  let s = state.strings[key] ?? key;
  args.forEach((a, i) => { s = s.replace(`{${i}}`, a); });
  return s;
};

// ------------------------------------------------------------------ token / login --
function loginLanguage() {
  const lang = (navigator.language || "en").slice(0, 2).toLowerCase();
  return LOGIN_TEXT[lang] ? lang : "en";
}

function readToken() {
  const hash = new URLSearchParams(location.hash.slice(1));
  const fromLink = hash.get("t");
  if (fromLink) {
    try { localStorage.setItem("zt_token", fromLink); } catch { /* private mode: keep in memory */ }
    history.replaceState(null, "", location.pathname);  // keep the token out of the address bar / history
    return fromLink;
  }
  try { return localStorage.getItem("zt_token"); } catch { return null; }
}

function showLogin(failed) {
  const text = LOGIN_TEXT[loginLanguage()];
  document.documentElement.lang = loginLanguage();
  $("loginTitle").textContent = text.title;
  $("loginHint").textContent = text.hint;
  $("loginButton").textContent = text.button;
  $("loginError").textContent = text.error;
  $("loginError").classList.toggle("hidden", !failed);
  $("login").classList.remove("hidden");
  $("app").classList.add("hidden");
}

$("loginForm").addEventListener("submit", (e) => {
  e.preventDefault();
  const value = $("tokenInput").value.trim();
  if (!value) return;
  state.token = value;
  try { localStorage.setItem("zt_token", value); } catch { /* ignore */ }
  start();
});

async function api(path, options = {}) {
  const response = await fetch(path, { ...options, headers: { ...(options.headers || {}), Authorization: `Bearer ${state.token}` }, cache: "no-store" });
  if (response.status === 401 || response.status === 429) {
    const error = new Error("unauthorized");
    error.unauthorized = true;
    throw error;
  }
  return response;
}

// ------------------------------------------------------------------ formatting -----
function decimalsOf(format) {
  const dot = format.indexOf(".");
  return dot < 0 ? 0 : (format.slice(dot + 1).match(/[0#]/g) || []).length;
}

function formatNumber(value, decimals) {
  if (value === null || value === undefined || !Number.isFinite(value)) return "—";
  const key = decimals;
  if (!state.numberFormats.has(key)) {
    state.numberFormats.set(key, new Intl.NumberFormat(state.meta?.language || "en", { minimumFractionDigits: decimals, maximumFractionDigits: decimals }));
  }
  return state.numberFormats.get(key).format(value);
}

function metricIndex(id) { return state.meta.metrics.findIndex((m) => m.id === id); }

// ------------------------------------------------------------------ charts ---------
function setupCanvas(canvas) {
  const ratio = window.devicePixelRatio || 1;
  const width = canvas.clientWidth;
  const height = canvas.clientHeight || Number(canvas.getAttribute("height"));
  if (canvas.width !== Math.round(width * ratio) || canvas.height !== Math.round(height * ratio)) {
    canvas.width = Math.round(width * ratio);
    canvas.height = Math.round(height * ratio);
  }
  const ctx = canvas.getContext("2d");
  ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
  ctx.clearRect(0, 0, width, height);
  return { ctx, width, height };
}

// series: [{ x: [], y: [], color, fill, band: {min, max} }]
function drawChart(canvas, series, opts = {}) {
  const { ctx, width, height } = setupCanvas(canvas);
  const left = 40, right = 8, top = 8, bottom = 18;
  let xMin = Infinity, xMax = -Infinity, yMin = opts.yMin ?? Infinity, yMax = opts.yMax ?? -Infinity;
  for (const s of series) {
    s.x.forEach((x, i) => {
      if (s.y[i] === null || !Number.isFinite(s.y[i])) return;
      xMin = Math.min(xMin, x); xMax = Math.max(xMax, x);
      const hi = s.band ? s.band.max[i] ?? s.y[i] : s.y[i];
      const lo = s.band ? s.band.min[i] ?? s.y[i] : s.y[i];
      if (opts.yMax === undefined) yMax = Math.max(yMax, hi);
      if (opts.yMin === undefined) yMin = Math.min(yMin, lo);
    });
  }
  if (!Number.isFinite(xMin)) {
    ctx.fillStyle = "#94A3B8"; ctx.font = "13px Segoe UI, sans-serif"; ctx.fillText("—", width / 2, height / 2);
    return;
  }
  if (xMax === xMin) xMax = xMin + 1;
  if (opts.yMin === undefined) yMin = Math.max(0, yMin - (yMax - yMin) * 0.08);
  if (opts.yMax === undefined) yMax = yMax + (yMax - yMin) * 0.08 + 0.5;
  const px = (x) => left + (x - xMin) / (xMax - xMin) * (width - left - right);
  const py = (y) => height - bottom - (Math.min(Math.max(y, yMin), yMax) - yMin) / (yMax - yMin) * (height - top - bottom);
  ctx.font = "10px Segoe UI, sans-serif";
  ctx.fillStyle = "rgba(148,163,184,.8)";
  ctx.strokeStyle = "rgba(248,250,252,.08)";
  for (let i = 0; i <= 4; i++) {
    const v = yMin + (yMax - yMin) * i / 4, y = py(v);
    ctx.beginPath(); ctx.moveTo(left, y); ctx.lineTo(width - right, y); ctx.stroke();
    ctx.fillText(formatNumber(v, opts.yDecimals ?? 0), 2, y + 3);
  }
  ctx.fillText(formatNumber(xMin, 0) + (opts.xUnit || ""), left, height - 4);
  const lastLabel = formatNumber(xMax, 0) + (opts.xUnit || "");
  ctx.fillText(lastLabel, width - right - ctx.measureText(lastLabel).width, height - 4);
  for (const [value, label] of opts.refs || []) {
    if (value <= yMin || value >= yMax) continue;
    ctx.setLineDash([4, 3]); ctx.strokeStyle = "rgba(148,163,184,.45)";
    ctx.beginPath(); ctx.moveTo(left, py(value)); ctx.lineTo(width - right, py(value)); ctx.stroke(); ctx.setLineDash([]);
    ctx.fillText(label, width - right - ctx.measureText(label).width, py(value) - 3);
  }
  for (const s of series) {
    if (s.band) {
      ctx.fillStyle = s.color + "33";
      ctx.beginPath();
      s.x.forEach((x, i) => { const v = s.band.max[i]; if (v !== null) (i ? ctx.lineTo : ctx.moveTo).call(ctx, px(x), py(v)); });
      for (let i = s.x.length - 1; i >= 0; i--) { const v = s.band.min[i]; if (v !== null) ctx.lineTo(px(s.x[i]), py(v)); }
      ctx.closePath(); ctx.fill();
    }
    ctx.strokeStyle = s.color; ctx.lineWidth = 1.6; ctx.lineJoin = "round";
    ctx.beginPath();
    let open = false, firstX = 0, lastX = 0;
    s.x.forEach((x, i) => {
      const v = s.y[i];
      if (v === null || !Number.isFinite(v)) { open = false; return; }
      if (!open) { ctx.moveTo(px(x), py(v)); firstX = px(x); open = true; } else ctx.lineTo(px(x), py(v));
      lastX = px(x);
    });
    ctx.stroke();
    if (s.fill) {
      ctx.lineTo(lastX, height - bottom); ctx.lineTo(firstX, height - bottom); ctx.closePath();
      ctx.fillStyle = s.color + "33"; ctx.fill();
    }
  }
}

// ------------------------------------------------------------------ live view ------
function buildLive() {
  const tiles = $("tiles");
  tiles.textContent = "";
  for (const id of TILES) {
    const m = state.meta.metrics[metricIndex(id)];
    if (!m) continue;
    const tile = document.createElement("div");
    tile.className = "tile" + (id === "FpsInstant" ? " accent" : "");
    tile.dataset.metric = id;
    tile.innerHTML = `<small></small><span class="v">—</span><span class="u"></span>`;
    tile.querySelector("small").textContent = m.label;
    tile.querySelector(".u").textContent = m.unit;
    tiles.appendChild(tile);
  }
  const groups = $("groups");
  groups.textContent = "";
  for (const category of CATEGORIES) {
    const card = document.createElement("div");
    card.className = "card";
    const title = document.createElement("h3");
    title.textContent = t("Card_" + category);
    const grid = document.createElement("div");
    grid.className = "group";
    for (const m of state.meta.metrics.filter((x) => x.category === category)) {
      const row = document.createElement("div");
      row.className = "row";
      row.dataset.metric = m.id;
      row.innerHTML = "<span></span><span>—</span>";
      row.firstChild.textContent = m.label;
      grid.appendChild(row);
    }
    card.append(title, grid);
    groups.appendChild(card);
  }
}

function onLive(msg) {
  $("dot").className = "dot " + (msg.connected ? "on" : msg.engine === "stale" ? "stale" : "off");
  $("conn").textContent = msg.connected ? t("Web_Connected") : msg.engine === "stale" ? t("Web_Stale") : t("Web_EngineOff");
  $("target").textContent = msg.target || t("Web_NoGame");
  $("profile").textContent = msg.profile || "";
  $("api").textContent = msg.api || "";
  $("api").classList.toggle("hidden", !msg.api);
  $("rec").classList.toggle("hidden", !msg.recording);
  $("rec").textContent = `${t("Bench_RecLabel")} ${Math.floor(msg.recordSeconds / 60)}:${String(Math.floor(msg.recordSeconds % 60)).padStart(2, "0")}`;
  $("btnBenchmark").textContent = msg.recording ? t("Web_StopBenchmark") : t("Web_StartBenchmark");
  $("btnOverlay").textContent = msg.overlay ? t("Web_HideOverlay") : t("Web_ShowOverlay");
  $("bottleneck").textContent = msg.bottleneck || "—";
  $("inGame").textContent = msg.inGame || "";
  const severity = ["", "warning", "critical"];
  state.meta.metrics.forEach((m, i) => {
    const value = msg.metrics[i];
    const text = formatNumber(value, m.decimals);
    const sev = severity[msg.severity[i] || 0];
    const tile = document.querySelector(`.tile[data-metric="${m.id}"]`);
    if (tile) {
      tile.querySelector(".v").textContent = text;
      tile.classList.toggle("warning", sev === "warning");
      tile.classList.toggle("critical", sev === "critical");
    }
    const row = document.querySelector(`.row[data-metric="${m.id}"]`);
    if (row) {
      row.lastChild.textContent = Number.isFinite(value) && value !== null && m.unit ? `${text} ${m.unit}` : text;
      row.className = "row " + sev;
    }
  });
  const y = msg.frames && msg.frames.length > 1 ? msg.frames : [];
  drawChart($("ftChart"), [{ x: y.map((_, i) => i), y, color: "#22C55E", fill: true }],
    { yMin: 0, yDecimals: 0, refs: [[1000 / 60, "60"], [1000 / 30, "30"]] });
}

function connectSocket() {
  const scheme = location.protocol === "https:" ? "wss" : "ws";
  const ws = new WebSocket(`${scheme}://${location.host}/ws?t=${encodeURIComponent(state.token)}`);
  state.ws = ws;
  ws.onopen = () => { state.retry = 1000; };
  ws.onmessage = (e) => {
    const msg = JSON.parse(e.data);
    if (msg.type === "live") onLive(msg);
    else if (msg.type === "benchmarks") loadRuns();
  };
  ws.onclose = () => {
    $("dot").className = "dot off";
    $("conn").textContent = t("Web_Disconnected");
    setTimeout(connectSocket, state.retry);
    state.retry = Math.min(state.retry * 2, 15000);
  };
}

for (const button of document.querySelectorAll("[data-action]")) {
  button.addEventListener("click", async () => {
    button.disabled = true;
    try {
      const response = await api("/api/action", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ action: button.dataset.action }) });
      if (!response.ok) alert(t("Web_ActionFailed"));
    } catch (error) {
      if (error.unauthorized) showLogin(true);
    } finally {
      button.disabled = false;
    }
  });
}

// ------------------------------------------------------------------ runs view ------
async function loadRuns() {
  const runs = await (await api("/api/benchmarks")).json();
  const list = $("runList");
  list.textContent = "";
  $("noRuns").classList.toggle("hidden", runs.length > 0);
  for (const run of runs) {
    const item = document.createElement("li");
    const left = document.createElement("div");
    const name = document.createElement("b");
    name.textContent = run.summary.game;
    const when = document.createElement("small");
    when.textContent = " " + new Date(run.summary.startedUtc).toLocaleString(state.meta.language);
    left.append(name, document.createElement("br"), when);
    const fps = document.createElement("span");
    fps.textContent = `${formatNumber(run.summary.averageFps, 1)} FPS`;
    item.append(left, fps);
    item.classList.toggle("active", run.id === state.selectedRun);
    item.addEventListener("click", () => showRun(run.id));
    list.appendChild(item);
  }
}

async function showRun(id) {
  state.selectedRun = id;
  for (const li of $("runList").children) li.classList.remove("active");
  const run = await (await api(`/api/benchmarks/${encodeURIComponent(id)}`)).json();
  const s = run.summary;
  $("runDetail").classList.remove("hidden");
  $("runTitle").textContent = `${s.game} · ${new Date(s.startedUtc).toLocaleString(state.meta.language)}`;
  $("runHw").textContent = [s.cpu, s.gpu].filter(Boolean).join(" · ");
  const summary = $("runSummary");
  summary.textContent = "";
  for (const [label, value] of [
    [t("Web_Avg"), formatNumber(s.averageFps, 1)], [t("Web_Low1"), formatNumber(s.onePercentLowFps, 1)],
    [t("Web_Low01"), formatNumber(s.pointOnePercentLowFps, 1)], [t("Web_P99"), formatNumber(s.frameTimeP99Ms, 2) + " ms"],
    [t("Web_Stutters"), String(s.stutters)], [t("Web_Duration"), formatNumber(s.durationSeconds, 0) + " s"]]) {
    const tile = document.createElement("div");
    tile.className = "tile";
    const small = document.createElement("small");
    small.textContent = label;
    const v = document.createElement("span");
    v.className = "v";
    v.textContent = value;
    tile.append(small, v);
    summary.appendChild(tile);
  }
  drawChart($("runFt"), [{ x: run.frameTime.t, y: run.frameTime.mean, color: "#22C55E", band: { min: run.frameTime.min, max: run.frameTime.max } }],
    { yDecimals: 0, xUnit: " s", refs: [[1000 / 60, "60 FPS"], [1000 / 30, "30 FPS"]] });
  drawChart($("runPct"), [{ x: run.percentile.map((_, i) => i * 0.5), y: run.percentile, color: "#F97316" }], { yDecimals: 1, xUnit: "%" });
  drawChart($("runFps"), [{ x: run.fps.map((_, i) => i), y: run.fps, color: "#3B82F6", fill: true }], { yDecimals: 0, xUnit: " s" });
}

// ------------------------------------------------------------------ start ----------
function applyStrings() {
  document.documentElement.lang = state.meta.language;
  const set = (id, key) => { $(id).textContent = t(key); };
  set("subtitle", "Web_Subtitle"); set("tabLive", "Web_TabLive"); set("tabRuns", "Web_TabRuns"); set("lblTarget", "Web_Target");
  set("lblFrameTime", "Web_FrameTime"); set("lblBottleneck", "Card_Bottleneck"); set("lblControls", "Web_Controls");
  set("btnPrev", "Web_PrevProfile"); set("btnNext", "Web_NextProfile"); set("btnMute", "Web_MuteAlerts");
  set("lblRuns", "Web_Runs"); set("noRuns", "Web_NoRuns"); set("lblRunFt", "Web_RunFrameTime"); set("lblRunPct", "Web_RunPercentile"); set("lblRunFps", "Web_RunFps");
}

for (const tab of document.querySelectorAll(".tabs button")) {
  tab.addEventListener("click", () => {
    for (const b of document.querySelectorAll(".tabs button")) b.classList.toggle("active", b === tab);
    $("live").classList.toggle("hidden", tab.dataset.tab !== "live");
    $("runs").classList.toggle("hidden", tab.dataset.tab !== "runs");
    if (tab.dataset.tab === "runs") loadRuns().catch(() => {});
  });
}

async function start() {
  state.token = state.token || readToken();
  if (!state.token) { showLogin(false); return; }
  try {
    state.meta = await (await api("/api/meta")).json();
  } catch (error) {
    showLogin(Boolean(error.unauthorized));
    return;
  }
  state.strings = state.meta.strings;
  state.numberFormats.clear();
  applyStrings();
  buildLive();
  $("controls").classList.toggle("hidden", !state.meta.control);
  $("login").classList.add("hidden");
  $("app").classList.remove("hidden");
  if (!state.ws) connectSocket();
}

start();
