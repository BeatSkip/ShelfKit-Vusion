"use strict";

/* ShelfKit-Server front end. Plain JS, no build step.
 *
 * Screens: Fleet (home), Queue, Logs, Hubs, Apps and more, picked in the sidebar, plus a tag inspector that docks
 * over any of them. Everything the server knows arrives from /api/poll several
 * times a second and the screens are views over that. Lists update in place by key
 * (syncKeyed), so a poll never steals keyboard focus, closes a menu or reloads a
 * thumbnail. Nothing here renders a bitmap: the server renders, the page shows PNGs.
 */

const POLL_MS = 200;          // the console wants to feel live
const MAX_DOM_LINES = 2000;
// Tags check in every 120 s, back off to 300 s when idle and to 600 s on a weak link
// (SHELF_POLL_* in shelf_config.h). The thresholds below come from the Settings screen;
// these are only the values used until the first state arrives, and they match the
// server's defaults in shelfkit/prefs.py.
let prefs = {
  late_after_s: 330, silent_after_s: 630, forget_after_s: 900, low_battery_v: 2.5,
  fleet_view: "wall", wall_size: "full", axsdb_path: "", public_url: "",
  show_tag_port: true, hub_port: "", tag_port: "", inspector_order: [], shelf_names: {},
};
// Tag sizes on the shelf wall as a fraction of one panel pixel per screen pixel. The same
// names are validated by the server (WALL_SIZES in shelfkit/prefs.py).
const SIZES = { large: 1.5, full: 1, medium: 0.75, half: 0.5, small: 0.33 };
const PANEL_DEFAULT = [152, 296];        // Europa, for a tag whose board is not known
const THEME_KEY = "shelfkit-theme";

const STATUS_LABEL = {
  online: "Online", waiting: "Waiting", sending: "Sending", late: "Late", silent: "Silent",
};
const STATUS_RANK = { sending: 0, waiting: 1, online: 2, late: 3, silent: 4 };
const FILTERS = [
  ["all", "All"], ["online", "Online"], ["waiting", "Waiting"], ["late", "Late"],
  ["silent", "Silent"], ["alert", "Needs attention"],
];
const JOB_LABEL = {
  image: "Image", service: "Service label", firmware: "Firmware", id: "New ID",
  wipe: "Factory reset", read: "Flash read", interval: "Ping interval",
  nfc: "NFC link", rail: "Power mode",
};
const JOB_STATE = {
  pending: "Waiting for the tag", running: "Running", done: "Done", failed: "Failed",
  cancelled: "Cancelled",
};
const JOB_MARK = {
  pending: "s-waiting", running: "s-sending", done: "s-online", failed: "s-alert",
  cancelled: "s-silent",
};
const $ = (id) => document.getElementById(id);

// ── the panel's own lettering ──────────────────────────────────────────────
// A 5x7 bitmap font for tag IDs, so an ID looks like what the panel can print.
const GLYPHS = {
  0: "01110 10001 10011 10101 11001 10001 01110",
  1: "00100 01100 00100 00100 00100 00100 01110",
  2: "01110 10001 00001 00010 00100 01000 11111",
  3: "11111 00010 00100 00010 00001 10001 01110",
  4: "00010 00110 01010 10010 11111 00010 00010",
  5: "11111 10000 11110 00001 00001 10001 01110",
  6: "00110 01000 10000 11110 10001 10001 01110",
  7: "11111 00001 00010 00100 01000 01000 01000",
  8: "01110 10001 10001 01110 10001 10001 01110",
  9: "01110 10001 10001 01111 00001 00010 01100",
  A: "01110 10001 10001 11111 10001 10001 10001",
  B: "11110 10001 10001 11110 10001 10001 11110",
  C: "01110 10001 10000 10000 10000 10001 01110",
  D: "11100 10010 10001 10001 10001 10010 11100",
  E: "11111 10000 10000 11110 10000 10000 11111",
  F: "11111 10000 10000 11110 10000 10000 10000",
  H: "10001 10001 10001 11111 10001 10001 10001",
  I: "01110 00100 00100 00100 00100 00100 01110",
  K: "10001 10010 10100 11000 10100 10010 10001",
  L: "10000 10000 10000 10000 10000 10000 11111",
  S: "01111 10000 10000 01110 00001 00001 11110",
  T: "11111 00100 00100 00100 00100 00100 00100",
};

function pixelPath(text) {
  let path = "";
  [...text].forEach((char, index) => {
    const glyph = GLYPHS[char];
    if (!glyph) return;
    glyph.split(" ").forEach((bits, y) => {
      [...bits].forEach((bit, x) => {
        if (bit === "1") path += `M${index * 6 + x} ${y}h1v1h-1z`;
      });
    });
  });
  return path;
}

function pixelText(text, scale) {
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.classList.add("pixel");
  svg.setAttribute("role", "img");
  const path = document.createElementNS(ns, "path");
  svg.append(path);
  setPixelText(svg, text, scale);
  return svg;
}

function setPixelText(svg, text, scale) {
  if (svg.dataset.text === text && svg.dataset.scale === String(scale)) return;
  svg.dataset.text = text;
  svg.dataset.scale = String(scale);
  const width = text.length * 6 - 1;
  svg.setAttribute("viewBox", `0 0 ${width} 7`);
  svg.setAttribute("width", String(width * scale));
  svg.setAttribute("height", String(7 * scale));
  svg.setAttribute("aria-label", text);
  svg.firstChild.setAttribute("d", pixelPath(text));
}

// ── element references ─────────────────────────────────────────────────────
const ui = {
  status: $("status"),
  nav: $("nav"),
  navQueue: $("nav-queue"),
  theme: $("theme-toggle"),
  linkState: $("link-state"),
  linkMark: $("link-mark"),
  linkText: $("link-text"),
  transfer: $("transfer"),
  transferFill: $("transfer-fill"),
  screens: [...document.querySelectorAll(".screen")],

  fleetHeadline: $("fleet-headline"),
  fleetSubline: $("fleet-subline"),
  fleetOpenHub: $("fleet-open-hub"),
  fleetSearch: $("fleet-search"),
  fleetFilters: $("fleet-filters"),
  fleetView: $("fleet-view"),
  wallSize: $("wall-size"),
  fleetWall: $("fleet-wall"),
  fleetTableWrap: $("fleet-table-wrap"),
  fleetTable: $("fleet-table"),
  fleetRows: $("fleet-rows"),
  fleetAll: $("fleet-all"),
  fleetBulk: $("fleet-bulk"),
  fleetSelected: $("fleet-selected"),
  fleetEmpty: $("fleet-empty"),
  fleetNoMatch: $("fleet-nomatch"),
  fleetForgetStale: $("fleet-forget-stale"),
  bulkService: $("bulk-service"),
  bulkNfc: $("bulk-nfc"),
  bulkFw: $("bulk-fw"),
  bulkFlash: $("bulk-flash"),
  bulkForget: $("bulk-forget"),
  bulkClear: $("bulk-clear"),

  queueWrap: $("queue-wrap"),
  queueRows: $("queue-rows"),
  queueEmpty: $("queue-empty"),
  queueCancel: $("queue-cancel"),
  flashVersion: $("flash-version"),

  logsWrap: $("logs-wrap"),
  logsTag: $("logs-tag"),
  logsEvent: $("logs-event"),
  logsSync: $("logs-sync"),
  logsRows: $("logs-rows"),
  logsEmpty: $("logs-empty"),

  panes: $("panes"),
  navShelves: $("nav-shelves"),
  navShelvesGroup: $("nav-shelves-group"),
  hubsSummary: $("hubs-summary"),
  hubsAdd: $("hubs-add"),
  hubsList: document.querySelector(".hubs-list"),
  hubsAll: document.querySelector('.hubs-item[data-view="all"]'),
  hubsCount: $("hubs-count"),
  hubsHubs: $("hubs-hubs"),
  hubsDebug: $("hubs-debug"),
  hubsDebugTitle: $("hubs-debug-title"),
  hubsOverview: $("hubs-overview"),
  hubsTiles: $("hubs-tiles"),
  hubsRows: $("hubs-rows"),
  hubsAttention: $("hubs-attention"),
  hubsActivity: $("hubs-activity"),
  hubsConsole: $("hubs-console"),
  hubDetail: $("hub-detail"),
  hubName: $("hub-name"),
  hubSub: $("hub-sub"),
  hubPill: $("hub-pill"),
  hubRemove: $("hub-remove"),
  hubPort: $("hub-port"),
  hubRename: $("hub-rename"),
  hubTabs: $("hub-tabs"),
  hubTabPanel: $("hub-tab-panel"),
  hubRows: $("hub-rows"),
  hubCapsSection: $("hub-caps-section"),
  settingsTabs: $("settings-tabs"),
  settingsActions: $("settings-actions"),
  hubBanner: $("hub-banner"),
  hubCaps: $("hub-caps"),
  copyLogs: $("copy-logs"),
  displayWarning: $("display-warning"),
  displayEnabled: $("display-enabled"),
  displayTitle: $("display-title-input"),
  displayTimeout: $("display-timeout"),
  displayInterval: $("display-interval"),
  displayAlias: $("display-alias"),
  displayStats: $("display-stats"),
  displayStatsInterval: $("display-stats-interval"),
  displayRotate: $("display-rotate"),
  displayRefresh: $("display-refresh"),
  displayResult: $("display-result"),
  displayShown: $("display-shown"),

  inspector: $("inspector"),
  inspectorId: $("inspector-id"),
  inspectorAlias: $("inspector-alias"),
  inspectorPick: $("inspector-pick"),
  inspectorPrev: $("inspector-prev"),
  inspectorNext: $("inspector-next"),
  inspectorSections: $("inspector-sections"),
  inspectorClose: $("inspector-close"),
  inspectorGlass: $("inspector-glass"),
  inspectorFacts: $("inspector-facts"),
  inspectorAlert: $("inspector-alert"),
  inspectorInterval: $("inspector-interval"),
  inspectorIntervalNote: $("inspector-interval-note"),
  inspectorRail: $("inspector-rail"),
  inspectorRailNote: $("inspector-rail-note"),
  inspectorRadio: $("inspector-radio"),
  inspectorRadioNote: $("inspector-radio-note"),
  inspectorMulticast: $("inspector-multicast"),
  inspectorMcStatus: $("inspector-mc-status"),
  setHubRadio: $("set-hub-radio"),
  setRadioMove: $("set-radio-move"),
  setRadioNote: $("set-radio-note"),
  inspectorService: $("inspector-service"),
  inspectorNfc: $("inspector-nfc"),
  inspectorForm: $("inspector-form"),
  inspectorAliasInput: $("inspector-alias-input"),
  inspectorNotes: $("inspector-notes"),
  inspectorRow: $("inspector-row"),
  inspectorCol: $("inspector-col"),
  inspectorSave: $("inspector-save"),
  inspectorNewId: $("inspector-newid"),
  inspectorAssign: $("inspector-assign"),
  inspectorFw: $("inspector-fw"),
  inspectorFlash: $("inspector-flash"),
  inspectorFwStatus: $("inspector-fw-status"),
  inspectorRead: $("inspector-read"),
  inspectorReadStatus: $("inspector-read-status"),
  inspectorReadInfo: $("inspector-read-info"),
  inspectorReadFiles: $("inspector-read-files"),
  inspectorReadBin: $("inspector-read-bin"),
  inspectorReadTxt: $("inspector-read-txt"),
  inspectorForget: $("inspector-forget"),
  inspectorWipe: $("inspector-wipe"),

  setLate: $("set-late"),
  setSilent: $("set-silent"),
  setForget: $("set-forget"),
  setBattery: $("set-battery-v"),
  setView: $("set-view"),
  setSize: $("set-size"),
  settingsForm: $("settings-form"),
  settingsSave: $("settings-save"),
  settingsReset: $("settings-reset"),
  settingsNote: $("settings-note"),
  aliasesImport: $("aliases-import"),
  aliasesFile: $("aliases-file"),
  aliasesResult: $("aliases-result"),
  setAxsdb: $("set-axsdb"),
  setPublicUrl: $("set-public-url"),
  setHubLed: $("set-hub-led"),
  setAxsdbState: $("set-axsdb-state"),

  navFlash: $("nav-flash"),
  flashForm: $("flash-form"),
  flashMethod: $("flash-method"),
  flashMethodHint: $("flash-method-hint"),
  flashFile: $("flash-file"),
  flashPane: $("flash-pane"),
  flashPaneField: $("flash-pane-field"),
  flashPartial: $("flash-partial"),
  flashPartialField: $("flash-partial-field"),
  flashWarning: $("flash-warning"),
  flashStart: $("flash-start"),
  flashCancel: $("flash-cancel"),
  flashResult: $("flash-result"),
  flashSub: $("flash-sub"),
  flashSteps: $("flash-steps"),
  flashError: $("flash-error"),
  flashLog: $("flash-log"),

  portOptions: $("port-options"),
  toasts: $("toasts"),
};

// ── global state ───────────────────────────────────────────────────────────
let state = null;                 // last /api/state
let screen = "fleet";
let busy = false;
let timer = null;

const panes = new Map();          // console panes: key -> view
const logs = new Map();           // key -> [{stamp, text}] retained lines
const lastSeq = new Map();        // key -> highest sequence number already shown
const events = [];                // {id, at, hex, event, detail, count} from the server
const picked = new Set();         // fleet selection, hex strings
let pickAnchor = null;            // the last tag clicked: where a Shift+click range starts
const cursorState = new Map();    // key -> "epoch:seq" for /api/poll
const replayed = new Set();       // panes whose retained history we have announced
const lastThumb = new Map();      // hex -> frame last seen on the wall (for the refresh)
let eventCursor = 0;              // newest event id the page has asked for
let newestEventId = 0;            // newest event id the page has shown
let fleetFilter = "all";
let fleetSearch = "";
let fleetSort = { key: "hex", dir: 1 };
let fleetView = prefs.fleet_view;
let wallSize = prefs.wall_size;
let prefsSignature = "";          // the server's prefs as last applied here
let inspected = null;             // hex of the open tag
let formDirty = false;            // the inspector form has unsaved typing
const signatures = {};

function stored(key, fallback) {
  try {
    return localStorage.getItem(key) || fallback;
  } catch (err) {
    return fallback;
  }
}

function store(key, value) {
  try {
    localStorage.setItem(key, value);
  } catch (err) {
    /* storage disabled: the choice just will not survive the reload */
  }
}

/** The shelf wall's scale, and the pixel-font sizes that go with it. */
function wallScale() {
  return SIZES[wallSize] ?? 1;
}
function captionIdScale() {
  const scale = wallScale();
  return scale >= 1 ? 2 : scale >= 0.5 ? 1.5 : 1;
}
function glassIdScale() {
  return Math.max(1, Math.round(4 * wallScale()));
}

// ── helpers ────────────────────────────────────────────────────────────────
function el(tag, cls, text) {
  const node = document.createElement(tag);
  if (cls) node.className = cls;
  if (text !== undefined) node.textContent = text;
  return node;
}

function setText(node, text) {
  if (node.textContent !== text) node.textContent = text;
}

function setClass(node, cls) {
  if (node.className !== cls) node.className = cls;
}

/** Make parent's children match items, in order, reusing nodes by key. */
function syncKeyed(parent, items, keyOf, create, update) {
  const nodes = parent._nodes || (parent._nodes = new Map());
  const wanted = new Set();
  let cursor = parent.firstChild;
  for (const item of items) {
    const key = keyOf(item);
    wanted.add(key);
    let node = nodes.get(key);
    if (!node) {
      node = create(item);
      nodes.set(key, node);
    }
    update(node, item);
    if (node === cursor) cursor = cursor.nextSibling;
    else parent.insertBefore(node, cursor);
  }
  for (const [key, node] of nodes) {
    if (!wanted.has(key)) {
      node.remove();
      nodes.delete(key);
    }
  }
}

async function getJSON(url) {
  const response = await fetch(url, { cache: "no-store" });
  if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
  return response.json();
}

async function postJSON(url, body) {
  const response = await fetch(url, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body || {}),
  });
  if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
  return response.json();
}

function hex4(value) {
  return Number(value).toString(16).toUpperCase().padStart(4, "0");
}

function ageText(seconds) {
  if (seconds === null || seconds === undefined) return "never";
  if (seconds < 60) return `${Math.max(0, Math.round(seconds))} s`;
  if (seconds < 3600) return `${Math.round(seconds / 60)} min`;
  if (seconds < 86400) return `${Math.round(seconds / 3600)} h`;
  return `${Math.round(seconds / 86400)} d`;
}

function plural(count, word) {
  return `${count} ${word}${count === 1 ? "" : "s"}`;
}

function progressFraction(text) {
  const match = /^(\d+)\/(\d+)$/.exec(text || "");
  return match && Number(match[2]) ? Number(match[1]) / Number(match[2]) : null;
}

function toast(text, kind) {
  const node = el("div", `toast ${kind || ""}`, text);
  ui.toasts.append(node);
  setTimeout(() => node.remove(), 5000);
}

// ── theme ──────────────────────────────────────────────────────────────────
// The theme lives on <html data-theme="dark|light">, set before first paint by
// the inline script in index.html. Here we only switch it and remember it.
function currentTheme() {
  return document.documentElement.dataset.theme === "light" ? "light" : "dark";
}

function applyTheme(next, persist) {
  const theme = next === "light" ? "light" : "dark";
  document.documentElement.dataset.theme = theme;
  if (persist) store(THEME_KEY, theme);
  // the button names what it will switch to
  ui.theme.textContent = `Switch to ${theme === "dark" ? "light" : "dark"}`;
}

ui.theme.addEventListener("click", () => {
  applyTheme(currentTheme() === "light" ? "dark" : "light", true);
});

// ── the sidebar: full, or folded to icons for more room ─────────────────────
const SIDE_KEY = "shelfkit-side";
function applySide(rail) {
  document.documentElement.dataset.side = rail ? "rail" : "";
  if (!rail) delete document.documentElement.dataset.side;
  const button = $("side-toggle");
  const text = rail ? "Show the menu's labels" : "Fold the menu to icons";
  button.setAttribute("aria-pressed", String(rail));
  button.setAttribute("aria-label", text);
  button.title = `${text} (Ctrl+B)`;
  // folded, the labels are gone: each link says what it is on hover
  for (const link of document.querySelectorAll("#nav > a, #link-state")) {
    const label = link.querySelector(".nav-label, #link-text");
    if (rail && label) link.title = label.textContent.trim();
    else if (!rail) link.removeAttribute("title");
  }
}
function toggleSide() {
  const rail = document.documentElement.dataset.side !== "rail";
  applySide(rail);
  store(SIDE_KEY, rail ? "rail" : "full");
}
$("side-toggle").addEventListener("click", toggleSide);
document.addEventListener("keydown", (event) => {
  if (event.key.toLowerCase() === "b" && (event.ctrlKey || event.metaKey) && !event.altKey && !event.shiftKey) {
    const t = event.target;
    if (t.closest && t.closest("input, textarea, select, [contenteditable]")) return;
    event.preventDefault();
    toggleSide();
  }
});
applySide(document.documentElement.dataset.side === "rail");

// ── routing ────────────────────────────────────────────────────────────────
function show(name) {
  if (name === "console") { name = "hub"; hubTab = "console"; }   // the console lives on the Hubs screen
  if (name === "hubs") name = "hub";
  if (!ui.screens.some((section) => section.dataset.screen === name)) name = "fleet";
  screen = name;
  for (const section of ui.screens) section.hidden = section.dataset.screen !== name;
  for (const link of ui.nav.querySelectorAll("a")) {
    if (link.dataset.screen === name) link.setAttribute("aria-current", "page");
    else link.removeAttribute("aria-current");
  }
  if (location.hash !== `#${name}`) history.replaceState(null, "", `#${name}`);
  window.scrollTo(0, 0);
  draw();
  if (name === "flash") refreshFlash();
  if (name === "apps" && window.appsShown) window.appsShown();     // apps.js
  if (name === "develop" && window.developShown) window.developShown();   // develop.js
  if (name === "settings" && settingsTab === "ai" && window.aiSettingsShown) window.aiSettingsShown();
  if (name === "settings" && settingsTab === "develop" && window.devConfigShown) window.devConfigShown();
  if (name === "diagnostics" && window.diagShown) window.diagShown();   // diag.js
  if (name === "hub") {
    // lines arrive while the screen is hidden, when a log has no height to scroll
    for (const view of panes.values()) view.log.scrollTop = view.log.scrollHeight;
  }
}

window.addEventListener("hashchange", () => show(location.hash.slice(1) || "fleet"));

// ── deriving the fleet ─────────────────────────────────────────────────────
function tagRows() {
  if (!state) return [];
  const info = state.tag_info || {};
  const jobs = state.queue || [];
  return (state.tags || []).map(([addr, count]) => {
    const hex = hex4(addr);
    const detail = info[String(addr)] || { count, seen: null, push: null };
    const mine = jobs.filter((job) => job.addr === hex);
    const seen = detail.seen;
    // A tag told to check in every 30 minutes or 2 hours is not late after 5: the
    // limits stretch with the interval it acknowledged (one missed check-in = late,
    // two = silent), and never drop below the ones in Settings.
    const pollS = detail.poll_s || detail.poll_default_s || 300;
    const lateAfter = Math.max(prefs.late_after_s, pollS * 1.1 + 30);
    const silentAfter = Math.max(prefs.silent_after_s, pollS * 2.1 + 30);
    // whether the tag itself is checking in, whatever is queued for it
    const quiet = seen === null || seen > lateAfter;
    let status = "silent";
    if (seen !== null && seen <= lateAfter) status = "online";
    else if (seen !== null && seen <= silentAfter) status = "late";
    if (mine.some((job) => job.state === "pending")) status = "waiting";
    if (mine.some((job) => job.state === "running")
        || (state.sending && Number(state.send_to) === Number(addr))) status = "sending";

    const volts = detail.vdd ? detail.vdd.volts : null;
    const low = volts !== null && volts < prefs.low_battery_v;
    const last = mine[mine.length - 1];
    // a command that failed, or a picture that was sent but is not on the glass (the tag says so)
    const notShown = detail.push?.error || null;
    const failed = last && last.state === "failed" ? last : notShown ? { error: notShown } : null;
    let reason = null;
    if (failed) reason = failed.kind ? `${JOB_LABEL[failed.kind] || failed.kind} failed` : "Picture not shown";
    else if (low) reason = "Battery low";

    return {
      addr: Number(addr),
      hex,
      alias: detail.alias || null,
      notes: detail.notes || null,
      row: detail.row ?? null,
      col: detail.col ?? null,
      status,
      quiet,
      alert: !!reason,
      reason,
      failed,
      low,
      battery: volts,
      batteryPct: detail.vdd ? detail.vdd.percent : null,
      batterySettling: !!(detail.vdd && detail.vdd.settling),
      batteryLast: detail.vdd ? detail.vdd.last ?? null : null,
      batteryLoad: detail.vdd ? detail.vdd.load || null : null,
      fw: detail.fw || null,
      seen,
      count: detail.count ?? count,
      push: detail.push || null,
      pollS,                                        // seconds between idle check-ins
      pollSet: detail.poll_s != null,               // false = firmware default, never set
      pollPending: detail.poll_pending_s ?? null,   // a change still waiting for the tag
      railOff: detail.rail_off ?? null,             // power mode it acknowledged (null = never set)
      railPending: detail.rail_pending ?? null,     // a change still waiting for the tag
      railSupported: !!detail.rail_supported,       // its firmware takes the command
      radio: detail.radio ?? null,                  // radio profile it stores (from its poll)
      radioFallback: !!detail.radio_fallback,       // on profile 0 for now: lost the hub
      board: detail.board ?? null,                  // its board id (shelfboard.h)
      boardAssumed: !!detail.board_assumed,         // not reported yet: told from its hub's radio
      panel: detail.panel || PANEL_DEFAULT,         // [width, height] of its screen in pixels
      boardName: detail.board_name || null,         // its fleet name, e.g. Europa
      hub: detail.hub || null,                      // pane of the hub that last heard it
      radioPending: detail.radio_pending ?? null,
      radioSupported: !!detail.radio_supported,
      nfcUrl: detail.nfc_url || null,               // what its NFC chip opens, as read back
      nfcPending: !!detail.nfc_pending,
      silentAfter,
    };
  });
}

function matchesFilter(row, filter) {
  if (filter === "all") return true;
  if (filter === "alert") return row.alert;
  if (filter === "waiting") return row.status === "waiting" || row.status === "sending";
  return row.status === filter;
}

function visibleRows() {
  let rows = tagRows();
  const needle = fleetSearch.trim().toLowerCase();
  if (needle) {
    rows = rows.filter((row) => row.hex.toLowerCase().includes(needle)
      || (row.alias || "").toLowerCase().includes(needle)
      || (row.notes || "").toLowerCase().includes(needle));
  }
  rows = rows.filter((row) => matchesFilter(row, fleetFilter));

  const { key, dir } = fleetSort;
  const missing = (value) => value ?? Infinity;
  rows.sort((a, b) => {
    let result = 0;
    if (key === "alias") result = (a.alias || "￿").localeCompare(b.alias || "￿");
    else if (key === "status") result = STATUS_RANK[a.status] - STATUS_RANK[b.status];
    else if (key === "seen") result = missing(a.seen) - missing(b.seen);
    else if (key === "battery") result = (a.battery ?? -1) - (b.battery ?? -1);
    else if (key === "push") result = missing(a.push?.age) - missing(b.push?.age);
    else if (key === "shelf") {
      result = missing(a.row) - missing(b.row) || missing(a.col) - missing(b.col);
    }
    return (result || a.hex.localeCompare(b.hex)) * dir;
  });
  return rows;
}

function hubPane() {
  return (state?.panes || []).find((pane) => pane.key === state.hub) || state?.panes?.[0] || null;
}

/** The hub a tag's commands go through: the one that last heard it, else the primary one. */
function hubOf(row) {
  return (state?.panes || []).find((pane) => pane.key === row.hub) || hubPane();
}

/** "Juno · cc2531 ch 25 · COM3" for the inspector. */
function hubText(key) {
  const pane = key && (state?.panes || []).find((item) => item.key === key);
  if (!pane) return "Not known yet (at its next check-in)";
  return [paneTitle(pane), pane.radio_text, portText(pane.port)].filter(Boolean).join(" · ")
    + (pane.open ? "" : " · closed");
}

/** A port as people know it: a Windows device path is long, its COM number is not. */
function portText(port) {
  if (!port || !port.startsWith("\\\\?\\")) return port || "";
  const listed = (state?.ports || []).find(([device]) => device.toLowerCase() === port.toLowerCase());
  const com = listed?.[1].match(/\((COM\d+)[^()]*\)$/);
  if (com) return `${com[1]} (USB direct)`;
  const ids = port.match(/vid_([0-9a-f]{4})&pid_([0-9a-f]{4})/i);
  return ids ? `USB ${ids[1]}:${ids[2]}` : port;
}

// ── shared tag parts ───────────────────────────────────────────────────────
function statusWord(row) {
  return STATUS_LABEL[row.status];
}

function heardText(row) {
  return row.seen === null ? "Never heard" : `${ageText(row.seen)} ago`;
}

/** Give a .glass its tag's screen shape; `box` (.slot, .tag-case, ...) gets the size, and the
 * class "wide" for a screen that lies on its side. style.css turns these into pixels. */
function sizeGlass(box, row) {
  const [w, h] = row?.panel || PANEL_DEFAULT;
  box.classList.toggle("wide", w > h);
  if (box.dataset.panel === `${w}x${h}`) return;
  box.dataset.panel = `${w}x${h}`;
  box.style.setProperty("--panel-w", w);
  box.style.setProperty("--panel-h", h);
}

/** Fill a .glass element with the tag's frame, or its ID on blank paper. */
function paintGlass(glass, row, idScale) {
  const thumb = row?.push?.thumb || "";
  // without a frame the ID and the name are what is drawn, so they decide
  const shown = thumb || `${row?.hex}|${row?.push?.name || ""}`;
  if (glass.dataset.shown !== shown || !glass.firstChild) {
    glass.dataset.shown = shown;
    glass.replaceChildren();
    if (thumb) {
      const img = el("img");
      img.draggable = false;           // the tag is dragged, not its picture (see startTagDrag)
      img.src = thumb;
      img.alt = row.push.name || "The frame last pushed to this tag";
      glass.append(img);
    } else if (row) {
      const blank = el("span", "glass-blank");
      blank.append(pixelText(row.hex, idScale));
      blank.append(el("span", null, row.push ? row.push.name : "Nothing pushed yet"));
      glass.append(blank);
    }
  }
  let bar = glass.querySelector(".glass-sending");
  const sending = row?.status === "sending" && state?.progress;
  if (sending) {
    if (!bar) {
      bar = el("span", "glass-sending");
      glass.append(bar);
    }
    setText(bar, `Frame ${state.progress}`);
  } else if (bar) {
    bar.remove();
  }
}

function playRefresh(glass) {
  glass.classList.remove("refreshing");
  void glass.offsetWidth;            // restart the animation
  glass.classList.add("refreshing");
  setTimeout(() => glass.classList.remove("refreshing"), 1400);
}

function togglePicked(hex, on) {
  if (on) picked.add(hex);
  else picked.delete(hex);
  pickAnchor = hex;
  draw();
}

/** The tags in the order the shelf shows them, for a Shift range. */
function wallOrder() {
  return [...ui.fleetWall.querySelectorAll(".slot")].map((node) => node.dataset.hex);
}

/**
 * A click on a tag on the shelf, the way file managers do it: a plain click opens the
 * tag and drops the selection, Ctrl (Cmd) adds or removes one tag, Shift selects the run
 * from the last clicked tag, Ctrl+Shift adds that run to what is already selected.
 */
function clickSlot(event, hex) {
  const toggle = event.ctrlKey || event.metaKey;
  if (!toggle && !event.shiftKey) {
    picked.clear();
    pickAnchor = hex;
    openInspector(hex);
    draw();
    return;
  }
  const order = wallOrder();
  // the tag a plain click opened counts as selected, so click A, Ctrl+click B picks both
  const anchor = order.includes(pickAnchor) ? pickAnchor
    : order.includes(inspected) ? inspected : null;
  if (!picked.size && anchor && anchor !== hex) picked.add(anchor);
  if (event.shiftKey && anchor) {
    const from = order.indexOf(anchor);
    const to = order.indexOf(hex);
    if (!toggle) picked.clear();
    for (const one of order.slice(Math.min(from, to), Math.max(from, to) + 1)) picked.add(one);
  } else if (picked.has(hex)) {
    picked.delete(hex);
    pickAnchor = hex;
  } else {
    picked.add(hex);
    pickAnchor = hex;
  }
  draw();
}

// ── fleet: the shelf wall ──────────────────────────────────────────────────
function createSlot(row) {
  const node = el("article", "slot");
  const stage = el("div", "slot-stage");
  const open = el("button", "tag-open");
  open.type = "button";
  const tagCase = el("span", "tag-case");
  const glass = el("span", "glass");
  tagCase.append(glass);
  open.append(tagCase);
  stage.append(open);

  const caption = el("div", "caption");
  const top = el("div", "caption-top");
  top.append(pixelText(row.hex, captionIdScale()));
  const alias = el("div", "alias");
  const stateLine = el("div", "state-line");
  const mark = el("span");
  const word = el("span");
  stateLine.append(mark, word);
  const battery = el("div", "batt");
  caption.append(top, alias, stateLine, battery);
  node.append(stage, caption);
  node._parts = { open, glass, id: top.querySelector("svg"), alias, mark, word, battery };
  node.dataset.hex = row.hex;
  // The whole slot takes the click, caption included; Ctrl and Shift select (clickSlot).
  node.addEventListener("click", (event) => {
    if (event.target.closest("input, a")) return;
    clickSlot(event, node.dataset.hex);
  });
  // Shift+click would otherwise also select the caption text between the two tags
  node.addEventListener("mousedown", (event) => {
    if (event.shiftKey) event.preventDefault();
  });
  // Drag a tag to another place or shelf. The article is the draggable, not the button
  // inside it, because Firefox does not start a drag on a <button>.
  node.draggable = true;
  node.addEventListener("dragstart", (event) => startTagDrag(event, node));
  node.addEventListener("dragend", endWallDrag);
  open.addEventListener("keydown", (event) => moveTagByKey(event, node.dataset.hex));
  return node;
}

function paintBattery(node, row) {
  const volts = row.battery != null ? row.battery.toFixed(2) : "";
  const signature = `${volts}|${row.batteryPct}`;
  setClass(node, row.low ? "batt low" : "batt");
  if (node.dataset.sig === signature) return;
  node.dataset.sig = signature;
  node.replaceChildren();
  if (row.battery == null) {
    node.append(el("span", null, "No battery reading"));
    node.title = "This tag's firmware doesn't report its voltage";
    return;
  }
  const cell = el("span", "cell");
  const fill = el("i");
  fill.style.width = `${Math.max(0, Math.min(100, row.batteryPct ?? 0))}%`;
  cell.append(fill);
  node.append(cell, el("span", null, `${volts} V`));
  node.title = `${row.batteryPct ?? 0}% of a CR2450`;
}

function updateSlot(node, row) {
  const parts = node._parts;
  setClass(node, [
    "slot",
    row.panel[0] > row.panel[1] ? "wide" : "",
    row.status === "silent" ? "silent" : "",
    picked.has(row.hex) ? "picked" : "",
    inspected === row.hex ? "open" : "",
    (landedUntil.get(row.hex) || 0) > Date.now() ? "landed" : "",
  ].filter(Boolean).join(" "));
  parts.open.setAttribute("aria-pressed", String(picked.has(row.hex)));
  setPixelText(parts.id, row.hex, captionIdScale());
  sizeGlass(node, row);
  paintGlass(parts.glass, row, glassIdScale());

  const thumb = row.push?.thumb || "";
  if (lastThumb.has(row.hex) && lastThumb.get(row.hex) !== thumb && thumb) {
    playRefresh(parts.glass);
  }
  lastThumb.set(row.hex, thumb);

  setClass(parts.alias, row.alias ? "alias" : "alias none");
  setText(parts.alias, row.alias || "No alias");
  // a low battery has its own red line, so the state line keeps saying if the tag checks in
  setClass(parts.mark, `mark ${row.failed ? "s-alert" : `s-${row.status}`}`);
  setClass(parts.word, row.failed ? "reason" : "");
  setText(parts.word, row.failed ? row.reason : `${statusWord(row)}, ${heardText(row).toLowerCase()}`);
  parts.open.setAttribute("aria-label",
    `Tag ${row.hex}${row.alias ? `, ${row.alias}` : ""}. ${statusWord(row)}. Open details. `
    + "Alt and the arrow keys move it on the shelf.");
  paintBattery(parts.battery, row);
}

/** "Shelf 2", or the name the shelf was given. */
function shelfName(key) {
  if (key === "none") return "Not on a shelf";
  return (prefs.shelf_names || {})[key] || `Shelf ${key}`;
}

/** Shelf keys in wall order: numbered shelves ascending, then the unplaced tags. */
function shelfOrder(rows) {
  const keys = new Set(rows.map((row) => (row.row === null ? "none" : String(row.row))));
  const order = [...keys].filter((key) => key !== "none").sort((a, b) => Number(a) - Number(b));
  if (keys.has("none")) order.push("none");
  return order;
}

function bySlot(a, b) {
  return (a.col ?? Infinity) - (b.col ?? Infinity) || a.hex.localeCompare(b.hex);
}

function createShelf(key) {
  const shelf = el("section", "shelf");
  shelf.dataset.key = key;
  const title = el("h2", "shelf-title");
  const grip = el("span", "grip");
  grip.tabIndex = 0;
  grip.setAttribute("role", "button");
  grip.draggable = true;
  grip.addEventListener("dragstart", (event) => startShelfDrag(event, shelf));
  grip.addEventListener("dragend", endWallDrag);
  grip.addEventListener("keydown", (event) => moveShelfByKey(event, shelf.dataset.key));
  const name = el("span", "shelf-name");
  const number = el("span", "shelf-number");
  const rename = el("button", "quiet shelf-rename", "Rename");
  rename.type = "button";
  rename.addEventListener("click", () => renameShelf(shelf));
  name.addEventListener("dblclick", () => renameShelf(shelf));
  title.append(grip, name, number, rename);
  const row = el("div", "shelf-row");
  row.addEventListener("dragover", (event) => overShelfRow(event, shelf));
  row.addEventListener("drop", (event) => dropOnShelfRow(event, shelf));
  shelf.addEventListener("dragover", (event) => overShelf(event, shelf));
  shelf.addEventListener("drop", (event) => dropOnShelf(event, shelf));
  shelf.append(title, row);
  Object.assign(shelf, { _title: title, _row: row, _name: name, _number: number, _grip: grip, _rename: rename });
  return shelf;
}

function updateShelf(shelf, key, lists, order) {
  const named = key !== "none" && (prefs.shelf_names || {})[key];
  // With no shelves set up the heading would only state the obvious.
  shelf._title.hidden = key === "none" && order.length === 1;
  if (!shelf._renaming) setText(shelf._name, shelfName(key));
  setText(shelf._number, named ? `Shelf ${key}` : "");
  shelf._grip.hidden = key === "none";
  shelf._rename.hidden = key === "none";
  shelf._grip.setAttribute("aria-label",
    `Move ${shelfName(key)}. Drag, or press Alt and the up or down arrow.`);
  shelf._grip.title = "Drag to move this shelf (or Alt + up/down)";
  syncKeyed(shelf._row, lists.get(key), (row) => row.hex, createSlot, updateSlot);
}

// ── fleet: tags sliding to their new place ───────────────────────────────────
// When the arrangement changes (a drag here, a move from another browser, shelves
// reordered) every tag glides from where it was to where it is now, and the tag that
// was moved lights up briefly. Measured before and after the DOM update ("FLIP").
let wallLayoutSig = "";
let wallLayoutSize = "";
let landedHex = null;              // the tag the last move here was about
const landedUntil = new Map();     // hex -> time its highlight ends

function wallRects() {
  const rects = new Map();
  for (const slot of ui.fleetWall.querySelectorAll(".slot")) {
    rects.set(slot.dataset.hex, slot.getBoundingClientRect());
  }
  return rects;
}

function animateWall(before) {
  const still = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  for (const slot of ui.fleetWall.querySelectorAll(".slot")) {
    if (still || !slot.animate) break;
    const was = before.get(slot.dataset.hex);
    const now = slot.getBoundingClientRect();
    if (!was || !was.width) {
      slot.animate([{ opacity: 0, transform: "scale(0.92)" }, { opacity: 1, transform: "none" }],
        { duration: 320, easing: "ease-out" });
      continue;
    }
    const dx = was.left - now.left;
    const dy = was.top - now.top;
    if (Math.abs(dx) < 1 && Math.abs(dy) < 1) continue;
    // a longer trip takes a little longer, so a jump between shelves stays readable
    const duration = Math.min(700, 360 + Math.hypot(dx, dy) / 4);
    slot.animate([{ transform: `translate(${dx}px, ${dy}px)` }, { transform: "none" }],
      { duration, easing: "cubic-bezier(0.2, 0.8, 0.2, 1)" });
  }
  const landed = landedHex && ui.fleetWall.querySelector(`.slot[data-hex="${landedHex}"]`);
  if (landed) {
    // updateSlot rewrites the class list on every poll, so it is told about the
    // highlight too (landedUntil) rather than it living on the node alone
    const hex = landedHex;
    landedUntil.set(hex, Date.now() + 1600);
    landed.classList.remove("landed");
    void landed.offsetWidth;          // restart the highlight
    landed.classList.add("landed");
    setTimeout(() => {
      landedUntil.delete(hex);
      ui.fleetWall.querySelector(`.slot[data-hex="${hex}"]`)?.classList.remove("landed");
    }, 1600);
  }
  landedHex = null;
}

function renderWall(rows) {
  const scale = wallScale();
  ui.fleetWall.style.setProperty("--wall-scale", String(scale));
  ui.fleetWall.dataset.size = wallSize;
  ui.fleetWall.classList.toggle("compact", scale <= 0.5);
  ui.fleetWall.classList.toggle("tiny", scale < 0.4);
  // A drag or a rename in progress owns the wall: a poll moving nodes under the
  // pointer would cancel the drag, and a re-render would wipe the name being typed.
  if (wallDrag || renaming) return;
  const lists = new Map();
  for (const row of rows) {
    const key = row.row === null ? "none" : String(row.row);
    if (!lists.has(key)) lists.set(key, []);
    lists.get(key).push(row);
  }
  const order = shelfOrder(rows);
  for (const key of order) if (key !== "none") lists.get(key).sort(bySlot);
  const signature = order.map((key) => `${key}:${lists.get(key).map((row) => row.hex).join(",")}`)
    .join(";");
  // not on the first draw, and not when the tag size changed (everything moves then)
  const animate = wallLayoutSig !== "" && signature !== wallLayoutSig
    && wallLayoutSize === wallSize && !ui.fleetWall.hidden;
  const before = animate ? wallRects() : null;
  wallLayoutSig = signature;
  wallLayoutSize = wallSize;
  syncKeyed(ui.fleetWall, order, (key) => key, createShelf,
    (shelf, key) => updateShelf(shelf, key, lists, order));
  if (animate) animateWall(before);
}

// ── fleet: arranging the shelf wall ──────────────────────────────────────────
// Tags are dragged between and within shelves, shelves are dragged by their grip, and
// both can be moved with Alt and the arrow keys. Every move is saved at once through
// POST /api/tags/layout, which places all affected tags in one request.
let wallDrag = null;               // {kind: "tag", hex} or {kind: "shelf", key}
let renaming = false;
const dropMark = el("div", "drop-mark");
dropMark.setAttribute("aria-hidden", "true");
const dropZones = el("div", "drop-zones");
const zoneNew = el("div", "drop-zone", "Drop here to start a new shelf");
const zoneOff = el("div", "drop-zone", "Drop here to take it off the shelves");
dropZones.append(zoneNew, zoneOff);
for (const [zone, target] of [[zoneNew, "new"], [zoneOff, "none"]]) {
  zone.addEventListener("dragover", (event) => {
    if (wallDrag?.kind !== "tag") return;
    event.preventDefault();
    event.stopPropagation();
    dropMark.remove();
    zone.classList.add("over");
  });
  zone.addEventListener("dragleave", () => zone.classList.remove("over"));
  zone.addEventListener("drop", (event) => {
    event.preventDefault();
    event.stopPropagation();
    const hex = wallDrag?.hex;
    endWallDrag();
    if (hex) moveTag(hex, target, null);
  });
}

// A drop that misses every target must not reach the browser, which would open the
// dragged text or picture as a page.
document.addEventListener("dragover", (event) => {
  if (wallDrag || sectionDrag) event.preventDefault();
});
document.addEventListener("drop", (event) => {
  if (!wallDrag && !sectionDrag) return;
  event.preventDefault();
  endWallDrag();
});

function startTagDrag(event, node) {
  if (event.target.closest("input")) {
    event.preventDefault();
    return;
  }
  wallDrag = { kind: "tag", hex: node.dataset.hex };
  zoneOff.hidden = tagRows().find((row) => row.hex === node.dataset.hex)?.row == null;
  event.dataTransfer.effectAllowed = "move";
  event.dataTransfer.setData("text/plain", node.dataset.hex);
  // the classes go on after the drag image is taken, so the image is the plain tag
  requestAnimationFrame(() => {
    if (!wallDrag) return;
    node.classList.add("dragging");
    ui.fleetWall.classList.add("arranging");
    ui.fleetWall.append(dropZones);
  });
}

function startShelfDrag(event, shelf) {
  event.stopPropagation();
  wallDrag = { kind: "shelf", key: shelf.dataset.key };
  event.dataTransfer.effectAllowed = "move";
  event.dataTransfer.setData("text/plain", shelfName(shelf.dataset.key));
  event.dataTransfer.setDragImage(shelf._title, 12, 12);
  requestAnimationFrame(() => {
    if (!wallDrag) return;
    shelf.classList.add("dragging");
    ui.fleetWall.classList.add("arranging-shelves");
  });
}

function clearDropMarks() {
  dropMark.remove();
  for (const node of ui.fleetWall.querySelectorAll(".drop-before, .drop-after, .over")) {
    node.classList.remove("drop-before", "drop-after", "over");
  }
}

function endWallDrag() {
  if (!wallDrag && !ui.fleetWall.querySelector(".dragging")) return;
  wallDrag = null;
  clearDropMarks();
  dropZones.remove();
  ui.fleetWall.classList.remove("arranging", "arranging-shelves");
  for (const node of ui.fleetWall.querySelectorAll(".dragging")) node.classList.remove("dragging");
  draw();
}

/** The slot the dragged tag would land in front of, or null for the end of the row. */
function slotAfterPointer(row, x, y) {
  for (const slot of row.querySelectorAll(".slot:not(.dragging)")) {
    const box = slot.getBoundingClientRect();
    if (y < box.top) return slot;                                  // a later wrapped line
    if (y <= box.bottom && x < box.left + box.width / 2) return slot;
  }
  return null;
}

function overShelfRow(event, shelf) {
  if (wallDrag?.kind !== "tag") return;
  event.preventDefault();
  event.stopPropagation();
  event.dataTransfer.dropEffect = "move";
  // once there are shelves, the unplaced tags are listed by ID: a drop there only
  // takes the tag off its shelf, so the mark goes to the end
  const unordered = shelf.dataset.key === "none" && shelfKeys().length > 0;
  const before = unordered ? null : slotAfterPointer(shelf._row, event.clientX, event.clientY);
  if (dropMark.parentNode !== shelf._row || dropMark.nextSibling !== before) {
    shelf._row.insertBefore(dropMark, before);
  }
}

function dropOnShelfRow(event, shelf) {
  if (wallDrag?.kind !== "tag") return;
  event.preventDefault();
  event.stopPropagation();
  let before = dropMark.parentNode === shelf._row ? dropMark.nextElementSibling : null;
  if (before?.classList.contains("dragging")) before = before.nextElementSibling;
  const hex = wallDrag.hex;
  endWallDrag();
  moveTag(hex, shelf.dataset.key, before?.dataset.hex || null);
}

function overShelf(event, shelf) {
  if (!wallDrag) return;
  if (wallDrag.kind === "tag") {
    // anywhere on the shelf but its row (the heading, the gap): the end of that shelf
    event.preventDefault();
    if (dropMark.parentNode !== shelf._row || dropMark.nextSibling) shelf._row.append(dropMark);
    return;
  }
  if (shelf.dataset.key === "none" || shelf.dataset.key === wallDrag.key) return;
  event.preventDefault();
  const box = shelf.getBoundingClientRect();
  const after = event.clientY > box.top + box.height / 2;
  if (shelf.classList.contains(after ? "drop-after" : "drop-before")) return;
  clearDropMarks();
  shelf.classList.add(after ? "drop-after" : "drop-before");
}

function dropOnShelf(event, shelf) {
  if (!wallDrag) return;
  event.preventDefault();
  if (wallDrag.kind === "tag") {
    const hex = wallDrag.hex;
    endWallDrag();
    moveTag(hex, shelf.dataset.key, null);
    return;
  }
  const from = wallDrag.key;
  const after = shelf.classList.contains("drop-after");
  endWallDrag();
  if (shelf.dataset.key === "none" || shelf.dataset.key === from) return;
  const keys = shelfKeys().filter((key) => key !== from);
  keys.splice(keys.indexOf(shelf.dataset.key) + (after ? 1 : 0), 0, from);
  reorderShelves(keys);
}

/** The numbered shelves in wall order, from every tag (not only the ones shown). */
function shelfKeys() {
  return shelfOrder(tagRows()).filter((key) => key !== "none");
}

/** Put a tag on shelf `target` ("new", "none" or a number), in front of `beforeHex`. */
async function moveTag(hex, target, beforeHex) {
  const all = tagRows();
  const moving = all.find((row) => row.hex === hex);
  if (!moving) return;
  let changes;
  let where;
  if (target === "none" && !shelfKeys().length) {
    // No shelves yet: the wall is one row of unplaced tags, and they have no place to
    // keep an order in. Reordering them puts the whole row on shelf 1, as shown.
    const row = ui.fleetWall.querySelector('.shelf[data-key="none"] .shelf-row');
    const shown = row ? [...row.querySelectorAll(".slot")].map((slot) => slot.dataset.hex) : [];
    const rest = all.filter((tag) => !shown.includes(tag.hex)).map((tag) => tag.hex).sort();
    const list = [...shown, ...rest].filter((tagHex) => tagHex !== hex);
    let at = beforeHex ? list.indexOf(beforeHex) : -1;
    if (at < 0) at = list.length;
    list.splice(at, 0, hex);
    changes = list.map((tagHex, index) => ({ hex: tagHex, grid_row: 1, grid_col: index + 1 }));
    landedHex = hex;
    if (await saveLayout({ tags: changes })) {
      toast(`Put ${plural(list.length, "tag")} on Shelf 1 in this order. Drag one below to start another shelf.`);
    }
    return;
  }
  if (target === "none") {
    if (moving.row === null) return;
    changes = [{ hex, grid_row: null, grid_col: null }];
    where = "off the shelves";
  } else {
    const keys = shelfKeys().map(Number);
    const shelf = target === "new" ? (keys.length ? Math.max(...keys) + 1 : 1) : Number(target);
    const list = all.filter((row) => row.row === shelf && row.hex !== hex).sort(bySlot);
    let at = beforeHex ? list.findIndex((row) => row.hex === beforeHex) : -1;
    if (at < 0) at = list.length;
    list.splice(at, 0, moving);
    // renumber the whole shelf 1..n, and send only the tags whose place changed
    changes = list.map((row, index) => ({ hex: row.hex, grid_row: shelf, grid_col: index + 1 }))
      .filter((change, index) => list[index].row !== change.grid_row
        || list[index].col !== change.grid_col);
    where = shelfName(String(shelf));
  }
  if (!changes.length) return;
  landedHex = hex;
  if (await saveLayout({ tags: changes })) toast(`Moved ${hex} to ${where}`);
}

/** Give the shelves in `keys` the existing shelf numbers in that order; names move along. */
async function reorderShelves(keys) {
  const numbers = keys.map(Number).sort((a, b) => a - b);
  const renumber = new Map(keys.map((key, index) => [Number(key), numbers[index]]));
  const changes = tagRows()
    .filter((row) => row.row !== null && renumber.get(row.row) !== row.row)
    .map((row) => ({ hex: row.hex, grid_row: renumber.get(row.row), grid_col: row.col }));
  if (!changes.length) return;
  const old = prefs.shelf_names || {};
  const names = {};
  for (const [from, to] of renumber) if (old[String(from)]) names[String(to)] = old[String(from)];
  for (const [key, name] of Object.entries(old)) {
    if (!renumber.has(Number(key)) && !(key in names)) names[key] = name;   // an empty shelf's name
  }
  if (await saveLayout({ tags: changes, shelf_names: names })) toast("Shelves reordered");
}

async function saveLayout(body) {
  try {
    // not postJSON: a refused layout answers 400 with the reason in the body
    const response = await fetch("/api/tags/layout", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
    const result = await response.json();
    if (result.state) render(result.state);
    if (!result.ok) {
      toast(`Couldn't move that: ${result.error || response.statusText}`, "bad");
      return false;
    }
    return true;
  } catch (err) {
    toast(`Couldn't move that: ${err.message}`, "bad");
    return false;
  }
}

/** Alt+arrows on a tag: left/right within its shelf, up/down to the shelf above/below. */
function moveTagByKey(event, hex) {
  if (!event.altKey || !event.key.startsWith("Arrow")) return;
  event.preventDefault();
  const all = tagRows();
  const row = all.find((candidate) => candidate.hex === hex);
  if (!row) return;
  const key = row.row === null ? "none" : String(row.row);
  const refocus = () => requestAnimationFrame(() => {
    ui.fleetWall.querySelector(`.slot[data-hex="${hex}"] .tag-open`)?.focus();
  });
  if (event.key === "ArrowLeft" || event.key === "ArrowRight") {
    if (key === "none" && shelfKeys().length) return;   // unplaced tags have no order
    const list = key === "none"
      ? [...ui.fleetWall.querySelectorAll('.shelf[data-key="none"] .slot')]
        .map((slot) => ({ hex: slot.dataset.hex }))
      : all.filter((candidate) => candidate.row === row.row).sort(bySlot);
    const at = list.findIndex((candidate) => candidate.hex === hex);
    if (event.key === "ArrowLeft" && at > 0) moveTag(hex, key, list[at - 1].hex).then(refocus);
    if (event.key === "ArrowRight" && at < list.length - 1) {
      moveTag(hex, key, list[at + 2]?.hex || null).then(refocus);
    }
    return;
  }
  const keys = shelfKeys();
  const at = key === "none" ? keys.length : keys.indexOf(key);
  if (event.key === "ArrowUp" && at > 0) moveTag(hex, keys[at - 1], null).then(refocus);
  if (event.key === "ArrowDown" && key !== "none") {
    moveTag(hex, at < keys.length - 1 ? keys[at + 1] : "new", null).then(refocus);
  }
}

function moveShelfByKey(event, key) {
  if (!event.altKey || (event.key !== "ArrowUp" && event.key !== "ArrowDown")) return;
  event.preventDefault();
  const keys = shelfKeys();
  const at = keys.indexOf(key);
  const to = event.key === "ArrowUp" ? at - 1 : at + 1;
  if (at < 0 || to < 0 || to >= keys.length) return;
  [keys[at], keys[to]] = [keys[to], keys[at]];
  // the shelf keeps focus: it now carries the number of the place it moved to
  const target = keys[at] === key ? key : String(keys.map(Number).sort((a, b) => a - b)[to]);
  reorderShelves(keys).then(() => requestAnimationFrame(() => {
    ui.fleetWall.querySelector(`.shelf[data-key="${target}"] .grip`)?.focus();
  }));
}

/** Name a shelf in place: Enter saves, Escape cancels, an empty name goes back to "Shelf N". */
function renameShelf(shelf) {
  const key = shelf.dataset.key;
  if (key === "none" || shelf._renaming) return;
  shelf._renaming = renaming = true;
  const input = el("input", "shelf-name-input");
  input.maxLength = 40;
  input.value = (prefs.shelf_names || {})[key] || "";
  input.placeholder = `Shelf ${key}`;
  input.setAttribute("aria-label", `Name for shelf ${key}`);
  shelf._name.replaceChildren(input);
  shelf._rename.hidden = true;
  input.focus();
  input.select();
  let done = false;
  const finish = async (save) => {
    if (done) return;
    done = true;
    shelf._renaming = renaming = false;
    shelf._rename.hidden = false;
    setText(shelf._name, shelfName(key));
    const value = input.value.trim();
    if (save && value !== ((prefs.shelf_names || {})[key] || "")) {
      const names = { ...(prefs.shelf_names || {}) };
      if (value) names[key] = value;
      else delete names[key];
      const result = await postPrefs({ shelf_names: names });
      if (!result.ok) toast(`Couldn't rename the shelf. ${result.error}`, "bad");
    }
    draw();
    shelf._rename.focus();
  };
  input.addEventListener("keydown", (event) => {
    if (event.key === "Enter") finish(true);
    if (event.key === "Escape") finish(false);
  });
  input.addEventListener("blur", () => finish(true));
}

// ── fleet: the table ───────────────────────────────────────────────────────
function createFleetRow(row) {
  const tr = el("tr");
  const pick = el("td", "pick");
  const box = el("input");
  box.type = "checkbox";
  box.setAttribute("aria-label", `Select tag ${row.hex}`);
  box.addEventListener("change", () => togglePicked(row.hex, box.checked));
  pick.append(box);

  const idCell = el("td");
  const link = el("button", "id-link");
  link.type = "button";
  link.append(pixelText(row.hex, 2));
  link.setAttribute("aria-label", `Open tag ${row.hex}`);
  idCell.append(link);

  const alias = el("td");
  const statusCell = el("td");
  const wrap = el("span", "status-cell");
  const mark = el("span");
  const word = el("span");
  wrap.append(mark, word);
  statusCell.append(wrap);
  const heard = el("td", "dim");
  const batteryCell = el("td");
  const battery = el("div", "batt");
  batteryCell.append(battery);
  const content = el("td");
  const thumb = el("div", "thumb");
  content.append(thumb);
  const shelf = el("td", "dim");

  tr.append(pick, idCell, alias, statusCell, heard, batteryCell, content, shelf);
  tr.addEventListener("click", (event) => {
    if (event.target.closest("input")) return;
    openInspector(row.hex);
  });
  tr._parts = { box, alias, mark, word, heard, battery, thumb, shelf };
  return tr;
}

function updateFleetRow(tr, row) {
  const parts = tr._parts;
  setClass(tr, [picked.has(row.hex) ? "picked" : "", inspected === row.hex ? "open" : ""]
    .filter(Boolean).join(" "));
  parts.box.checked = picked.has(row.hex);
  setClass(parts.alias, row.alias ? "" : "dim");
  setText(parts.alias, row.alias || "No alias");
  setClass(parts.mark, `mark ${row.failed ? "s-alert" : `s-${row.status}`}`);
  setClass(parts.word, row.failed ? "reason" : "");
  setText(parts.word, row.failed ? row.reason : statusWord(row));
  setText(parts.heard, heardText(row));
  paintBattery(parts.battery, row);

  const thumbUrl = row.push?.thumb || "";
  const signature = `${thumbUrl}|${row.push?.name || ""}|${row.panel}`;
  if (parts.thumb.dataset.sig !== signature) {
    parts.thumb.dataset.sig = signature;
    parts.thumb.replaceChildren();
    if (thumbUrl) {
      const img = el("img", "thumb-img");
      img.src = thumbUrl;
      img.alt = "";
      parts.thumb.append(img);
    } else {
      parts.thumb.append(el("span", "thumb-img blank"));
    }
    const name = el("span", "thumb-name", row.push ? row.push.name : "Nothing pushed yet");
    if (!row.push) name.classList.add("dim");
    parts.thumb.append(name);
    sizeGlass(parts.thumb, row);
  }
  setText(parts.shelf, row.row === null ? "Not set" : `${row.row}, slot ${row.col ?? "not set"}`);
}

function renderTable(rows) {
  syncKeyed(ui.fleetRows, rows, (row) => row.hex, createFleetRow, updateFleetRow);
  ui.fleetAll.checked = rows.length > 0 && rows.every((row) => picked.has(row.hex));
  for (const th of ui.fleetTable.querySelectorAll("th[data-sort]")) {
    if (th.dataset.sort === fleetSort.key) {
      th.setAttribute("aria-sort", fleetSort.dir > 0 ? "ascending" : "descending");
    } else {
      th.removeAttribute("aria-sort");
    }
  }
}

// ── fleet: the screen ──────────────────────────────────────────────────────
function renderHeadline(all) {
  // one open hub is enough to hear tags; the top bar names the one that is closed
  const hub = (state?.panes || []).find((pane) => isHubPane(pane) && !pane.removed && pane.open)
    || hubPane();
  const closed = hub && !hub.open;
  ui.fleetOpenHub.hidden = !closed;
  ui.fleetOpenHub.textContent = hub?.removed ? "Add hub"
    : hub?.port ? `Open hub port ${portText(hub.port)}` : "Set up the hub port";

  if (hub?.removed) {
    setText(ui.fleetHeadline, "No hub");
    setClass(ui.fleetSubline, "subline");
    setText(ui.fleetSubline, all.length
      ? "These are the tags from the last session. Add a hub so they can check in again."
      : "Add a hub so ShelfKit can hear your tags.");
    return;
  }
  if (closed) {
    setText(ui.fleetHeadline, "The hub port is closed");
    setClass(ui.fleetSubline, "subline");
    setText(ui.fleetSubline, all.length
      ? "These are the tags from the last session. No tag can check in until the port is open."
      : "Open it so the hub can hear your tags.");
    return;
  }
  if (!all.length) {
    setText(ui.fleetHeadline, "No tags heard yet");
    setClass(ui.fleetSubline, "subline");
    setText(ui.fleetSubline, "The hub is listening.");
    return;
  }
  const quiet = all.filter((row) => row.quiet).length;
  const checking = all.length - quiet;
  setText(ui.fleetHeadline, checking === all.length
    ? (all.length === 1 ? "Your tag is checking in" : `All ${all.length} tags are checking in`)
    : `${checking} of ${plural(all.length, "tag")} checking in`);

  const alerts = all.filter((row) => row.alert);
  const low = alerts.filter((row) => row.low).length;
  const failed = alerts.filter((row) => row.failed?.kind).length;
  const unseen = alerts.filter((row) => row.failed && !row.failed.kind).length;
  const notes = [];
  if (unseen) notes.push(`${plural(unseen, "picture")} not shown`);
  if (failed) notes.push(`${plural(failed, "command")} failed`);
  if (low) notes.push(`${plural(low, "battery").replace("batterys", "batteries")} low`);
  const pending = (state.queue || []).filter((job) => job.state === "pending").length;
  if (notes.length) {
    setClass(ui.fleetSubline, "subline bad");
    setText(ui.fleetSubline, `${notes.join(", ")}.`);
  } else {
    setClass(ui.fleetSubline, "subline");
    setText(ui.fleetSubline, pending
      ? `${plural(pending, "command")} waiting for a tag to check in.`
      : "Nothing needs you right now.");
  }
}

function renderFilters(all) {
  const counts = FILTERS.map(([key]) => all.filter((row) => matchesFilter(row, key)).length);
  syncKeyed(ui.fleetFilters, FILTERS, ([key]) => key, ([key, label]) => {
    const button = el("button");
    button.type = "button";
    button.dataset.filter = key;
    button.append(el("span", null, label), el("span", "n"));
    return button;
  }, (button, [key]) => {
    const count = counts[FILTERS.findIndex(([name]) => name === key)];
    setText(button.lastChild, String(count));
    button.classList.toggle("on", fleetFilter === key);
    button.setAttribute("aria-pressed", String(fleetFilter === key));
  });
}

function renderFleet() {
  const all = tagRows();
  const rows = visibleRows();
  // drop selections of tags that have been forgotten or renamed
  for (const hex of [...picked]) {
    if (!all.some((row) => row.hex === hex)) picked.delete(hex);
  }
  renderHeadline(all);
  renderFilters(all);

  ui.fleetEmpty.hidden = all.length > 0;
  ui.fleetNoMatch.hidden = !(all.length > 0 && rows.length === 0);
  ui.fleetWall.hidden = fleetView !== "wall" || rows.length === 0;
  ui.fleetTableWrap.hidden = fleetView !== "table" || rows.length === 0;
  ui.wallSize.hidden = fleetView !== "wall";
  ui.fleetForgetStale.hidden = !all.some(
    (row) => row.seen === null || row.seen > Math.max(prefs.forget_after_s, row.silentAfter));
  setText(ui.fleetForgetStale, `Forget tags silent for ${minutesText(prefs.forget_after_s)}`);
  for (const button of ui.fleetView.querySelectorAll("button")) {
    button.classList.toggle("on", button.dataset.view === fleetView);
  }
  for (const button of ui.wallSize.querySelectorAll("button")) {
    button.classList.toggle("on", button.dataset.size === wallSize);
  }

  if (fleetView === "wall") renderWall(rows);
  else renderTable(rows);

  ui.fleetBulk.hidden = picked.size === 0;
  ui.bulkFlash.disabled = !fillFirmwareSelect(ui.bulkFw, "bulkFw").length;
  setText(ui.fleetSelected, `${plural(picked.size, "tag")} selected`);
}

// ── inspector ──────────────────────────────────────────────────────────────
/** The lowest unused id at or above 0x0100, shown in the new-ID field. */
function nextFreeId() {
  const used = new Set((state?.tags || []).map(([addr]) => Number(addr)));
  let candidate = 0x0100;
  while (used.has(candidate)) candidate += 1;
  return hex4(candidate);
}

function loadForm(row) {
  ui.inspectorAliasInput.value = row?.alias || "";
  ui.inspectorNotes.value = row?.notes || "";
  ui.inspectorRow.value = row?.row ?? "";
  ui.inspectorCol.value = row?.col ?? "";
  setFormDirty(false);
}

function setFormDirty(dirty) {
  formDirty = dirty;
  ui.inspectorSave.disabled = !dirty;
}

function openInspector(hex) {
  const wanted = String(hex).toUpperCase().padStart(4, "0");
  if (inspected !== wanted) {
    inspected = wanted;
    disarm();
    loadForm(tagRows().find((row) => row.hex === wanted));
    vhist.tag = wanted;
    vhist.viewing = null;               // a different tag: back to its live measurement
    vhist.since = null;
    vhist.installs = [];
    vui.msg.textContent = "";
    refreshVoltage();
  }
  ui.inspector.hidden = false;
  document.body.classList.add("inspecting");
  draw();
}

function closeInspector() {
  inspected = null;
  ui.inspector.hidden = true;
  document.body.classList.remove("inspecting");
  disarm();
  draw();
}

// ── inspector: the tag picker in the heading ────────────────────────────────
/** Every tag in shelf-wall order, grouped by shelf: [{key, rows}]. */
function tagsByShelf() {
  const all = tagRows();
  return shelfOrder(all).map((key) => ({
    key,
    rows: all.filter((row) => (row.row === null ? "none" : String(row.row)) === key)
      .sort(key === "none" ? (a, b) => a.hex.localeCompare(b.hex) : bySlot),
  }));
}

/** Fill a tag picker ({pick, prev, next}) and point it at `current`. The inspector's
 *  heading and the Diagnostics screen share it. */
function renderTagPicker(parts, current) {
  const groups = tagsByShelf();
  const flat = groups.flatMap((group) => group.rows);
  const signature = JSON.stringify(groups.map((group) => [shelfName(group.key),
    group.rows.map((row) => `${row.hex}:${row.alias || ""}:${row.status}`)]));
  const pick = parts.pick;
  if (pick.dataset.sig !== signature) {
    pick.dataset.sig = signature;
    pick.replaceChildren();
    const grouped = groups.length > 1;
    for (const group of groups) {
      const parent = grouped ? el("optgroup") : pick;
      if (grouped) {
        parent.label = shelfName(group.key);
        pick.append(parent);
      }
      for (const row of group.rows) {
        const option = el("option", null,
          `${row.hex}${row.alias ? `  ·  ${row.alias}` : ""}${row.status === "silent" ? "  (silent)" : ""}`);
        option.value = row.hex;
        parent.append(option);
      }
    }
  }
  if (pick.value !== current) pick.value = current;
  const at = flat.findIndex((row) => row.hex === current);
  parts.prev.disabled = at <= 0;
  parts.next.disabled = at < 0 || at >= flat.length - 1;
  parts.prev.title = at > 0 ? `Previous: ${flat[at - 1].hex}` : "This is the first tag";
  parts.next.title = at >= 0 && at < flat.length - 1
    ? `Next: ${flat[at + 1].hex}` : "This is the last tag";
}

/** Switch the inspector to another tag, keeping unsaved typing only if asked to. */
function switchInspected(hex) {
  if (!hex || hex === inspected) return;
  if (formDirty && !confirm(`Discard the unsaved changes to ${inspected}?`)) {
    ui.inspectorPick.value = inspected;
    return;
  }
  openInspector(hex);
}

function stepInspected(delta) {
  const flat = tagsByShelf().flatMap((group) => group.rows);
  const at = flat.findIndex((row) => row.hex === inspected);
  const next = flat[at + delta];
  if (at >= 0 && next) switchInspected(next.hex);
}

ui.inspectorPick.addEventListener("change", () => switchInspected(ui.inspectorPick.value));
ui.inspectorPrev.addEventListener("click", () => stepInspected(-1));
ui.inspectorNext.addEventListener("click", () => stepInspected(1));

// ── inspector: the order and folding of its sections ───────────────────────
// The order is a server setting (inspector_order), so every browser shows the same
// layout. Which sections are open is remembered per browser. The battery section keeps
// its own key ("vhist.open"), which predates this.
function inspectorSections() {
  return [...ui.inspectorSections.querySelectorAll(":scope > details[data-section]")];
}

let inspectorOrderApplied = "";
function applyInspectorOrder() {
  const wanted = Array.isArray(prefs.inspector_order) ? prefs.inspector_order : [];
  const signature = wanted.join(",");
  if (signature === inspectorOrderApplied) return;
  inspectorOrderApplied = signature;
  const sections = inspectorSections();
  const rank = (node) => {
    const at = wanted.indexOf(node.dataset.section);
    // sections the saved order does not name keep their place after the named ones
    return at < 0 ? wanted.length + sections.indexOf(node) : at;
  };
  const sorted = [...sections].sort((a, b) => rank(a) - rank(b));
  if (sorted.every((node, index) => node === sections[index])) return;
  const focused = document.activeElement;
  ui.inspectorSections.append(...sorted);
  if (focused && ui.inspectorSections.contains(focused)) focused.focus();
}

async function saveInspectorOrder(sections) {
  const order = sections.map((node) => node.dataset.section);
  inspectorOrderApplied = order.join(",");
  const focused = document.activeElement;
  ui.inspectorSections.append(...sections);     // show it at once; the server confirms
  if (focused && ui.inspectorSections.contains(focused)) focused.focus();
  const result = await postPrefs({ inspector_order: order });
  if (!result.ok) {
    toast(`Couldn't save the section order. ${result.error}`, "bad");
    inspectorOrderApplied = "";
    applyInspectorOrder();
  }
}

let sectionDrag = null;
for (const section of inspectorSections()) {
  const name = section.dataset.section;
  const summary = section.querySelector(":scope > summary");
  const grip = el("span", "grip");
  grip.draggable = true;
  grip.title = "Drag to move this section (or Alt + up/down on its heading)";
  grip.setAttribute("aria-hidden", "true");
  // a click on the grip must not fold the section
  grip.addEventListener("click", (event) => event.preventDefault());
  grip.addEventListener("dragstart", (event) => {
    sectionDrag = section;
    event.dataTransfer.effectAllowed = "move";
    event.dataTransfer.setData("text/plain", name);
    event.dataTransfer.setDragImage(summary, 12, 12);
    requestAnimationFrame(() => section.classList.add("dragging"));
  });
  grip.addEventListener("dragend", () => {
    sectionDrag = null;
    for (const node of inspectorSections()) {
      node.classList.remove("dragging", "drop-before", "drop-after");
    }
  });
  summary.prepend(grip);
  summary.addEventListener("keydown", (event) => {
    if (!event.altKey || (event.key !== "ArrowUp" && event.key !== "ArrowDown")) return;
    event.preventDefault();
    const sections = inspectorSections();
    const at = sections.indexOf(section);
    const to = event.key === "ArrowUp" ? at - 1 : at + 1;
    if (to < 0 || to >= sections.length) return;
    [sections[at], sections[to]] = [sections[to], sections[at]];
    saveInspectorOrder(sections);
  });
  section.addEventListener("dragover", (event) => {
    if (!sectionDrag || sectionDrag === section) return;
    event.preventDefault();
    const box = section.getBoundingClientRect();
    const after = event.clientY > box.top + box.height / 2;
    section.classList.toggle("drop-after", after);
    section.classList.toggle("drop-before", !after);
  });
  section.addEventListener("dragleave", (event) => {
    if (section.contains(event.relatedTarget)) return;
    section.classList.remove("drop-before", "drop-after");
  });
  section.addEventListener("drop", (event) => {
    if (!sectionDrag || sectionDrag === section) return;
    event.preventDefault();
    const after = section.classList.contains("drop-after");
    const moving = sectionDrag;
    const sections = inspectorSections().filter((node) => node !== moving);
    sections.splice(sections.indexOf(section) + (after ? 1 : 0), 0, moving);
    saveInspectorOrder(sections);
  });
  if (name !== "battery") {
    const key = `inspector.open.${name}`;
    section.open = stored(key, section.open ? "1" : "0") === "1";
    section.addEventListener("toggle", () => store(key, section.open ? "1" : "0"));
  }
}

function renderInspector() {
  if (!inspected) return;
  const row = tagRows().find((candidate) => candidate.hex === inspected);
  if (!row) {                        // forgotten, or moved to a new id
    closeInspector();
    return;
  }

  if (!ui.inspectorId.firstChild) ui.inspectorId.append(pixelText(row.hex, 4));
  setPixelText(ui.inspectorId.firstChild, row.hex, 4);
  setClass(ui.inspectorAlias, row.alias ? "inspector-alias" : "inspector-alias none");
  setText(ui.inspectorAlias, row.alias || "No alias");
  renderTagPicker({ pick: ui.inspectorPick, prev: ui.inspectorPrev, next: ui.inspectorNext },
    inspected);
  applyInspectorOrder();
  // a drag on the wall (or another browser) moved or renamed the tag: show that,
  // unless there is typing here that has not been saved
  const saved = [row.alias, row.notes, row.row, row.col].join("|");
  if (ui.inspectorForm.dataset.saved !== saved && !formDirty) loadForm(row);
  ui.inspectorForm.dataset.saved = saved;
  sizeGlass(ui.inspectorGlass.closest(".inspector-top"), row);
  paintGlass(ui.inspectorGlass, row, 4);

  const newest = (state?.firmware || []).find(
    (file) => file.ok && file.build && isTagFirmware(file));
  const reported = row.fw ? `${row.fw.version}-${row.fw.build}` : null;
  const outdated = reported && newest && newest.build !== reported;
  const facts = [
    ["Status", statusWord(row)],
    ["Heard", heardText(row)],
    ["Check-ins", String(row.count)],
    ["Battery", row.battery != null
      ? `${row.battery.toFixed(2)} V, ${row.batteryPct ?? 0}%`
        + (row.batterySettling ? " (settling after a reset or a transfer)" : "")
        + (row.batteryLast != null && Math.abs(row.batteryLast - row.battery) >= 0.01
          ? `, last reading ${row.batteryLast.toFixed(2)} V` : "")
      : "No reading", row.low],
    ["Under load", row.batteryLoad
      ? [row.batteryLoad.sag_v != null
          ? `${Math.round(row.batteryLoad.sag_v * 1000)} mV drop with the radio on (~${row.batteryLoad.r_ohm} Ω)`
          : null,
        row.batteryLoad.epd_sag_v != null
          ? `${Math.round(row.batteryLoad.epd_sag_v * 1000)} mV during the last refresh` : null,
        row.batteryLoad.temp_c != null ? `${row.batteryLoad.temp_c} °C` : null,
        `${ageText(row.batteryLoad.age)} ago`].filter(Boolean).join(", ")
      : "Not reported (tag firmware 1.1.0-63, hourly)"],
    ["Board", row.board != null
      ? `${row.boardName} (0x${row.board.toString(16).padStart(2, "0")})`
        + (row.boardAssumed ? ", from its hub's radio (the tag has not reported it)" : "")
      : "Not known yet (taken as Europa)"],
    ["Screen", `${row.panel[0]} × ${row.panel[1]}`],
    ["Last heard by", hubText(row.hub)],
    ["Firmware", row.fw
      ? `${row.fw.version}-${row.fw.build}${outdated ? `, Release/ has ${newest.build}` : newest ? ", up to date" : ""}`
      : "Not reported (tap the tag with a phone)", outdated],
    ["Power", row.fw ? `avg ${row.fw.avg_ua} \u00b5A, about ${row.fw.life_days} days on a CR2450` : "Not reported"],
    ["Reported", row.fw ? `${ageText(row.fw.age)} ago` : "Never"],
    ["Last push", row.push ? `${ageText(row.push.age)} ago` : "None"],
    ["Image", row.push ? row.push.name : "None"],
    ["On the screen", !row.push ? "Nothing sent" : row.push.error ? row.push.error
      : row.push.shown ? "Yes, confirmed by the tag" : "Not confirmed yet (in the tag's next full report)",
    !!row.push?.error],
    ["NFC link", row.nfcPending ? "Queued for its next check-in"
      : row.nfcUrl || "Not written from here"],
  ];
  const signature = JSON.stringify(facts);
  if (signatures.facts !== signature) {
    signatures.facts = signature;
    ui.inspectorFacts.replaceChildren();
    for (const [key, value, bad] of facts) {
      ui.inspectorFacts.append(el("dt", null, key), el("dd", bad ? "bad" : null, value));
    }
  }
  // The interval picker shows what is queued if a change is waiting, else what the
  // tag acknowledged. Left alone while it is open, so a poll does not snap it back.
  if (document.activeElement !== ui.inspectorInterval) {
    ui.inspectorInterval.value = String(row.pollPending ?? row.pollS);
  }
  const intervalNote = row.pollPending != null
    ? "Queued. The tag picks it up at its next check-in."
    : row.pollSet ? "" : "Firmware default, not set from here yet.";
  ui.inspectorIntervalNote.hidden = !intervalNote;
  setText(ui.inspectorIntervalNote, intervalNote);
  // The power mode, the same way: queued value first, else the acknowledged one. A tag that
  // was never set runs on its firmware default, which is NFC tap.
  if (document.activeElement !== ui.inspectorRail) {
    const off = row.railPending ?? row.railOff;
    ui.inspectorRail.value = off ? "off" : "hold";
  }
  ui.inspectorRail.disabled = !row.railSupported && row.railPending == null;
  const railNote = row.railPending != null
    ? "Queued. The tag restarts into it at its next check-in."
    : !row.railSupported ? "Needs tag firmware 1.1.0-62 or later (reported after a reset or a tap)."
    : row.railOff == null ? "Firmware default, not set from here yet."
    : row.railOff ? "No NFC tap wake: changes reach the tag only at its check-ins." : "";
  ui.inspectorRailNote.hidden = !railNote;
  setText(ui.inspectorRailNote, railNote);
  if (document.activeElement !== ui.inspectorRadio) {
    ui.inspectorRadio.value = String(row.radioPending ?? row.radio ?? 0);
  }
  ui.inspectorRadio.disabled = !row.radioSupported && row.radioPending == null;
  const ownHub = hubOf(row);
  const hubRadio = ownHub?.airtime?.radio ?? 0;
  const radioNote = row.radioPending != null
    ? "Queued. The tag restarts into it at its next check-in."
    : !row.radioSupported ? "Needs tag firmware 1.1.0-63 or later."
    : row.radioFallback ? "Lost the hub on its own profile: on profile 0 for now."
    : (row.radio ?? 0) !== hubRadio ? `The hub is on profile ${hubRadio}: move it too.` : "";
  ui.inspectorRadioNote.hidden = !radioNote;
  setText(ui.inspectorRadioNote, radioNote);
  const mc = state?.multicast;
  setText(ui.inspectorMcStatus, mc
    ? `Multicast ${mc.name}: ${mc.state}`
      + (mc.state === "joining" ? `, broadcast in ${mc.start_in_s} s` : "")
      + " · " + Object.entries(mc.targets).map(([t, s]) => `${t} ${s}`).join(", ")
    : "");

  const alertText = row.failed
    ? `${row.reason}: ${row.failed.error || "see Logs for what happened."}`
    : row.low ? `The battery is at ${row.battery.toFixed(2)} V. Replace the CR2450 soon.` : "";
  ui.inspectorAlert.hidden = !alertText;
  setText(ui.inspectorAlert, alertText);

  // Unsaved typing wins over the poll. Otherwise show what the server holds.
  if (!formDirty) {
    const active = document.activeElement;
    for (const [input, value] of [
      [ui.inspectorAliasInput, row.alias || ""],
      [ui.inspectorNotes, row.notes || ""],
      [ui.inspectorRow, row.row ?? ""],
      [ui.inspectorCol, row.col ?? ""],
    ]) {
      if (input !== active && input.value !== String(value)) input.value = value;
    }
  }
  ui.inspectorNewId.placeholder = nextFreeId();

  const firmwares = fillFirmwareSelect(ui.inspectorFw, "inspectorFw");
  ui.inspectorFlash.disabled = !firmwares.length;
  setText(ui.inspectorFwStatus, state?.sending && state.progress && row.status === "sending"
    ? `Frame ${state.progress}`
    : "");

  const dump = state?.dump || {};
  const mine = dump.id === inspected;
  const hubBlind = ownHub?.caps?.dump === false;         // an older hub firmware
  ui.inspectorRead.disabled = !!dump.active || hubBlind;
  setText(ui.inspectorReadStatus, mine && dump.active
    ? `Read ${dump.have || 0} of ${dump.length} bytes`
    : "");
  const lines = [];
  if (hubBlind) {
    lines.push(["bad", "This hub's firmware drops read-back data. Flash shelfkit-galileo-latest.hex, then reload."]);
  }
  if (mine && Array.isArray(dump.summary)) lines.push(...dump.summary.map((line) => [null, line]));
  if (mine && dump.error) lines.push(["bad", dump.error]);
  const dumpSig = JSON.stringify(lines);
  if (signatures.dumpLines !== dumpSig) {
    signatures.dumpLines = dumpSig;
    ui.inspectorReadInfo.replaceChildren(...lines.map(([cls, text]) => el("div", cls, text)));
  }
  const ready = mine && (dump.bin || dump.txt);
  ui.inspectorReadFiles.hidden = !ready;
  if (ready) {
    ui.inspectorReadBin.href = "/api/dump.bin";
    ui.inspectorReadTxt.href = "/api/dump.txt";
    ui.inspectorReadBin.download = dump.bin || "flash.bin";
    ui.inspectorReadTxt.download = dump.txt || "flash.txt";
  }
}

async function saveInspector(event) {
  event.preventDefault();
  if (!inspected) return;
  const hex = inspected;
  try {
    const result = await postJSON(`/api/tags/${hex}`, {
      alias: ui.inspectorAliasInput.value,
      notes: ui.inspectorNotes.value,
      grid_row: ui.inspectorRow.value,
      grid_col: ui.inspectorCol.value,
    });
    setFormDirty(false);
    render(result.state);
    toast(`Saved ${hex}`);
  } catch (err) {
    toast(`Couldn't save ${hex}: ${err.message}`, "bad");
  }
}

/** Queue a command for one tag and report it in the page's words. */
// Only application images belong on a tag: a full bundle carries the bootloader,
// and the hub and bootloader files are not tag applications at all.
// A tag image: by its board id (below 0xA0 = a moon, shelfboard.h), else by its name.
function isTagFirmware(file) {
  if (file.board != null) return file.board < 0xa0;
  return !/hub|galileo|bootloader/i.test(file.name);
}

function tagFirmwares() {
  return (state?.firmware || []).filter((file) => file.ok && isTagFirmware(file));
}

// Fill a firmware <select> (inspector, bulk bar), keeping the choice across refreshes.
function fillFirmwareSelect(select, key) {
  const firmwares = tagFirmwares();
  const wanted = firmwares.map((file) => file.path).join(",");
  if (signatures[key] !== wanted) {
    signatures[key] = wanted;
    const keep = select.value;
    select.replaceChildren();
    if (!firmwares.length) {
      const option = el("option", null, "No firmware in Release/");
      option.value = "";
      select.append(option);
    }
    for (const file of firmwares) {
      const stamp = (file.build ? `, ${file.build}` : "")
        + (file.board_name ? `, ${file.board_name}` : ", no board id");
      const option = el("option", null, `${file.name} (${Math.round(file.size / 1024)} kB${stamp})`);
      option.value = file.path;
      select.append(option);
    }
    if (keep && [...select.options].some((option) => option.value === keep)) {
      select.value = keep;
    }
  }
  return firmwares;
}

async function queueCommand(hex, path, body, doneText, button) {
  if (button) button.disabled = true;
  try {
    const payload = await postJSON(`/api/tags/${hex}/${path}`, body || {});
    render(payload.state);
    const result = payload.result || {};
    if (result.ok) {
      toast(doneText);
      return true;
    }
    toast(result.error || `${hex} didn't accept that command`, "bad");
  } catch (err) {
    toast(`Couldn't queue that for ${hex}: ${err.message}`, "bad");
  } finally {
    if (button) button.disabled = false;
  }
  return false;
}

// A delete can't be undone, so the button arms itself first: press once and it
// asks, press again within a few seconds and it goes.
let armed = null;
let armedTimer = null;

function arm(button, question, action) {
  if (armed === button) {
    disarm();
    action();
    return;
  }
  disarm();
  armed = button;
  button.dataset.label = button.textContent;
  button.textContent = question;
  button.classList.add("armed");
  armedTimer = setTimeout(disarm, 4000);
}

function disarm() {
  if (armedTimer) clearTimeout(armedTimer);
  armedTimer = null;
  if (armed) {
    armed.textContent = armed.dataset.label;
    armed.classList.remove("armed");
    armed = null;
  }
}

async function forget(path, body) {
  try {
    const payload = await postJSON(path, body);
    render(payload.state);
    const count = payload.result?.forgot || 0;
    toast(count ? `Forgot ${plural(count, "tag")}` : "No tags matched, so nothing was forgotten");
    return count;
  } catch (err) {
    toast(`Couldn't forget: ${err.message}`, "bad");
    return 0;
  }
}

// ── segmented radio groups (Flash, Settings) ─────────────────────────────
function buildRadios(host, name, values, text, onChange) {
  if (host.dataset.built === values.join(",")) return;
  host.dataset.built = values.join(",");
  host.replaceChildren();
  for (const value of values) {
    const label = el("label");
    const input = el("input");
    input.type = "radio";
    input.name = name;
    input.value = value;
    input.addEventListener("change", onChange);
    label.append(input, el("span", null, text[value]?.[0] || value));
    host.append(label);
  }
}

function radioValue(host) {
  return host.querySelector("input:checked")?.value;
}

function setRadio(host, value) {
  const input = [...host.querySelectorAll("input")].find((item) => item.value === value);
  if (input && !input.checked) input.checked = true;
}

// ── queue ──────────────────────────────────────────────────────────────────
function createJobRow(job) {
  const tr = el("tr");
  const stateCell = el("td");
  const wrap = el("span", "status-cell");
  const mark = el("span");
  const word = el("span", "state-word");
  wrap.append(mark, word);
  stateCell.append(wrap);
  const idCell = el("td");
  const link = el("button", "id-link");
  link.type = "button";
  link.append(pixelText(job.addr, 2));
  link.setAttribute("aria-label", `Open tag ${job.addr}`);
  link.addEventListener("click", () => openInspector(job.addr));
  idCell.append(link);
  const command = el("td");
  const detail = el("td", "detail");
  const age = el("td", "dim");
  const actions = el("td", "job-actions");
  const cancel = el("button", null, "Cancel");
  cancel.type = "button";
  cancel.addEventListener("click", () => cancelJob(tr._job, cancel));
  actions.append(cancel);
  tr.append(stateCell, idCell, command, detail, age, actions);
  tr._parts = { mark, word, command, detail, age, cancel };
  return tr;
}

async function cancelJob(job, button) {
  if (!job) return;
  button.disabled = true;
  try {
    const payload = await postJSON("/api/queue/cancel", { id: job.id });
    render(payload.state);
    const result = payload.result || {};
    const name = `${JOB_LABEL[job.kind] || job.kind} for ${job.addr}`;
    if (!result.ok) toast(`Couldn't cancel ${name}: ${result.error}`, "bad");
    else toast(result.stopping ? `Stopping ${name}` : `Cancelled ${name}`);
  } catch (err) {
    toast(`Couldn't cancel: ${err.message}`, "bad");
  } finally {
    button.disabled = false;
  }
}

function updateJobRow(tr, job) {
  const parts = tr._parts;
  tr._job = job;
  const live = job.state === "pending" || job.state === "running";
  parts.cancel.hidden = !live;
  parts.cancel.title = job.state === "running" ? "Stop this command" : "Take this command off the queue";
  const finished = job.state === "done" || job.state === "cancelled";
  setClass(tr, job.state === "failed" ? "failed" : finished ? "finished" : "");
  setClass(parts.mark, `mark ${JOB_MARK[job.state] || "s-silent"}`);
  setText(parts.word, JOB_STATE[job.state] || job.state);
  const kind = JOB_LABEL[job.kind] || job.kind;
  const named = job.kind === "image" || job.kind === "firmware";
  setText(parts.command, named ? `${kind}: ${job.label}` : kind);
  setText(parts.age, `${ageText(job.age)} ago`);

  const fraction = job.state === "running" ? progressFraction(state?.progress) : null;
  const signature = fraction === null ? `t${job.error || ""}` : `p${state.progress}`;
  if (parts.detail.dataset.sig !== signature) {
    parts.detail.dataset.sig = signature;
    parts.detail.replaceChildren();
    if (fraction !== null) {
      const bar = el("div", "progress");
      const track = el("div", "progress-track");
      const fill = el("i");
      fill.style.width = `${Math.round(fraction * 100)}%`;
      track.append(fill);
      bar.append(track, el("span", null, state.progress));
      parts.detail.append(bar);
    } else {
      parts.detail.textContent = job.error || "";
    }
  }
}

function renderQueue() {
  const jobs = state?.queue || [];
  const rank = { running: 0, pending: 1, failed: 2, done: 3, cancelled: 3 };
  // live work on top; finished work below it, newest first
  const ordered = [...jobs].sort((a, b) => {
    const diff = (rank[a.state] ?? 3) - (rank[b.state] ?? 3);
    if (diff) return diff;
    return rank[a.state] <= 1 ? a.id - b.id : b.id - a.id;
  });
  ui.queueWrap.hidden = jobs.length === 0;
  ui.queueEmpty.hidden = jobs.length > 0;
  ui.queueCancel.disabled = !state?.sending && !jobs.some((job) => job.state === "pending");
  syncKeyed(ui.queueRows, ordered, (job) => job.id, createJobRow, updateJobRow);
}

// ── logs ───────────────────────────────────────────────────────────────────
function eventTime(at) {
  const date = new Date(at * 1000);
  const time = date.toTimeString().slice(0, 8);
  return date.toDateString() === new Date().toDateString()
    ? time
    : `${date.toLocaleDateString(undefined, { month: "short", day: "numeric" })} ${time}`;
}

function syncSelect(select, firstLabel, values, labelOf) {
  const signature = values.join(",");
  if (select.dataset.sig === signature) return;
  select.dataset.sig = signature;
  const keep = select.value;
  const first = el("option", null, firstLabel);
  first.value = "";
  select.replaceChildren(first);
  for (const value of values) {
    const option = el("option", null, labelOf ? labelOf(value) : value);
    option.value = value;
    select.append(option);
  }
  if (values.includes(keep)) select.value = keep;
}

function renderLogs() {
  const info = tagRows();
  syncSelect(ui.logsTag, "All tags", info.map((row) => row.hex),
    (hex) => {
      const alias = info.find((row) => row.hex === hex)?.alias;
      return alias ? `${hex} (${alias})` : hex;
    });
  syncSelect(ui.logsEvent, "All events", [...new Set(events.map((row) => row.event))].sort());

  const tagFilter = ui.logsTag.value;
  const eventFilter = ui.logsEvent.value;
  // Every poll is a sync event, so they would bury everything else. Picking "sync"
  // in the menu shows them too.
  const hideSync = !ui.logsSync.checked && eventFilter !== "sync";
  const aliases = info.map((row) => row.alias).join("|");
  const signature = JSON.stringify(
    [events.length, events.at(-1), tagFilter, eventFilter, hideSync, aliases]);
  if (signatures.logs === signature) return;
  signatures.logs = signature;

  const rows = events.filter(
    (row) => (!tagFilter || row.hex === tagFilter)
      && (!eventFilter || row.event === eventFilter)
      && !(hideSync && row.event === "sync"),
  );
  ui.logsWrap.hidden = rows.length === 0;
  ui.logsEmpty.hidden = rows.length > 0;
  ui.logsRows.replaceChildren();
  for (const row of [...rows].reverse().slice(0, 500)) {
    const tr = el("tr", /fail|error/.test(row.event) ? "bad-event" : null);
    const idCell = el("td");
    if (row.hex) {
      const link = el("button", "id-link");
      link.type = "button";
      link.append(pixelText(row.hex, 1.5));
      link.setAttribute("aria-label", `Open tag ${row.hex}`);
      link.addEventListener("click", () => openInspector(row.hex));
      idCell.append(link);
    }
    tr.append(
      el("td", "dim", eventTime(row.at)),
      idCell,
      el("td", "dim", info.find((tag) => tag.hex === row.hex)?.alias || ""),
      el("td", "event", row.event),
      el("td", "detail", row.detail),
      el("td", "dim", row.count > 1 ? `×${row.count}` : ""),
    );
    ui.logsRows.append(tr);
  }
}

/** One durable event row: [id, unix time, hex id, kind, detail].
 *
 *  Ids come from the database and only ever grow, so an id we have already shown
 *  is a duplicate (a retried poll, say) and is dropped. Consecutive identical
 *  rows collapse into xN, which is how the firmware collapses its own log.
 */
function addEvent(id, at, hexId, kind, detail) {
  if (id <= newestEventId) return;
  newestEventId = id;
  const hex = hexId || "";
  if (window.diagEvent) window.diagEvent(id, at, hex, kind, detail);   // diag.js: its own log
  const previous = events[events.length - 1];
  if (previous && (detail || "") === previous.detail && previous.hex === hex && previous.event === kind) {
    previous.count += 1;
    previous.at = at;
    previous.id = id;
    return;
  }
  events.push({ id, at, hex, event: kind, detail: detail || "", count: 1 });
  if (events.length > 2000) events.shift();
}

// ── hub: serial panes ──────────────────────────────────────────────────────
function buildPane(pane) {
  const root = el("section", "pane");
  root.innerHTML = `
    <div class="pane-head">
      <h2 class="pane-name"></h2>
      <span class="pane-status"><span class="mark"></span><span class="pane-status-text"></span></span>
    </div>
    <div class="pane-controls">
      <input class="port" type="text" list="port-options" spellcheck="false" autocomplete="off"
             placeholder="COM4" aria-label="${pane.name} port">
      <input class="baud" type="number" min="300" step="1" aria-label="${pane.name} baud rate">
      <button class="toggle-open primary" type="button">Open</button>
      <button class="toggle-dtr" type="button" title="DTR drives the BOOT pin and holds where you put it">DTR</button>
      <button class="reset" type="button" title="Pulses the reset line (RTS) for 100 ms">Reset</button>
      <button class="clear quiet" type="button">Clear log</button>
    </div>
    <div class="log" tabindex="0" role="log" aria-label="${pane.name} serial log"></div>
    <form class="pane-send">
      <input class="send-text" type="text" spellcheck="false" autocomplete="off"
             placeholder="Send to the port, e.g. P" aria-label="${pane.name} text to send">
      <label class="send-hex"><input class="send-hex-box" type="checkbox"> Hex</label>
      <select class="send-eol" aria-label="Line ending">
        <option value="lf">LF</option><option value="crlf">CR+LF</option>
        <option value="cr">CR</option><option value="none">none</option>
      </select>
      <button class="send-btn" type="submit">Send</button>
    </form>`;

  const view = {
    root,
    name: root.querySelector(".pane-name"),
    status: root.querySelector(".pane-status"),
    statusMark: root.querySelector(".pane-status .mark"),
    statusText: root.querySelector(".pane-status-text"),
    port: root.querySelector(".port"),
    baud: root.querySelector(".baud"),
    openBtn: root.querySelector(".toggle-open"),
    dtrBtn: root.querySelector(".toggle-dtr"),
    resetBtn: root.querySelector(".reset"),
    clearBtn: root.querySelector(".clear"),
    log: root.querySelector(".log"),
    sendForm: root.querySelector(".pane-send"),
    sendText: root.querySelector(".send-text"),
    sendHex: root.querySelector(".send-hex-box"),
    sendEol: root.querySelector(".send-eol"),
    sendBtn: root.querySelector(".send-btn"),
  };

  // Debug: send what was typed (text or hex bytes) over this pane's port. Up/Down recall history.
  const sent = [];
  let recall = 0;
  view.sendForm.addEventListener("submit", async (event) => {
    event.preventDefault();
    const text = view.sendText.value;
    if (!text && view.sendEol.value === "none") return;
    try {
      render(await postJSON(`/api/pane/${pane.key}/send`, {
        text, hex: view.sendHex.checked, eol: view.sendEol.value,
      }));
      if (text && sent[sent.length - 1] !== text) sent.push(text);
      recall = sent.length;
      view.sendText.value = "";
    } catch (err) {
      toast(`Not sent: ${err.message}`, "bad");
    }
  });
  view.sendText.addEventListener("keydown", (event) => {
    if (event.key !== "ArrowUp" && event.key !== "ArrowDown") return;
    event.preventDefault();
    recall = Math.max(0, Math.min(sent.length, recall + (event.key === "ArrowUp" ? -1 : 1)));
    view.sendText.value = sent[recall] || "";
  });

  view.openBtn.addEventListener("click", () => {
    const verb = view.openBtn.textContent === "Close" ? "close" : "open";
    command(pane.key, verb, { port: view.port.value.trim(), baud: view.baud.value });
  });
  view.dtrBtn.addEventListener("click", () => command(pane.key, "toggle", { line: "dtr" }));
  view.resetBtn.addEventListener("click", () => command(pane.key, "reset"));
  view.clearBtn.addEventListener("click", () => {
    clearLog(pane.key);
    command(pane.key, "clear");
  });
  for (const field of [view.port, view.baud]) {
    field.addEventListener("keydown", (event) => {
      if (event.key === "Enter") view.openBtn.click();
    });
  }

  panes.set(pane.key, view);
  ui.panes.append(root);
  for (const row of logs.get(pane.key) || []) appendRow(view, row.stamp, row.text);
  return view;
}

async function command(key, action, body) {
  try {
    render(await postJSON(`/api/pane/${key}/${action}`, body));
  } catch (err) {
    toast(`That didn't reach the port: ${err.message}`, "bad");
  }
}

function appendRow(view, stamp, text) {
  // Read the scroll position BEFORE appending: afterwards the content is taller
  // and the check would always say "not at the bottom", killing auto-scroll.
  const stick = view.log.scrollHeight - view.log.scrollTop - view.log.clientHeight < 40;
  const row = el("div", "ln");
  if (text.startsWith("#")) row.classList.add("note");
  else if (/FAILED|error|rejected|gave up|cancelled/i.test(text)) row.classList.add("bad");
  row.append(el("span", "t", stamp), el("span", "m", text));
  view.log.append(row);
  let excess = view.log.childElementCount - MAX_DOM_LINES;
  while (excess-- > 0) view.log.firstChild.remove();
  if (stick) view.log.scrollTop = view.log.scrollHeight;
}

function rememberLine(key, stamp, text) {
  if (!logs.has(key)) logs.set(key, []);
  const list = logs.get(key);
  list.push({ stamp, text });
  if (list.length > MAX_DOM_LINES) list.splice(0, list.length - MAX_DOM_LINES);
}

function clearLog(key) {
  logs.set(key, []);
  lastSeq.set(key, 0);
  const view = panes.get(key);
  if (view) view.log.replaceChildren();
}

/** Add a batch of lines to a pane.
 *
 *  Sequence numbers are monotonic per pane, so a line already shown can never be
 *  shown again, whatever the server sends. That is deliberate: a cursor-format
 *  mistake once made the server replay its whole buffer on every poll and the
 *  console looked like it was re-printing itself. A server restart (sequence
 *  numbers starting over) is handled in tick() by the server's own cursor going
 *  backwards, which clears the pane first.
 */
function ingest(key, lines) {
  const view = panes.get(key);
  let last = lastSeq.get(key) || 0;
  for (const [seq, stamp, text] of lines) {
    if (seq <= last) continue;
    last = seq;
    rememberLine(key, stamp, text);
    if (view) appendRow(view, stamp, text);
  }
  lastSeq.set(key, last);
}

function renderPanes() {
  const active = document.activeElement;
  const listed = new Set((state?.panes || []).map((pane) => pane.key));
  for (const [key, view] of panes) {
    if (listed.has(key)) continue;       // an added hub that was removed: a new one may
    view.root.remove();                  // get the same key, and starts with an empty log
    panes.delete(key);
    logs.delete(key);
    lastSeq.delete(key);
    cursorState.delete(key);
    replayed.delete(key);
  }
  for (const pane of state?.panes || []) {
    const view = panes.get(pane.key) || buildPane(pane);
    const isHub = isHubPane(pane);
    view.root.hidden = pane.key !== hubsView;
    setText(view.name, isHub ? `${paneTitle(pane)} (${pane.name})` : `Second port (${pane.name})`);
    if (active !== view.port) view.port.value = pane.port || "";
    if (active !== view.baud) view.baud.value = pane.baud;
    setText(view.openBtn, pane.open ? "Close" : "Open");
    view.openBtn.classList.toggle("primary", !pane.open);
    view.dtrBtn.classList.toggle("on", !!pane.dtr);
    view.dtrBtn.setAttribute("aria-pressed", String(!!pane.dtr));
    view.resetBtn.disabled = !pane.open;
    view.sendBtn.disabled = !pane.open;
    const error = pane.status.startsWith("error");
    setText(view.statusText, pane.status);
    setClass(view.status, `pane-status${error ? " error" : ""}`);
    setClass(view.statusMark, `mark ${error ? "s-alert" : pane.open ? "s-online" : "s-silent"}`);
  }
}

// ── hubs: the list, the overview of all of them, and one hub up close ─────────
// The list on the left holds "All hubs", every hub, then the debug ports. A pane is a hub
// when the server says so (is_hub); state.hub is the primary one. Each tag belongs to the
// hub that last heard it.
const HUBS_VIEW_KEY = "shelfkit-hubs-view";
const HUB_TAB_KEY = "shelfkit-hub-tab";
const SETTINGS_TAB_KEY = "shelfkit-settings-tab";
let hubsView = stored(HUBS_VIEW_KEY, "all");      // "all" or a pane key
let hubTab = stored(HUB_TAB_KEY, "overview");     // overview | console | panel
let settingsTab = stored(SETTINGS_TAB_KEY, "general");
const SHELF_COLOURS = ["#C2410C", "#15803D", "#1D4ED8", "#7E22CE", "#B45309", "#0F766E"];

function isHubPane(pane) {
  return pane.is_hub ?? pane.key === state?.hub;
}
/** The name you gave a hub, or its fleet name (from its banner), with the pane's name when two
 *  hubs share it. */
function paneTitle(pane) {
  if (!isHubPane(pane)) return "Tag on serial";
  if (pane.label) return pane.label;
  if (!pane.title) return pane.added ? pane.name : "ShelfKit hub";
  const twin = (state?.panes || []).some((other) => other.key !== pane.key
    && !other.removed && !other.label && other.title === pane.title);
  return twin ? `${pane.title} (${pane.name})` : pane.title;
}
function paneKind(pane) {
  if (!isHubPane(pane)) return "Debug port";
  // a renamed hub still says which board it is
  return [pane.label && pane.title ? pane.title : "Hub", pane.radio_text].filter(Boolean).join(" · ");
}
/** The tags that check in through one hub. */
function rowsOf(pane, rows) {
  return rows.filter((row) => hubOf(row)?.key === pane.key);
}
/** Panes the Hubs screen lists: the hub unless removed, the tag port unless Settings hides it. */
function listedPanes() {
  return (state?.panes || []).filter((pane) => !pane.removed
    && (isHubPane(pane) || prefs.show_tag_port !== false));
}

/** Remove the shown hub (or debug port): close it and forget its port and GPIO pins. */
async function removePane(pane) {
  try {
    const result = await postJSON(`/api/pane/${pane.key}/remove`);
    render(result.state);
    if (!result.ok) {
      toast(`Not removed: ${result.error}`, "bad");
      return;
    }
    toast(`${paneTitle(pane)} removed. Tags, aliases and the queue are kept.`);
    pickHubsView("all");
  } catch (err) {
    toast(`Couldn't remove it: ${err.message}`, "bad");
  }
}

// ── rename hub ─────────────────────────────────────────────────────────────
const renameUi = {
  key: null,
  dialog: $("rename-hub"),
  form: $("rename-hub-form"),
  hint: $("rename-hub-hint"),
  name: $("rename-hub-name"),
  error: $("rename-hub-error"),
  cancel: $("rename-hub-cancel"),
};

function renameHub() {
  const pane = (state?.panes || []).find((item) => item.key === hubsView);
  if (!pane) return;
  renameUi.key = pane.key;
  renameUi.name.value = pane.label || "";
  setText(renameUi.hint, `Leave it empty to show ${pane.title || "the standard name"} again.`);
  renameUi.error.hidden = true;
  renameUi.dialog.showModal();
  renameUi.name.select();
}

renameUi.cancel.addEventListener("click", () => renameUi.dialog.close());
renameUi.form.addEventListener("submit", async (event) => {
  event.preventDefault();
  try {
    const response = await fetch(`/api/pane/${renameUi.key}/rename`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ label: renameUi.name.value }),
    });
    const result = await response.json();
    if (result.state) render(result.state);
    if (!result.ok) throw new Error(result.error || "the server refused it");
    renameUi.dialog.close();
    toast(renameUi.name.value.trim() ? "Hub renamed." : "Hub name removed.");
  } catch (err) {
    renameUi.error.hidden = false;
    setText(renameUi.error, `Not renamed: ${err.message}`);
  }
});

// ── add hub: a dialog that picks the serial port ───────────────────────────
const addUi = {
  key: null,        // the pane the dialog is for
  mode: "add",      // "add" a removed hub, or move a listed one to another "port"
  dialog: $("add-hub"),
  form: $("add-hub-form"),
  title: $("add-hub-title"),
  hint: $("add-hub-hint"),
  ports: $("add-hub-ports"),
  port: $("add-hub-port"),
  baud: $("add-hub-baud"),
  error: $("add-hub-error"),
  cancel: $("add-hub-cancel"),
  ok: $("add-hub-ok"),
};

/** The detected ports as a pick list; a port the other pane holds is shown but disabled. */
function renderAddHubPorts() {
  const key = addUi.key;
  const taken = new Set((state?.panes || [])
    .filter((pane) => pane.key !== key && !pane.removed && pane.port
      // to add a hub, a port that is only written down for a debug port is free to take
      && (addUi.mode !== "add" || pane.open || pane.is_hub))
    .map((pane) => pane.port.toLowerCase()));
  const ports = state?.ports || [];
  if (!ports.length) {
    addUi.ports.replaceChildren(el("p", "hint", "No serial ports detected. Type the port below."));
    return;
  }
  addUi.ports.replaceChildren(...ports.map(([device, description]) => {
    const label = el("label", "add-hub-port");
    const radio = el("input");
    Object.assign(radio, { type: "radio", name: "add-hub-port", value: device,
      checked: addUi.port.value === device, disabled: taken.has(device.toLowerCase()) });
    radio.addEventListener("change", () => { addUi.port.value = device; });
    const text = el("span", null, portText(device));
    const sub = el("span", "hint", taken.has(device.toLowerCase())
      ? "in use by another hub or port" : description || "");
    label.append(radio, text, sub);
    return label;
  }));
}

function addHub() {
  const used = (state?.panes || []).filter((pane) => !pane.removed && pane.port && (pane.open || pane.is_hub))
    .map((pane) => pane.port.toLowerCase());
  const free = (state?.ports || []).filter(([device]) => !used.includes(device.toLowerCase()));
  const pick = free.find(([device, text]) => device === "/dev/serial0"
    || /ShelfKit|Juno|Voyager/.test(text)) || free[0];
  openPortDialog(null, "add", pick ? pick[0] : "");
}

/** The add-hub dialog (no pane: the server gives the new hub one), also used to move a
 *  listed hub or debug port to another port. */
function openPortDialog(pane, mode, port) {
  addUi.key = pane?.key ?? null;
  addUi.mode = mode;
  const what = pane && !isHubPane(pane) ? "debug port" : "hub";
  setText(addUi.title, mode === "add" ? "Add hub" : `Change the ${what}'s port`);
  setText(addUi.hint, mode === "add"
    ? "Pick the serial port the hub is connected to. It opens right away."
    : `Now on ${portText(pane.port) || "no port"}. Pick the new one; it opens right away, and the old one is kept if it doesn't.`);
  setText(addUi.ok, mode === "add" ? "Add hub" : "Change port");
  addUi.error.hidden = true;
  addUi.ok.disabled = false;
  addUi.baud.value = pane?.baud || 115200;
  addUi.port.value = port;
  renderAddHubPorts();
  addUi.dialog.showModal();
  addUi.port.focus();
}

function changePort() {
  const pane = (state?.panes || []).find((item) => item.key === hubsView);
  if (pane) openPortDialog(pane, "port", pane.port || "");
}

addUi.port.addEventListener("input", () => {
  for (const radio of addUi.ports.querySelectorAll("input")) radio.checked = radio.value === addUi.port.value;
});
addUi.cancel.addEventListener("click", () => addUi.dialog.close());
addUi.form.addEventListener("submit", async (event) => {
  event.preventDefault();
  const mode = addUi.mode;
  const port = addUi.port.value.trim();
  if (!port) {
    addUi.error.hidden = false;
    setText(addUi.error, "Pick or type a serial port.");
    return;
  }
  addUi.ok.disabled = true;
  setText(addUi.ok, "Opening…");
  try {
    const response = await fetch(mode === "add" ? "/api/hubs/add" : `/api/pane/${addUi.key}/port`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ port, baud: Number(addUi.baud.value) || undefined }),
    });
    const result = await response.json();
    if (result.state) render(result.state);
    if (!result.ok) {
      addUi.error.hidden = false;
      setText(addUi.error, result.error || "The port didn't open.");
      return;
    }
    addUi.dialog.close();
    toast(mode === "add" ? `Hub added on ${portText(port)}.` : `Now on ${portText(port)}.`);
    pickHubsView(result.key || addUi.key, "overview");
  } catch (err) {
    addUi.error.hidden = false;
    setText(addUi.error, `Couldn't ${mode === "add" ? "add the hub" : "change the port"}: ${err.message}`);
  } finally {
    addUi.ok.disabled = false;
    setText(addUi.ok, mode === "add" ? "Add hub" : "Change port");
  }
});
function paneHealth(pane) {
  if (pane.status.startsWith("error")) return { word: "Error", cls: "bad" };
  if (!pane.open) return { word: "Closed", cls: "off" };
  const hb = pane.heartbeat || {};
  if (hb.state === "fail") return { word: "Not answering", cls: "bad" };
  if (hb.state === "ok") return { word: "Answering", cls: "ok" };
  if (hb.state === "checking") return { word: "Checking…", cls: "off" };
  return { word: "Connected", cls: "ok" };
}
/** "answered 12 ms, 40 s ago" for the hub's last heartbeat. */
function heartbeatText(pane) {
  const hb = pane.heartbeat || {};
  if (!pane.open || !hb.state) return "";
  if (hb.state === "checking") return " · checking that the hub answers…";
  const ago = hb.at ? ` ${ageText(Date.now() / 1000 - hb.at)} ago` : "";
  return hb.state === "ok" ? ` · answered in ${hb.ms} ms${ago}` : ` · did not answer${ago}`;
}

function pickHubsView(view, tab) {
  hubsView = view;
  store(HUBS_VIEW_KEY, view);
  if (tab) {
    hubTab = tab;
    store(HUB_TAB_KEY, tab);
  }
  if (screen !== "hub") location.hash = "#hub";
  else draw();
  if (hubTab === "console") {
    const view = panes.get(hubsView);
    if (view) requestAnimationFrame(() => { view.log.scrollTop = view.log.scrollHeight; });
  }
}

function createHubsItem(pane) {
  const button = el("button", "hubs-item");
  button.type = "button";
  const icon = el("span", "hubs-icon");
  icon.setAttribute("aria-hidden", "true");
  icon.innerHTML = isHubPane(pane)
    ? '<svg class="icon" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="2"/><path d="M16.2 7.8a6 6 0 0 1 0 8.4M7.8 16.2a6 6 0 0 1 0-8.4"/></svg>'
    : '<svg class="icon" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 17l6-6-6-6M12 19h8"/></svg>';
  const text = el("span", "hubs-text");
  const name = el("span");
  const sub = el("span", "hubs-sub");
  text.append(name, sub);
  const dot = el("span", "dot");
  button.append(icon, text, dot);
  button.addEventListener("click", () => pickHubsView(button.dataset.view));
  Object.assign(button, { _name: name, _sub: sub, _dot: dot });
  return button;
}

function updateHubsItem(button, pane) {
  button.dataset.view = pane.key;
  const health = paneHealth(pane);
  setText(button._name, paneTitle(pane));
  const tags = isHubPane(pane) ? ` · ${plural(pane.tags || 0, "tag")}` : "";
  const radio = pane.radio_text ? `${pane.radio_text} · ` : "";
  setText(button._sub, `${radio}${portText(pane.port) || "no port"}${pane.open ? "" : " · closed"}${tags}`);
  setClass(button._dot, `dot ${health.cls}`);
  button._dot.title = health.word;
  button.setAttribute("aria-pressed", String(hubsView === pane.key));
}

function hubsTile(label, value, of, note, tone) {
  const tile = el("div", "tile");
  const big = el("span", "tile-value", value);
  if (of) big.append(el("span", "tile-of", of));
  tile.append(el("span", "tile-label", label), big, el("span", `tile-note ${tone || ""}`.trim(), note));
  return tile;
}

function renderHubsOverview(listed, rows) {
  const hubs = listed.filter(isHubPane);
  const connected = hubs.filter((pane) => pane.open).length;
  const silent = rows.filter((row) => row.status === "silent").length;
  const heard = rows.length - silent;
  const alerts = rows.filter((row) => row.alert);
  const waiting = (state.queue || []).filter(
    (job) => job.state === "pending" || job.state === "running").length;
  const failedJobs = (state.queue || []).filter((job) => job.state === "failed").length;

  const tiles = [
    ["Hubs connected", String(connected), ` / ${hubs.length}`,
      hubs.map((pane) => `${paneTitle(pane)} on ${portText(pane.port) || "no port"}`).join(", "),
      connected < hubs.length ? "bad" : ""],
    ["Tags heard", String(heard), ` / ${rows.length}`,
      silent ? `${silent} silent` : "None silent", silent ? "bad" : "ok"],
    ["Queue", String(waiting), "",
      waiting ? "Waiting for check-ins" : "Nothing waiting to send", ""],
    ["Needs attention", String(alerts.length), "",
      failedJobs ? `${plural(failedJobs, "command")} failed` : alerts.length ? "Battery or a failed command" : "All clear",
      alerts.length ? "bad" : "ok"],
  ];
  const tileSig = JSON.stringify(tiles);
  if (signatures.hubTiles !== tileSig) {
    signatures.hubTiles = tileSig;
    ui.hubsTiles.replaceChildren(...tiles.map((tile) => hubsTile(...tile)));
  }

  syncKeyed(ui.hubsRows, listed, (pane) => pane.key, (pane) => {
    const tr = el("tr");
    const open = el("button", "link");
    open.type = "button";
    open.addEventListener("click", () => pickHubsView(tr.dataset.key, "overview"));
    const pill = el("span", "pill");
    tr.append(el("td"), el("td", "dim"), el("td", "mono"), el("td", "num"), el("td", "num"), el("td"));
    tr.cells[0].append(open);
    tr.cells[5].append(pill);
    Object.assign(tr, { _open: open, _pill: pill });
    return tr;
  }, (tr, pane) => {
    tr.dataset.key = pane.key;
    const health = paneHealth(pane);
    setText(tr._open, paneTitle(pane));
    setText(tr.cells[1], paneKind(pane));
    const own = rowsOf(pane, rows);
    setText(tr.cells[2], portText(pane.port) || "–");
    setText(tr.cells[3], isHubPane(pane) ? String(own.length) : "–");
    setText(tr.cells[4], isHubPane(pane)
      ? String(own.filter((row) => row.status === "silent").length) : "–");
    setText(tr._pill, health.word);
    setClass(tr._pill, `pill ${health.cls}`);
  });

  // tags that need you: a low battery or a failed command first, then the silent ones
  const attention = [
    ...alerts.map((row) => ({ row, what: row.reason })),
    ...rows.filter((row) => row.status === "silent" && !row.alert)
      .map((row) => ({ row, what: row.seen === null ? "Never heard" : `Silent for ${ageText(row.seen)}` })),
  ].slice(0, 8);
  const attSig = JSON.stringify(attention.map(({ row, what }) => [row.hex, row.alias, what]));
  if (signatures.hubAttention !== attSig) {
    signatures.hubAttention = attSig;
    ui.hubsAttention.replaceChildren();
    if (!attention.length) ui.hubsAttention.append(el("p", "dim", "Nothing needs you right now."));
    for (const { row, what } of attention) {
      const line = el("div", "hubs-line");
      const id = el("button", "id-link");
      id.type = "button";
      id.append(pixelText(row.hex, 1.5));
      id.setAttribute("aria-label", `Open tag ${row.hex}`);
      id.addEventListener("click", () => openInspector(row.hex));
      const text = el("div", "hubs-line-text");
      text.append(el("span", "strong", row.alias || what), el("span", "dim", row.alias ? what : ""));
      const go = el("button", "link", "Details");
      go.type = "button";
      go.addEventListener("click", () => openInspector(row.hex));
      line.append(el("span", `dot ${row.alert ? "bad" : "warn"}`), id, text, go);
      ui.hubsAttention.append(line);
    }
  }

  // the newest events, check-ins left out: they would bury everything else
  const recent = events.filter((row) => row.event !== "sync").slice(-8).reverse();
  const actSig = JSON.stringify(recent.map((row) => [row.id, row.count]));
  if (signatures.hubActivity !== actSig) {
    signatures.hubActivity = actSig;
    ui.hubsActivity.replaceChildren();
    if (!recent.length) ui.hubsActivity.append(el("p", "dim", "No events yet."));
    for (const row of recent) {
      const line = el("div", `hubs-line${/fail|error/.test(row.event) ? " bad" : ""}`);
      const what = [row.hex, row.event, row.detail].filter(Boolean).join("  ");
      line.append(el("span", "mono dim", eventTime(row.at)), el("span", "hubs-line-text", what),
        el("span", "dim", row.count > 1 ? `×${row.count}` : ""));
      ui.hubsActivity.append(line);
    }
  }
}

function hubRow(label, value, action, onClick) {
  const row = el("div", "rowline");
  const text = el("div", "rowline-text");
  text.append(el("span", "strong", label), el("span", "dim", value));
  row.append(text);
  if (action) {
    const button = el("button", null, action);
    button.type = "button";
    button.addEventListener("click", onClick);
    row.append(button);
  }
  return row;
}

function renderHubDetail(pane, allRows) {
  const health = paneHealth(pane);
  const hub = isHubPane(pane);
  const rows = hub ? rowsOf(pane, allRows) : [];
  setText(ui.hubName, paneTitle(pane));
  setText(ui.hubSub, `${paneKind(pane)} · ${portText(pane.port) || "no port"} · ${pane.baud} baud`);
  if (!ui.hubRemove.classList.contains("armed")) {
    setText(ui.hubRemove, hub ? "Remove hub" : "Remove port");
  }
  ui.hubRename.hidden = !hub;
  setText(ui.hubPill, health.word);
  setClass(ui.hubPill, `pill ${health.cls}`);

  // one hub draws the tag list on its panel: the primary one, or the first that has a panel
  const panel = hub && pane.key === (state.display_hub ?? state.hub);
  if (!panel && hubTab === "panel") hubTab = "overview";
  ui.hubTabPanel.hidden = !panel;
  for (const button of ui.hubTabs.querySelectorAll("[data-tab]")) {
    button.setAttribute("aria-selected", String(button.dataset.tab === hubTab));
  }
  for (const tab of ui.hubDetail.querySelectorAll("[data-hubtab]")) {
    tab.hidden = tab.dataset.hubtab !== hubTab;
  }
  ui.hubCapsSection.hidden = !hub;

  const silent = rows.filter((row) => row.status === "silent").length;
  const rowSig = JSON.stringify([pane.key, pane.port, pane.baud, pane.open, pane.status, pane.dtr,
    pane.lines, rows.length, silent, heartbeatText(pane),
    Math.round(pane.airtime?.percent || 0), pane.airtime?.armed || 0]);
  if (signatures.hubRows !== rowSig) {
    signatures.hubRows = rowSig;
    const open = () => pickHubsView(pane.key, "console");
    const list = [
      hubRow("Connection",
        `USB serial on ${portText(pane.port) || "no port yet"} at ${pane.baud} baud · ${pane.status}${heartbeatText(pane)}`,
        pane.open ? "Close" : "Open",
        () => command(pane.key, pane.open ? "close" : "open", { port: pane.port, baud: pane.baud })),
    ];
    if (hub && pane.open && pane.heartbeat?.state) {
      list.push(hubRow("Heartbeat",
        "The server sends the hub P and expects PONG: when the port opens, and after two quiet minutes",
        "Check now", () => command(pane.key, "heartbeat")));
    }
    if (hub) {
      list.push(hubRow("Tags",
        `${plural(rows.length, "tag")} check in through this hub${silent ? `, ${silent} silent` : ""}`,
        "Show on Fleet", () => { location.hash = "#fleet"; }));
      const air = pane.airtime;
      if (air) {
        list.push(hubRow("Radio air time",
          `${air.last_hour_s.toFixed(1)} s sent in the last hour, ${air.percent}% of the ${air.budget_s} s `
          + `per hour radio profile ${air.radio} allows (${air.radio_label}) · ${plural(air.armed, "tag")} flagged for data. `
          + "Estimated from the frames sent.", null));
      }
    }
    list.push(
      hubRow("Handshake lines", pane.gpio
        ? `BOOT ${pane.dtr ? "held" : "released"} · reset ${pane.rts ? "held" : "released"}, on GPIO pins (${pane.gpio}). Reset pulses the pin for 100 ms.`
        : `DTR ${pane.dtr ? "held" : "released"} · RTS ${pane.rts ? "held" : "released"}. Reset pulses RTS for 100 ms.`,
        "Reset", () => command(pane.key, "reset")),
      hubRow("Serial log", `${plural(pane.lines || 0, "line")} received`, "Open console", open),
    );
    if (!hub) {
      list.push(hubRow("Careful", "A tag's DTR is its BOOT strap: opening the port can hold it in the bootloader.", null));
    }
    ui.hubRows.replaceChildren(...list);
  }
}

function renderHub() {
  const listed = listedPanes();
  if (hubsView !== "all" && !listed.some((pane) => pane.key === hubsView)) hubsView = "all";
  renderPanes();
  const rows = tagRows();

  const hubs = listed.filter(isHubPane);
  const ports = listed.filter((pane) => !isHubPane(pane));
  setText(ui.hubsSummary, `${plural(hubs.length, "hub")} · ${plural(rows.length, "tag")}`);
  setText(ui.hubsCount, `Hubs · ${hubs.length}`);
  ui.hubsAll.setAttribute("aria-pressed", String(hubsView === "all"));
  syncKeyed(ui.hubsHubs, hubs, (pane) => pane.key, createHubsItem, updateHubsItem);
  syncKeyed(ui.hubsDebug, ports, (pane) => pane.key, createHubsItem, updateHubsItem);
  ui.hubsDebugTitle.hidden = !ports.length;

  const picked = listed.find((pane) => pane.key === hubsView);
  ui.hubsOverview.hidden = !!picked;
  ui.hubDetail.hidden = !picked;
  if (!picked) renderHubsOverview(listed, rows);
  else renderHubDetail(picked, rows);

  const pane = picked && isHubPane(picked) ? picked : hubPane();
  const caps = pane?.caps || {};
  setText(ui.hubBanner, caps.banner || (pane?.open
    ? "Waiting for the hub's start-up banner."
    : "Open the hub port to talk to your tags."));

  const word = (value) => (value === true ? "Yes" : value === false ? "No" : "Unknown");
  const facts = [
    ["Read tag flash", word(caps.dump)],
    ["Fast image batches", word(caps.batch)],
    ["Draw on its own panel", word(caps.show)],
  ];
  const signature = JSON.stringify(facts);
  if (signatures.caps !== signature) {
    signatures.caps = signature;
    ui.hubCaps.replaceChildren();
    for (const [key, value] of facts) ui.hubCaps.append(el("dt", null, key), el("dd", null, value));
  }

  const display = state?.hub_display || {};
  const active = document.activeElement;
  if (active !== ui.displayEnabled) ui.displayEnabled.checked = !!display.enabled;
  if (active !== ui.displayAlias) ui.displayAlias.checked = !!display.show_alias;
  if (active !== ui.displayTitle) ui.displayTitle.value = display.title ?? "";
  if (active !== ui.displayTimeout) ui.displayTimeout.value = display.timeout_s ?? "";
  if (active !== ui.displayInterval) ui.displayInterval.value = display.min_interval_s ?? "";
  if (active !== ui.displayStats) ui.displayStats.checked = display.stats !== false;
  if (active !== ui.displayStatsInterval) {
    ui.displayStatsInterval.value = display.stats_interval_s == null ? "" : Math.round(display.stats_interval_s / 60);
  }
  ui.displayStatsInterval.disabled = display.stats === false;
  if (active !== ui.displayRotate) ui.displayRotate.value = String(display.rotate ?? 90);
  const blind = state?.panes?.find((item) => item.key === state.display_hub)?.caps?.show === false;
  ui.displayWarning.hidden = !blind;
  setText(ui.displayWarning, blind
    ? "This hub's firmware can't draw on its panel. Flash shelfkit-galileo-latest.hex to use this."
    : "");
  ui.displayRefresh.disabled = !display.enabled || blind;
  setText(ui.displayResult, display.last_result ? `Last redraw: ${display.last_result}` : "");

  const shown = display.shown || [];
  const shownSig = shown.join(",");
  if (signatures.shown !== shownSig) {
    signatures.shown = shownSig;
    ui.displayShown.replaceChildren();
    if (shown.length) {
      ui.displayShown.append(el("span", "hint", "On the panel now:"));
      for (const hex of shown) ui.displayShown.append(pixelText(hex, 2));
    }
  }
}

async function saveDisplay(extra) {
  try {
    await postJSON("/api/hub-display", {
      enabled: ui.displayEnabled.checked,
      show_alias: ui.displayAlias.checked,
      title: ui.displayTitle.value,
      timeout_s: ui.displayTimeout.value,
      min_interval_s: ui.displayInterval.value,
      stats: ui.displayStats.checked,
      stats_interval_s: ui.displayStatsInterval.value === "" ? undefined : Number(ui.displayStatsInterval.value) * 60,
      rotate: Number(ui.displayRotate.value),
      ...extra,
    });
  } catch (err) {
    toast(`Couldn't change the hub's panel settings: ${err.message}`, "bad");
  }
}

// ── top bar ────────────────────────────────────────────────────────────────
function renderPorts(ports) {
  const signature = (ports || []).map(([device]) => device).join(",");
  if (ui.portOptions.dataset.signature === signature) return;
  ui.portOptions.dataset.signature = signature;
  ui.portOptions.replaceChildren();
  for (const [device, description] of ports || []) {
    const option = el("option");
    option.value = device;
    option.label = description ? `${device}: ${description}` : device;
    ui.portOptions.append(option);
  }
}

function renderChrome() {
  renderPorts(state.ports);
  setClass(ui.status, "status");
  setText(ui.status, state.status === "ready" ? "" : state.status);
  ui.status.title = state.status;

  // one closed or silent hub is enough to warn; the text names the first that needs a look
  const hubs = (state.panes || []).filter((pane) => isHubPane(pane) && !pane.removed);
  const silent = (pane) => pane.open && pane.heartbeat?.state === "fail";
  const hub = hubs.find((pane) => !pane.open || silent(pane)) || hubs[0] || hubPane();
  const open = !!hub?.open;
  const dead = !!hub && silent(hub);
  ui.linkState.hidden = open && !dead;
  setClass(ui.linkState, `link-state${open && !dead ? "" : " closed"}`);
  setClass(ui.linkMark, `mark ${open && !dead ? "s-online" : "s-alert"}`);
  if (addUi.dialog.open) renderAddHubPorts();
  const which = hub && hubs.length > 1 ? paneTitle(hub) : "Hub";
  setText(ui.linkText, !hubs.length ? "No hub" : dead ? `${which} not answering`
    : open ? `Hub on ${portText(hub.port)}` : `${which} port closed`);

  const waiting = (state.queue || []).filter(
    (job) => job.state === "pending" || job.state === "running").length;
  ui.navFlash.hidden = !state.flash?.active;
  ui.navQueue.hidden = !waiting;
  setText(ui.navQueue, String(waiting));

  const fraction = state.sending ? progressFraction(state.progress) : null;
  ui.transfer.hidden = !state.sending;
  ui.transferFill.style.width = `${Math.round((fraction ?? 0) * 100)}%`;
  renderNavShelves();
}

/** The sidebar's shelf list: each numbered shelf and how many tags sit on it. */
function renderNavShelves() {
  const rows = tagRows();
  const keys = shelfKeys();
  const items = keys.map((key, i) => ({
    key, name: shelfName(key), colour: SHELF_COLOURS[i % SHELF_COLOURS.length],
    count: rows.filter((row) => String(row.row) === key).length,
  }));
  const sig = JSON.stringify(items);
  if (signatures.navShelves === sig) return;
  signatures.navShelves = sig;
  ui.navShelvesGroup.hidden = !items.length;
  ui.navShelves.replaceChildren(...items.map((item) => {
    const link = el("a", "nav-shelf");
    link.href = "#fleet";
    const dot = el("span", "dot");
    dot.style.background = item.colour;
    link.append(dot, el("span", "nav-label", item.name), el("span", "nav-count", String(item.count)));
    link.title = `${item.name}: ${item.count} tag${item.count === 1 ? "" : "s"}`;
    link.addEventListener("click", (event) => {
      event.preventDefault();
      if (screen !== "fleet") show("fleet");
      requestAnimationFrame(() => {
        const shelf = ui.fleetWall.querySelector(`.shelf[data-key="${item.key}"]`);
        if (shelf) shelf.scrollIntoView({ behavior: "smooth", block: "start" });
      });
    });
    return link;
  }));
}

// ── settings tabs ──────────────────────────────────────────────────────────
const FORM_TABS = new Set(["general", "phones", "axsdb"]);
function showSettingsTab(name) {
  const tabs = [...ui.settingsTabs.querySelectorAll("[data-tab]")];
  if (!tabs.some((tab) => tab.dataset.tab === name)) name = "general";
  settingsTab = name;
  store(SETTINGS_TAB_KEY, name);
  for (const tab of tabs) tab.setAttribute("aria-selected", String(tab.dataset.tab === name));
  for (const section of document.querySelectorAll('.screen[data-screen="settings"] section[data-tab]')) {
    section.hidden = section.dataset.tab !== name;
  }
  ui.settingsActions.hidden = !FORM_TABS.has(name);
  if (name === "ai" && window.aiSettingsShown) window.aiSettingsShown();   // develop.js
  if (name === "develop" && window.devConfigShown) window.devConfigShown(); // develop.js
  if (name === "gpio") loadGpio();
}

// ── settings › Raspberry Pi GPIO (only on a Pi) ───────────────────────────
const gpioUi = {
  tab: $("settings-gpio-tab"),
  model: $("gpio-model"),
  form: $("gpio-form"),
  panes: $("gpio-panes"),
  chip: $("gpio-chip"),
  note: $("gpio-note"),
};

function gpioField(label, value, locked, role) {
  const wrap = el("label", null, label);
  const input = el("input");
  Object.assign(input, { type: "text", value: value || "", placeholder: "on the adapter",
    spellcheck: false, autocomplete: "off", inputMode: "numeric", disabled: locked });
  input.dataset.role = role;
  wrap.append(input);
  return wrap;
}

function renderGpio(info) {
  setText(gpioUi.model, info.pi ? `Running on a ${info.pi}.` : "");
  if (document.activeElement !== gpioUi.chip) gpioUi.chip.value = info.chip || "";
  const rows = (info.panes || []).map((pane) => {
    const row = el("fieldset", "gpio-pane");
    row.dataset.pane = pane.name;
    const legend = el("legend", null, `${pane.name}${pane.port ? ` · ${portText(pane.port)}` : " · no port yet"}`);
    const fields = el("div", "setting-fields");
    fields.append(gpioField("Reset GPIO", pane.reset, pane.locked, "reset"),
                  gpioField("BOOT GPIO", pane.boot, pane.locked, "boot"));
    const status = el("p", pane.error ? "warning" : "hint",
      pane.error ? pane.error
        : pane.locked ? `Set on the command line (--gpio-reset / --gpio-boot): ${pane.active || "none"}.`
        : pane.active ? `In use: ${pane.active}.`
        : pane.reset || pane.boot ? "Claimed when this pane gets a port."
        : "RTS and DTR of the serial adapter.");
    row.append(legend, fields, status);
    return row;
  });
  gpioUi.panes.replaceChildren(...rows);
}

async function loadGpio() {
  try {
    renderGpio(await getJSON("/api/gpio"));
  } catch (err) {
    setText(gpioUi.note, `Couldn't load the pins: ${err.message}`);
  }
}

gpioUi.form.addEventListener("submit", async (event) => {
  event.preventDefault();
  const panes = {};
  for (const row of gpioUi.panes.querySelectorAll("[data-pane]")) {
    const entry = {};
    for (const input of row.querySelectorAll("input[data-role]")) {
      if (input.disabled) continue;
      entry[input.dataset.role] = input.value.trim();
    }
    if (Object.keys(entry).length) panes[row.dataset.pane] = entry;
  }
  setText(gpioUi.note, "Saving…");
  try {
    const result = await postJSON("/api/gpio", { chip: gpioUi.chip.value.trim(), panes });
    renderGpio(result);
    setText(gpioUi.note, result.ok ? "Saved."
      : result.saved ? `Saved, but the pins couldn't be claimed: ${result.error}`
      : `Not saved: ${result.error}`);
  } catch (err) {
    setText(gpioUi.note, `Couldn't save: ${err.message}`);
  }
});

// ── flash ──────────────────────────────────────────────────────────────────
// The server runs the flash and keeps its steps and output; this screen only shows them.
// GET /api/flash carries the output and the .hex list, so it is fetched when the screen
// opens and whenever the state says the output has grown.
let flashData = null;              // last GET /api/flash
let flashFetchedFor = "";          // "log_n|result" of that fetch
let flashFetching = false;
let flashMethod = "debugger";
const KIND_TEXT = {
  full: "bootloader and application",
  app: "application only",
  bootloader: "bootloader only",
  hub: "hub application",
};
const METHOD_TEXT = {
  debugger: "Uses the AXSDB debugger on USB. Works on a blank or broken chip.",
  serial: "Uses the chip's built-in bootloader over a serial adapter, with no debugger.",
};

async function refreshFlash() {
  if (flashFetching) return;
  flashFetching = true;
  try {
    flashData = await getJSON("/api/flash");
    flashFetchedFor = `${flashData.flash.log_n}|${flashData.flash.result}`;
  } catch (err) {
    /* the next poll tries again */
  } finally {
    flashFetching = false;
  }
  draw();
}

function flashKind(file) {
  return flashData?.files.find((item) => item.path === file)?.kind || "app";
}

function preferredFile(method) {
  const files = flashData?.files || [];
  const wanted = method === "debugger"
    ? (f) => f.kind === "full"
    : (f) => f.kind === "app";
  return (files.find((f) => wanted(f) && /latest/.test(f.name)) || files.find(wanted) || files[0])?.path;
}

function renderFlash() {
  const flash = state?.flash;
  if (!flash) return;
  const signature = `${flash.log_n}|${flash.result}`;
  if (!flashData || (signature !== flashFetchedFor && !flashFetching)) refreshFlash();

  // the form
  const method = flashMethod;
  setRadio(ui.flashMethod, method);
  setText(ui.flashMethodHint, METHOD_TEXT[method]);
  ui.flashPaneField.hidden = method !== "serial";

  const files = flashData?.files || [];
  // a rebuild keeps the file names: the version and the file time are part of the list
  const filesSig = files.map((file) => `${file.path}|${file.build}|${file.mtime}`).join("|");
  if (signatures.flashFiles !== filesSig) {
    signatures.flashFiles = filesSig;
    const keepFile = ui.flashFile.value;
    ui.flashFile.replaceChildren();
    if (!files.length) {
      const none = el("option", null, "No .hex files in Release/");
      none.value = "";
      ui.flashFile.append(none);
    }
    for (const file of files) {
      const option = el("option", null,
        `${file.build || "no version"}  ·  ${file.name} `
        + `(${Math.round(file.size / 1024)} kB, ${KIND_TEXT[file.kind]})`);
      option.value = file.path;
      ui.flashFile.append(option);
    }
    ui.flashFile.value = files.some((item) => item.path === keepFile)
      ? keepFile : preferredFile(method) || "";
  }

  // what is about to go on the chip: the version stamped into the picked file
  const chosen = files.find((item) => item.path === ui.flashFile.value);
  const versionSig = chosen ? `${chosen.path}|${chosen.build}|${chosen.mtime}` : "";
  if (signatures.flashVersion !== versionSig) {
    signatures.flashVersion = versionSig;
    ui.flashVersion.replaceChildren();
    if (chosen) {
      ui.flashVersion.append(
        el("dt", null, "Version"),
        el("dd", chosen.build ? "version" : "bad",
          chosen.build || (chosen.kind === "bootloader"
            ? "The bootloader carries no version" : "Not stamped in this file (an older build)")),
        el("dt", null, "Built"),
        el("dd", null, chosen.mtime
          ? new Date(chosen.mtime * 1000).toLocaleString() : "Unknown"),
        el("dt", null, "Contains"), el("dd", null, KIND_TEXT[chosen.kind]),
      );
    }
  }
  // not while it is armed ("Press again ..."): arm() owns the label until then
  if (armed !== ui.flashStart) {
    setText(ui.flashStart, chosen?.build ? `Flash ${chosen.build}` : "Start flashing");
  }

  // every serial port: the detected ones, plus a hub's or debug port's port when the OS
  // doesn't list it (a URL, a symlink)
  const panes = (state.panes || []).filter((pane) => !pane.removed && pane.port);
  const samePort = (a, b) => !!a && !!b && a.toLowerCase() === b.toLowerCase();
  const paneOn = (port) => panes.find((pane) => samePort(pane.port, port));
  const ports = (state.ports || []).map(([device, description]) => ({ device, description }));
  for (const pane of panes) {
    if (!ports.some((item) => samePort(item.device, pane.port))) {
      ports.push({ device: pane.port, description: "" });
    }
  }
  const portsSig = ports.map((item) => `${item.device}|${item.description}|${paneOn(item.device)?.key || ""}`).join(",");
  if (signatures.flashPanes !== portsSig) {
    signatures.flashPanes = portsSig;
    const keep = ui.flashPane.value;
    ui.flashPane.replaceChildren();
    if (!ports.length) {
      const none = el("option", null, "No serial ports detected");
      none.value = "";
      ui.flashPane.append(none);
    }
    for (const item of ports) {
      const pane = paneOn(item.device);
      const who = pane ? paneTitle(pane) : item.description;
      const option = el("option", null, who ? `${portText(item.device)}  ·  ${who}` : portText(item.device));
      option.value = item.device;
      ui.flashPane.append(option);
    }
    // keep the pick; else the debug port, else the first port that isn't the hub's
    const fallback = panes.find((pane) => !isHubPane(pane))?.port
      || ports.find((item) => !paneOn(item.device))?.device
      || ports[0]?.device || "";
    ui.flashPane.value = keep && ports.some((item) => item.device === keep) ? keep : fallback;
  }

  const file = ui.flashFile.value;
  const kind = flashKind(file);
  const partial = method === "debugger" && !!file && kind !== "full";
  ui.flashPartialField.hidden = !partial;
  if (!partial) ui.flashPartial.checked = false;

  const flashPort = ui.flashPane.value;
  const paneInfo = paneOn(flashPort);
  let warning = "";
  let blocked = false;
  if (method === "debugger") {
    if (!flash.axsdb.found) {
      warning = "AXSDB wasn't found. Set its location in Settings.";
      blocked = true;
    } else if (partial) {
      warning = `${KIND_TEXT[kind][0].toUpperCase()}${KIND_TEXT[kind].slice(1)} only. The debugger erases the whole chip first, so the bootloader is lost unless the file has it.`;
      blocked = !ui.flashPartial.checked;
    } else if (file) {
      warning = "The debugger erases the whole chip first.";
    }
  } else if (!flashPort) {
    warning = "No serial port to flash through. Plug in the adapter.";
    blocked = true;
  } else if (!paneInfo) {
    warning = `${portText(flashPort)} isn't used by a hub. DTR must reach the chip's BOOT pin and RTS its reset.`;
  } else {
    warning = `${portText(paneInfo.port)} is closed while flashing, then reopened. ` + (paneInfo.gpio
      ? `BOOT and reset are driven on GPIO pins (${paneInfo.gpio}).`
      : "DTR must reach the chip's BOOT pin and RTS its reset.");
    if (isHubPane(paneInfo)) warning += " This is the hub's own port, so the hub stops while it runs.";
  }
  setClass(ui.flashWarning, blocked ? "warning" : "hint");
  ui.flashWarning.replaceChildren(warning);
  if (!flash.axsdb.found && method === "debugger") {
    const link = el("a", null, "Open Settings");
    link.href = "#settings";
    ui.flashWarning.append(" ", link);
  }
  ui.flashStart.disabled = flash.active || blocked || !file;
  ui.flashCancel.hidden = !flash.active;
  for (const control of [ui.flashFile, ui.flashPane, ui.flashPartial]) control.disabled = flash.active;
  for (const input of ui.flashMethod.querySelectorAll("input")) input.disabled = flash.active;

  // the status
  const name = flash.file || "";
  let title = "Ready";
  let sub = "Nothing has been flashed since the server started.";
  if (flash.active) {
    title = `Flashing ${name}`;
    sub = `With the ${flash.method === "debugger" ? "USB debugger" : "serial bootloader"}. Don't unplug anything.`;
  } else if (flash.result === "ok") {
    title = `Flashed ${name}`;
    sub = `Took ${Math.round(flash.finished - flash.started)} s${flash.serial ? `. Chip serial ${flash.serial}` : ""}.`;
  } else if (flash.result === "cancelled") {
    title = "Stopped";
    sub = "The chip may be half-programmed. Flash again to recover it.";
  } else if (flash.result === "failed") {
    title = "Flashing failed";
    sub = `${name}, after ${Math.round(flash.finished - flash.started)} s.`;
  }
  setText(ui.flashResult, title);
  setText(ui.flashSub, sub);
  ui.flashError.hidden = flash.result !== "failed" || !flash.error;
  setText(ui.flashError, flash.error || "");

  const STEP_MARK = { waiting: "s-late", running: "s-waiting", done: "s-online", failed: "s-alert" };
  const STEP_WORD = { waiting: "Waiting", running: "In progress", done: "Done", failed: "Failed" };
  syncKeyed(ui.flashSteps, flash.steps, (step) => step.key, () => {
    const li = el("li");
    const mark = el("span");
    const label = el("span", "step-name");
    const detail = el("span", "step-detail");
    li.append(mark, label, detail);
    li._parts = { mark, label, detail, bar: null };
    return li;
  }, (li, step) => {
    const parts = li._parts;
    setClass(li, step.state);
    setClass(parts.mark, `mark ${STEP_MARK[step.state]}`);
    setText(parts.label, step.label);
    const fraction = step.state === "running" ? progressFraction(step.detail) : null;
    setText(parts.detail, fraction !== null ? "" : step.detail || STEP_WORD[step.state]);
    if (fraction !== null) {
      if (!parts.bar) {
        parts.bar = el("div", "progress");
        const track = el("div", "progress-track");
        track.append(el("i"));
        parts.bar.append(track, el("span"));
        li.append(parts.bar);
      }
      parts.bar.firstChild.firstChild.style.width = `${Math.round(fraction * 100)}%`;
      setText(parts.bar.lastChild, step.detail);
    } else if (parts.bar) {
      parts.bar.remove();
      parts.bar = null;
    }
  });

  const lines = flashData?.flash.log || [];
  const logSig = `${lines.length}|${lines.at(-1)}`;
  if (signatures.flashLog !== logSig) {
    signatures.flashLog = logSig;
    const stick = ui.flashLog.scrollHeight - ui.flashLog.scrollTop - ui.flashLog.clientHeight < 40;
    ui.flashLog.replaceChildren(...lines.map((line) => {
      const row = el("div", /fail|error|couldn't|didn't/i.test(line) ? "ln bad" : "ln");
      row.append(el("span", "m", line));
      return row;
    }));
    if (stick) ui.flashLog.scrollTop = ui.flashLog.scrollHeight;
  }
}

async function startFlash(event) {
  event.preventDefault();
  if (ui.flashStart.disabled) return;
  arm(ui.flashStart, "Press again to erase and flash", async () => {
    try {
      const response = await fetch("/api/flash", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({
          method: flashMethod,
          path: ui.flashFile.value,
          port: ui.flashPane.value,
          allow_partial: ui.flashPartial.checked,
        }),
      });
      const result = await response.json();
      if (result.state) render(result.state);
      if (!result.ok) toast(result.error || "The flash didn't start", "bad");
      else refreshFlash();
    } catch (err) {
      toast(`Couldn't start the flash: ${err.message}`, "bad");
    }
  });
}

/** "5 minutes", "30 seconds", "1.5 hours" for a number of seconds. */
function minutesText(seconds) {
  if (seconds < 120) return `${seconds} seconds`;
  const minutes = seconds / 60;
  if (minutes < 120) return `${Number(minutes.toFixed(1))} minutes`;
  return `${Number((minutes / 60).toFixed(1))} hours`;
}

// ── settings ───────────────────────────────────────────────────────────────
// Stored by the server (shelfkit/prefs.py), so every browser sees the same values.
const DEFAULT_PREFS = {
  late_after_s: 330, silent_after_s: 630, forget_after_s: 900, low_battery_v: 2.5,
  fleet_view: "wall", wall_size: "full", show_tag_port: true, hub_led: true, hub_radio: 0,
};
const settingsInputs = {
  late_after_s: [ui.setLate, 60],
  silent_after_s: [ui.setSilent, 60],
  forget_after_s: [ui.setForget, 60],
  low_battery_v: [ui.setBattery, 1],
};
let settingsDirty = false;

function setSettingsDirty(dirty) {
  settingsDirty = dirty;
  ui.settingsSave.disabled = !dirty;
}

function loadSettingsForm() {
  for (const [name, [input, divisor]] of Object.entries(settingsInputs)) {
    input.value = String(Number((prefs[name] / divisor).toFixed(2)));
    input.classList.remove("invalid");
  }
  setRadio(ui.setView, prefs.fleet_view);
  setRadio(ui.setSize, prefs.wall_size);
  ui.setAxsdb.value = prefs.axsdb_path || "";
  ui.setPublicUrl.value = prefs.public_url || "";
  ui.setHubLed.checked = prefs.hub_led !== false;
  ui.setHubRadio.value = String(prefs.hub_radio ?? 0);
  setSettingsDirty(false);
}

/** Take the server's prefs when they differ from what this page last applied. */
function applyPrefs(next) {
  if (!next) return;
  const signature = JSON.stringify(next);
  if (signature === prefsSignature) return;
  prefsSignature = signature;
  prefs = next;
  fleetView = prefs.fleet_view;
  wallSize = prefs.wall_size;
  // blank tags letter their ID at a size that depends on the tag size
  for (const glass of ui.fleetWall.querySelectorAll(".glass")) delete glass.dataset.shown;
  if (!settingsDirty) loadSettingsForm();
}

/** Save and return the server's answer, or null if it could not be reached. */
async function postPrefs(change) {
  try {
    const response = await fetch("/api/prefs", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(change),
    });
    const result = await response.json();
    if (response.ok && result.ok) {
      prefsSignature = JSON.stringify(result.prefs);
      prefs = result.prefs;
      fleetView = prefs.fleet_view;
      wallSize = prefs.wall_size;
      render(result.state);
    }
    return { ok: response.ok && result.ok, error: result.error || response.statusText };
  } catch (err) {
    return { ok: false, error: `Couldn't reach the server: ${err.message}` };
  }
}

/** A toolbar choice (layout, tag size) is a setting too: it is saved as you pick it. */
async function savePref(change) {
  const result = await postPrefs(change);
  if (!result.ok) toast(`Couldn't save that setting. ${result.error}`, "bad");
}

function settingsFromForm() {
  const out = {};
  for (const [name, [input, divisor]] of Object.entries(settingsInputs)) {
    out[name] = input.value.trim() === "" ? null : Number(input.value) * divisor;
    if (Number.isNaN(out[name])) out[name] = null;
  }
  out.fleet_view = radioValue(ui.setView);
  out.wall_size = radioValue(ui.setSize);
  out.axsdb_path = ui.setAxsdb.value.trim();
  out.public_url = ui.setPublicUrl.value.trim();
  out.hub_led = ui.setHubLed.checked;
  out.hub_radio = Number(ui.setHubRadio.value);
  return out;
}

async function submitSettings(event) {
  event.preventDefault();
  const values = settingsFromForm();
  let blank = false;
  for (const [name, [input]] of Object.entries(settingsInputs)) {
    input.classList.toggle("invalid", values[name] === null);
    blank = blank || values[name] === null;
  }
  if (blank) {
    setText(ui.settingsNote, "Fill in every number before saving.");
    return;
  }
  const result = await postPrefs(values);
  if (!result.ok) {
    setText(ui.settingsNote, `Not saved. ${result.error}.`);
    return;
  }
  loadSettingsForm();
  setText(ui.settingsNote, "Saved.");
}

async function restoreDefaults() {
  const result = await postPrefs(DEFAULT_PREFS);
  if (result.ok) {
    loadSettingsForm();
    setText(ui.settingsNote, "Defaults restored.");
  } else {
    setText(ui.settingsNote, `Not restored. ${result.error}.`);
  }
}

async function importAliases(file) {
  if (!file) return;
  let text;
  try {
    text = await file.text();
  } catch (err) {
    setText(ui.aliasesResult, `Couldn't read that file: ${err.message}`);
    return;
  }
  try {
    const payload = await postJSON("/api/aliases", { csv: text });
    const result = payload.result || {};
    render(payload.state);
    const list = result.problems || [];
    const problems = `${list.slice(0, 4).join(" ")}${list.length > 4 ? " More lines were skipped." : ""}`;
    setText(ui.aliasesResult, result.imported
      ? `Imported ${plural(result.imported, "tag")}. ${problems}`.trim()
      : `Nothing imported. ${problems || "The file had no tag rows."}`);
  } catch (err) {
    setText(ui.aliasesResult, `Couldn't import: ${err.message}`);
  }
}

function renderSettings() {
  // the form shows what the server holds until you start typing
  if (!settingsDirty) loadSettingsForm();
  const axsdb = state?.flash?.axsdb;
  if (axsdb) {
    setText(ui.setAxsdbState, axsdb.found
      ? `Found: ${axsdb.exe}${axsdb.detected ? " (the default install)" : ""}`
      : axsdb.path ? "Not found at the saved location." : "Not found in the default install or on PATH.");
    setClass(ui.setAxsdbState, axsdb.found ? "hint" : "warning");
  }
}

function render(next) {
  state = next;
  if (!state) return;
  applyPrefs(state.prefs);
  gpioUi.tab.hidden = !state.pi;                    // the GPIO tab exists only on a Pi
  if (!state.pi && settingsTab === "gpio") showSettingsTab("general");
  renderChrome();
  draw();
}

function draw() {
  if (!state) return;
  if (screen === "fleet") renderFleet();
  else if (screen === "queue") renderQueue();
  else if (screen === "logs") renderLogs();
  else if (screen === "hub") renderHub();
  else if (screen === "settings") renderSettings();
  else if (screen === "flash") renderFlash();
  else if (screen === "diagnostics" && window.renderDiag) window.renderDiag();   // diag.js
  renderInspector();
}

// ── polling ────────────────────────────────────────────────────────────────
function schedule() {
  clearTimeout(timer);
  timer = setTimeout(tick, POLL_MS);
}

// cursors as "key=epoch:seq": the server splits on "=" first (see parse_cursors)
function cursorQuery() {
  const parts = [];
  for (const [key, value] of cursorState) parts.push(`${key}=${value}`);
  return parts.join(",");
}

async function tick() {
  if (busy) {
    schedule();
    return;
  }
  busy = true;
  try {
    const data = await getJSON(`/api/poll?c=${encodeURIComponent(cursorQuery())}&e=${eventCursor}`);
    for (const [key, part] of Object.entries(data.panes || {})) {
      const previousSeq = Number((cursorState.get(key) || "0:0").split(":")[1]) || 0;
      // Cleared in the page, or the server restarted and its sequence numbers
      // started over: either way what we are showing is stale.
      if (part.reset || part.cursor < previousSeq) clearLog(key);
      if (!replayed.has(key) && part.lines.length) {
        // First attach: the server hands back its retained buffer. Say so, or a
        // reload looks like the log repeating itself.
        replayed.add(key);
        rememberLine(key, "", `# attached, replaying ${part.lines.length} retained lines`);
        const view = panes.get(key);
        if (view) appendRow(view, "", `# attached, replaying ${part.lines.length} retained lines`);
      }
      ingest(key, part.lines);
      cursorState.set(key, `${part.epoch}:${part.cursor}`);
    }
    for (const row of data.events || []) addEvent(row[0], row[1], row[2], row[3], row[4]);
    if (typeof data.event_cursor === "number") eventCursor = data.event_cursor;
    render(data.state);
  } catch (err) {
    setClass(ui.status, "status bad");
    setText(ui.status, "Can't reach the server. Retrying. Is shelfkit-server.py still running?");
  } finally {
    busy = false;
    schedule();
  }
}

async function copyLogs() {
  let text;
  try {
    const response = await fetch("/api/log", { cache: "no-store" });
    text = await response.text();
  } catch (err) {
    toast(`Couldn't read the log: ${err.message}`, "bad");
    return;
  }
  const lines = text.split("\n").length - 1;
  if (!lines) {
    toast("The log is empty, so nothing was copied");
    return;
  }
  try {
    await navigator.clipboard.writeText(text);
    toast(`Copied ${plural(lines, "line")}`);
    return;
  } catch (err) {
    /* no clipboard API on plain http from another host: fall through */
  }
  const area = document.createElement("textarea");
  area.value = text;
  area.style.position = "fixed";
  area.style.opacity = "0";
  document.body.append(area);
  area.select();
  const ok = document.execCommand("copy");
  area.remove();
  if (ok) toast(`Copied ${plural(lines, "line")}`);
  else toast("The browser blocked the copy. Use Save log instead.", "bad");
}

// ── wiring ─────────────────────────────────────────────────────────────────
ui.fleetSearch.addEventListener("input", () => {
  fleetSearch = ui.fleetSearch.value;
  draw();
});

ui.fleetFilters.addEventListener("click", (event) => {
  const button = event.target.closest("button[data-filter]");
  if (!button) return;
  fleetFilter = button.dataset.filter;
  draw();
});

ui.fleetView.addEventListener("click", (event) => {
  const button = event.target.closest("button[data-view]");
  if (!button) return;
  fleetView = button.dataset.view;
  savePref({ fleet_view: fleetView });
  draw();
});

ui.wallSize.addEventListener("click", (event) => {
  const button = event.target.closest("button[data-size]");
  if (!button) return;
  wallSize = button.dataset.size;
  savePref({ wall_size: wallSize });
  // blank tags letter their ID at a size that depends on this
  for (const glass of ui.fleetWall.querySelectorAll(".glass")) delete glass.dataset.shown;
  draw();
});

ui.fleetTable.querySelector("thead").addEventListener("click", (event) => {
  const th = event.target.closest("th[data-sort]");
  if (!th) return;
  const key = th.dataset.sort;
  fleetSort = { key, dir: fleetSort.key === key ? -fleetSort.dir : 1 };
  draw();
});

ui.fleetAll.addEventListener("change", () => {
  const rows = visibleRows();
  for (const row of rows) {
    if (ui.fleetAll.checked) picked.add(row.hex);
    else picked.delete(row.hex);
  }
  draw();
});

ui.fleetOpenHub.addEventListener("click", () => {
  const hub = hubPane();
  if (hub?.removed) addHub();
  else if (hub?.port) command(hub.key, "open", { port: hub.port, baud: hub.baud });
  else location.hash = "#hub";
});

ui.fleetForgetStale.addEventListener("click", () => {
  arm(ui.fleetForgetStale, "Press again to forget them", () => {
    forget("/api/tags/forget", { not_seen_for: prefs.forget_after_s });
  });
});

ui.bulkClear.addEventListener("click", () => {
  picked.clear();
  draw();
});
ui.bulkService.addEventListener("click", async () => {
  const hexes = [...picked];
  let queued = 0;
  for (const hex of hexes) {
    try {
      const payload = await postJSON(`/api/tags/${hex}/service`, {});
      if (payload.result?.ok) queued += 1;
      else toast(`${hex}: ${payload.result?.error || "not queued"}`, "bad");
      render(payload.state);
    } catch (err) {
      toast(`${hex}: ${err.message}`, "bad");
    }
  }
  if (queued) toast(`Queued service labels for ${plural(queued, "tag")}`);
});
ui.bulkNfc.addEventListener("click", async () => {
  const hexes = [...picked];
  let queued = 0;
  for (const hex of hexes) {
    try {
      const payload = await postJSON(`/api/tags/${hex}/nfc`, {});
      if (payload.result?.ok) queued += 1;
      else toast(`${hex}: ${payload.result?.error || "not queued"}`, "bad");
      render(payload.state);
    } catch (err) {
      toast(`${hex}: ${err.message}`, "bad");
    }
  }
  if (queued) toast(`Queued NFC links for ${plural(queued, "tag")}`);
});
ui.bulkFw.addEventListener("change", disarm);
ui.bulkFlash.addEventListener("click", () => {
  const path = ui.bulkFw.value;
  const file = tagFirmwares().find((one) => one.path === path);
  if (!file) return;
  // a tag that already reports this build would only be restarted into it again
  const rows = tagRows().filter((row) => picked.has(row.hex));
  const current = (row) => row.fw && file.build && `${row.fw.version}-${row.fw.build}` === file.build;
  const todo = rows.filter((row) => !current(row)).map((row) => row.hex);
  const skipped = rows.length - todo.length;
  if (!todo.length) {
    toast(`Every selected tag already runs ${file.build}`);
    return;
  }
  arm(ui.bulkFlash, `Press again to update ${plural(todo.length, "tag")}`, async () => {
    ui.bulkFlash.disabled = true;
    let queued = 0;
    for (const hex of todo) {
      try {
        const payload = await postJSON(`/api/tags/${hex}/flash`, { path });
        if (payload.result?.ok) queued += 1;
        else toast(`${hex}: ${payload.result?.error || "not queued"}`, "bad");
        render(payload.state);
      } catch (err) {
        toast(`${hex}: ${err.message}`, "bad");
      }
    }
    ui.bulkFlash.disabled = false;
    if (queued) {
      toast(`Firmware ${file.build || file.name} queued for ${plural(queued, "tag")}`
        + (skipped ? `, ${plural(skipped, "tag")} already on it` : "")
        + ". Each starts at its next check-in.");
    }
  });
});
ui.bulkForget.addEventListener("click", () => {
  arm(ui.bulkForget, `Press again to forget ${plural(picked.size, "tag")}`, async () => {
    const addrs = [...picked];
    if (addrs.length && await forget("/api/tags/forget", { addrs })) {
      picked.clear();
      draw();
    }
  });
});

ui.queueCancel.addEventListener("click", async () => {
  try {
    const payload = await postJSON("/api/queue/cancel", {});
    render(payload.state);
    const count = payload.result?.cancelled || 0;
    toast(count ? `Cancelled ${plural(count, "command")}` : "Stopping the running command");
  } catch (err) {
    toast(`Couldn't cancel: ${err.message}`, "bad");
  }
});

ui.logsTag.addEventListener("change", draw);
ui.logsEvent.addEventListener("change", draw);
ui.logsSync.addEventListener("change", draw);
ui.copyLogs.addEventListener("click", copyLogs);
ui.hubsAll.addEventListener("click", () => pickHubsView("all"));
ui.hubsConsole.addEventListener("click", () => pickHubsView(state?.hub || "all", "console"));
ui.hubsAdd.addEventListener("click", addHub);
ui.hubPort.addEventListener("click", changePort);
ui.hubRename.addEventListener("click", renameHub);
ui.hubRemove.addEventListener("click", () => {
  const pane = (state?.panes || []).find((item) => item.key === hubsView);
  if (!pane) return;
  arm(ui.hubRemove, `Press again to remove ${portText(pane.port) || "it"}`, () => removePane(pane));
});
ui.hubTabs.addEventListener("click", (event) => {
  const tab = event.target.closest("[data-tab]");
  if (tab) pickHubsView(hubsView, tab.dataset.tab);
});
ui.settingsTabs.addEventListener("keydown", (event) => {
  const keys = { ArrowDown: 1, ArrowUp: -1, Home: "first", End: "last" };
  if (!(event.key in keys)) return;
  const tabs = [...ui.settingsTabs.querySelectorAll("[data-tab]")].filter((tab) => !tab.hidden);
  const at = tabs.indexOf(document.activeElement);
  if (at < 0) return;
  event.preventDefault();
  const step = keys[event.key];
  const next = step === "first" ? 0 : step === "last" ? tabs.length - 1 : (at + step + tabs.length) % tabs.length;
  showSettingsTab(tabs[next].dataset.tab);
  tabs[next].focus();
});
ui.settingsTabs.addEventListener("click", (event) => {
  const tab = event.target.closest("[data-tab]");
  if (tab) showSettingsTab(tab.dataset.tab);
});
// a link that opens one hub tab, e.g. Settings > The hub's panel
document.addEventListener("click", (event) => {
  const link = event.target.closest("a[data-hub-tab]");
  if (!link) return;
  event.preventDefault();
  pickHubsView(state?.hub || "all", link.dataset.hubTab);
});

for (const input of [ui.displayEnabled, ui.displayAlias, ui.displayTitle, ui.displayTimeout, ui.displayInterval,
                     ui.displayStats, ui.displayStatsInterval, ui.displayRotate]) {
  input.addEventListener("change", () => saveDisplay());
}
ui.displayRefresh.addEventListener("click", async () => {
  await saveDisplay({ refresh: true });
  toast("The hub's panel redraws next");
});

ui.settingsForm.addEventListener("submit", submitSettings);
ui.settingsForm.addEventListener("input", () => {
  setSettingsDirty(true);
  setText(ui.settingsNote, "");
});
ui.settingsReset.addEventListener("click", restoreDefaults);
ui.aliasesImport.addEventListener("click", () => ui.aliasesFile.click());
ui.aliasesFile.addEventListener("change", async () => {
  await importAliases(ui.aliasesFile.files[0]);
  ui.aliasesFile.value = "";
});

ui.flashForm.addEventListener("submit", startFlash);
ui.flashMethod.addEventListener("change", () => {
  flashMethod = radioValue(ui.flashMethod) || "debugger";
  ui.flashFile.value = preferredFile(flashMethod) || ui.flashFile.value;
  disarm();
  draw();
});
for (const control of [ui.flashFile, ui.flashPane, ui.flashPartial]) {
  control.addEventListener("change", () => {
    disarm();
    draw();
  });
}
ui.flashCancel.addEventListener("click", async () => {
  try {
    const result = await postJSON("/api/flash/cancel", {});
    if (result.state) render(result.state);
    toast(result.ok ? "Stopping the flash. The chip may be left half-programmed." : result.error, result.ok ? null : "bad");
  } catch (err) {
    toast(`Couldn't stop the flash: ${err.message}`, "bad");
  }
});

ui.inspectorClose.addEventListener("click", closeInspector);
ui.inspectorForm.addEventListener("submit", saveInspector);
ui.inspectorForm.addEventListener("input", () => setFormDirty(true));
ui.inspectorInterval.addEventListener("change", () => {
  if (!inspected) return;
  const seconds = Number(ui.inspectorInterval.value);
  ui.inspectorInterval.blur();        // let the next render show the queued value
  queueCommand(inspected, "interval", { seconds },
    `Ping interval for ${inspected} queued: ${minutesText(seconds)}, from its next check-in`,
    ui.inspectorInterval);
});
ui.inspectorRail.addEventListener("change", () => {
  if (!inspected) return;
  const mode = ui.inspectorRail.value;
  ui.inspectorRail.blur();            // let the next render show the queued value
  queueCommand(inspected, "rail", { mode },
    mode === "off"
      ? `Battery saver queued for ${inspected}: the tag restarts into it at its next check-in`
      : `NFC tap queued for ${inspected}: the tag restarts into it at its next check-in`,
    ui.inspectorRail);
});
ui.inspectorRadio.addEventListener("change", () => {
  if (!inspected) return;
  const profile = Number(ui.inspectorRadio.value);
  ui.inspectorRadio.blur();
  queueCommand(inspected, "radio", { profile },
    `Radio profile ${profile} queued for ${inspected}: it restarts into it at its next check-in`,
    ui.inspectorRadio);
});
ui.inspectorMulticast.addEventListener("click", async () => {
  if (!ui.inspectorFw.value) return;
  const tags = (state?.tags || []).map(([addr]) => hex4(addr));
  ui.inspectorMulticast.disabled = true;
  try {
    const payload = await postJSON("/api/firmware/multicast", { tags, path: ui.inspectorFw.value });
    render(payload.state);
    const r = payload.result || {};
    if (r.ok) {
      toast(`Multicast to ${r.targets.length} tag(s): broadcast in ${r.start_in_s} s`
        + (r.skipped.length ? `, ${r.skipped.length} skipped (older firmware)` : ""));
    } else {
      toast(r.error || "Multicast refused", "bad");
    }
  } catch (err) {
    toast(`Couldn't start the multicast: ${err.message}`, "bad");
  } finally {
    ui.inspectorMulticast.disabled = false;
  }
});
ui.setRadioMove.addEventListener("click", async () => {
  const profile = Number(ui.setHubRadio.value);
  ui.setRadioMove.disabled = true;
  try {
    const payload = await postJSON("/api/radio/move", { profile });
    render(payload.state);
    const r = payload.result || {};
    setText(ui.setRadioNote, `Profile ${profile} queued for ${r.queued.length} tag(s)`
      + (r.skipped.length ? `; not for ${r.skipped.join(", ")} (older firmware)` : "")
      + ". Save the hub setting once they have checked in.");
  } catch (err) {
    toast(`Couldn't queue the profile: ${err.message}`, "bad");
  } finally {
    ui.setRadioMove.disabled = false;
  }
});
ui.inspectorNfc.addEventListener("click", () => {
  if (inspected) {
    queueCommand(inspected, "nfc", {},
      `NFC link queued for ${inspected}: written at its next check-in, then read back`,
      ui.inspectorNfc);
  }
});
ui.inspectorService.addEventListener("click", () => {
  if (inspected) {
    queueCommand(inspected, "service", {}, `Service label queued for ${inspected}`, ui.inspectorService);
  }
});
ui.inspectorAssign.addEventListener("click", async () => {
  if (!inspected) return;
  const ok = await queueCommand(inspected, "assign", { id: ui.inspectorNewId.value.trim() },
    `ID change queued for ${inspected}`, ui.inspectorAssign);
  if (ok) ui.inspectorNewId.value = "";
});
ui.inspectorFlash.addEventListener("click", () => {
  if (inspected && ui.inspectorFw.value) {
    queueCommand(inspected, "flash", { path: ui.inspectorFw.value },
      `Firmware queued for ${inspected}`, ui.inspectorFlash);
  }
});
ui.inspectorRead.addEventListener("click", () => {
  if (inspected) {
    // 0x3000 = update header + identity record + reserved sector: all metadata
    queueCommand(inspected, "read", { start: 0, length: 0x3000 },
      `Flash read queued for ${inspected}`, ui.inspectorRead);
  }
});
ui.inspectorForget.addEventListener("click", () => {
  arm(ui.inspectorForget, "Press again to forget", () => {
    if (inspected) forget(`/api/tags/${inspected}/forget`, {});
  });
});
ui.inspectorWipe.addEventListener("click", () => {
  arm(ui.inspectorWipe, "Press again to erase", () => {
    if (inspected) {
      queueCommand(inspected, "wipe", {}, `Factory reset queued for ${inspected}`, ui.inspectorWipe);
    }
  });
});

document.addEventListener("keydown", (event) => {
  if (event.key === "Escape" && inspected) closeInspector();
});

async function boot() {
  applyTheme(currentTheme(), false);   // label the button for the theme already applied
  showSettingsTab(settingsTab);
  while (!state) {
    try {
      state = await getJSON("/api/state");
    } catch (err) {
      setClass(ui.status, "status bad");
      setText(ui.status, "Can't reach the server. Is shelfkit-server.py running?");
      await new Promise((resolve) => setTimeout(resolve, 1000));
    }
  }
  for (const pane of state.panes) cursorState.set(pane.key, `${pane.epoch}:0`);
  applyPrefs(state.prefs);             // the first draw already uses the saved tag size etc.
  renderChrome();
  show(location.hash.slice(1) || "fleet");
  schedule();
}

boot();


// ── battery voltage history (inspector) ───────────────────────────────────────
// since: where the current measurement starts (the newest archive, 0 = first reading);
// viewing: the archived measurement on the chart instead of live readings, or null
const vhist = { tag: null, seq: 0, since: null, viewing: null, runs: [], installs: [] };
const vui = {
  range: $("vhist-range"), custom: $("vhist-custom"), from: $("vhist-from"),
  to: $("vhist-to"), chart: $("vhist-chart"), stats: $("vhist-stats"),
  viewingBox: $("vhist-viewing"), viewingText: $("vhist-viewing-text"), back: $("vhist-back"),
  sinceText: $("vhist-since"), reason: $("vhist-reason"), note: $("vhist-note"),
  archive: $("vhist-archive-btn"), msg: $("vhist-archive-msg"), runs: $("vhist-runs"),
  runsBox: $("vhist-runs-box"), runsCount: $("vhist-runs-count"),
};

const POWER_REASON_TEXT = { battery: "New battery", firmware: "New firmware", other: "Other" };

function validVoltageRange(lo, hi) {
  return Number.isFinite(lo) && Number.isFinite(hi) && lo >= 0 && hi <= 10 && hi >= lo + 0.001;
}

const savedVoltageRange = stored("voltage.scale", "").split(",");
let voltageRange = savedVoltageRange.length === 2
  && savedVoltageRange.every((value) => value.trim() !== "")
  && validVoltageRange(Number(savedVoltageRange[0]), Number(savedVoltageRange[1]))
  ? savedVoltageRange.map(Number) : null;
const voltageScaleForm = $("diag-voltage-scale");
const voltageScaleButton = $("diag-yrange");

function syncVoltageScaleForm() {
  voltageScaleForm.elements.min.value = voltageRange ? voltageRange[0] : "";
  voltageScaleForm.elements.max.value = voltageRange ? voltageRange[1] : "";
  voltageScaleForm.querySelector(".voltage-error").textContent = "";
  if (voltageScaleButton) {
    voltageScaleButton.textContent = voltageRange
      ? `Y range: ${voltageRange[0]}–${voltageRange[1]} V` : "Y range: auto";
  }
}

/** The Y range button opens the min/max form under it; Escape or a click elsewhere closes it. */
function showVoltageScale(open) {
  voltageScaleForm.hidden = !open;
  voltageScaleButton.setAttribute("aria-expanded", open ? "true" : "false");
  if (open) {
    syncVoltageScaleForm();
    voltageScaleForm.elements.min.focus();
  }
}

if (voltageScaleButton) {
  voltageScaleButton.addEventListener("click", () => showVoltageScale(voltageScaleForm.hidden));
  voltageScaleForm.addEventListener("keydown", (event) => {
    if (event.key !== "Escape") return;
    showVoltageScale(false);
    voltageScaleButton.focus();
  });
  document.addEventListener("pointerdown", (event) => {
    if (!voltageScaleForm.hidden && !event.target.closest(".yrange")) showVoltageScale(false);
  });
}

function setVoltageRange(range) {
  voltageRange = range;
  store("voltage.scale", range ? range.join(",") : "auto");
  syncVoltageScaleForm();
  if (window.drawDiagPlot) window.drawDiagPlot();
}

voltageScaleForm.addEventListener("submit", (event) => {
  event.preventDefault();
  const min = voltageScaleForm.elements.min.value, max = voltageScaleForm.elements.max.value;
  const lo = Number(min), hi = Number(max);
  if (!min || !max || !validVoltageRange(lo, hi)) {
    voltageScaleForm.querySelector(".voltage-error").textContent =
      "Enter 0–10 V with max at least 0.001 V above min.";
    return;
  }
  setVoltageRange([lo, hi]);
  if (voltageScaleButton) showVoltageScale(false);
});
voltageScaleForm.querySelector(".voltage-auto").addEventListener("click", () => {
  setVoltageRange(null);
  if (voltageScaleButton) showVoltageScale(false);
});
syncVoltageScaleForm();

function voltagePlotGroup(svg, id, L, T, width, height) {
  const defs = svgEl("defs");
  const clip = svgEl("clipPath", { id });
  clip.append(svgEl("rect", { x: L, y: T, width, height }));
  defs.append(clip);
  const group = svgEl("g", { "clip-path": `url(#${id})` });
  svg.append(defs, group);
  return group;
}

function fmtWhen(sec) {
  return new Date(sec * 1000).toLocaleString(undefined, {
    day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
}

// After an update the cell sags (0.15-0.3 V after the flash writes) and takes 10-20 min to
// recover; a period that starts right at the install would show a rising voltage.
const FW_SETTLE_S = 1800;

/** Start of "This firmware": 30 min after the current firmware first reported (installs:
 * [at, version, previous] from /api/power-runs), or the install itself while it is newer. */
function firmwareSince(installs, now) {
  const last = installs?.[installs.length - 1];
  if (!last) return 0;
  return now - last[0] > FW_SETTLE_S ? last[0] + FW_SETTLE_S : last[0];
}

function vhistWindow() {
  const now = Date.now() / 1000;
  if (vui.range.value === "run") return [vhist.since || 0, now];
  if (vui.range.value === "fw") return [firmwareSince(vhist.installs, now), now];
  if (vui.range.value === "custom") {
    const since = vui.from.value ? new Date(vui.from.value).getTime() / 1000 : now - 7 * 86400;
    const until = vui.to.value ? new Date(vui.to.value).getTime() / 1000 : now;
    return [since, until];
  }
  const days = Number(vui.range.value);
  return [days ? now - days * 86400 : 0, now];
}

function svgEl(name, attrs, text) {
  const node = document.createElementNS("http://www.w3.org/2000/svg", name);
  for (const [key, value] of Object.entries(attrs || {})) node.setAttribute(key, value);
  if (text != null) node.textContent = text;
  return node;
}

function fmtTime(sec, spanSec) {
  const d = new Date(sec * 1000);
  if (spanSec <= 2 * 86400) {
    return d.toLocaleTimeString(undefined, { hour: "2-digit", minute: "2-digit" });
  }
  return d.toLocaleDateString(undefined, { day: "numeric", month: "short" });
}

function drawVoltage(data) {
  const svg = vui.chart;
  svg.replaceChildren();
  const W = 360, H = 170, L = 34, R = 8, T = 8, B = 22;
  const pts = data.points || [];
  if (!pts.length) {
    svg.append(svgEl("text", { x: W / 2, y: H / 2, "text-anchor": "middle" },
      "No readings in this period"));
    return;
  }
  const t0 = pts[0][0];
  const t1 = Math.max(pts[pts.length - 1][0], t0 + 1);
  let lo = Math.min(...pts.map((p) => p[1]));
  let hi = Math.max(...pts.map((p) => p[1]));
  const low = prefs.low_battery_v;
  lo = Math.min(lo, low) - 0.02;
  hi = Math.max(hi, lo + 0.1) + 0.02;
  const x = (t) => L + ((t - t0) / (t1 - t0)) * (W - L - R);
  const y = (v) => T + (1 - (v - lo) / (hi - lo)) * (H - T - B);

  for (let i = 0; i <= 4; i++) {
    const v = lo + ((hi - lo) * i) / 4;
    svg.append(svgEl("line", { class: "grid-line", x1: L, x2: W - R, y1: y(v), y2: y(v) }));
    svg.append(svgEl("text", { x: L - 4, y: y(v) + 3, "text-anchor": "end" }, v.toFixed(2)));
  }
  for (let i = 0; i <= 3; i++) {
    const t = t0 + ((t1 - t0) * i) / 3;
    const anchor = i === 0 ? "start" : i === 3 ? "end" : "middle";
    svg.append(svgEl("text", { x: x(t), y: H - 7, "text-anchor": anchor }, fmtTime(t, t1 - t0)));
  }
  if (low >= lo && low <= hi) {
    svg.append(svgEl("line", { class: "low-line", x1: L, x2: W - R, y1: y(low), y2: y(low) }));
  }
  const series = voltagePlotGroup(svg, "vhist-clip", L, T, W - L - R, H - T - B);
  series.append(svgEl("polyline", { class: "series",
    points: pts.map((p) => `${x(p[0]).toFixed(1)},${y(p[1]).toFixed(1)}`).join(" ") }));
  if (pts.length <= 150) {
    for (const p of pts) series.append(svgEl("circle", { class: "dots", cx: x(p[0]), cy: y(p[1]), r: 1.4 }));
  }
}

function drawVoltageStats(data) {
  const s = data.stats;
  vui.stats.replaceChildren();
  if (!s) return;
  const span = s.span_h >= 48 ? `${(s.span_h / 24).toFixed(1)} days` : `${s.span_h.toFixed(1)} h`;
  const sign = s.drain_net_mv >= 0 ? "−" : "+";
  const rows = [
    ["Readings", `${data.count} over ${span}`],
    ["From → to", `${s.first_v.toFixed(3)} V → ${s.last_v.toFixed(3)} V`],
    ["Min / max", `${s.min_v.toFixed(3)} / ${s.max_v.toFixed(3)} V`],
    ["Average drain", s.drain_mv_per_day == null ? "Needs two readings further apart"
      : `${s.drain_mv_per_day.toFixed(1)} mV per day (trend line)`],
    ["Net change", `${sign}${Math.abs(s.drain_net_mv).toFixed(0)} mV`],
    ["Current (rough)", s.drain_ua_estimate == null
      ? "Needs 1 h of readings and a falling voltage"
      : `about ${s.drain_ua_estimate} µA, from the CR2450 curve`],
  ];
  for (const [k, v] of rows) vui.stats.append(el("dt", null, k), el("dd", null, v));
}

function drawRuns() {
  vui.runs.replaceChildren();
  vui.runsCount.textContent = vhist.runs.length ? `(${vhist.runs.length})` : "(none)";
  vui.sinceText.textContent = vhist.since
    ? `This measurement started ${fmtWhen(vhist.since)}, at the last archive.`
    : "This measurement covers every reading so far (nothing archived yet).";
  if (!vhist.runs.length) {
    vui.runs.append(el("li", "empty", "None yet."));
    return;
  }
  for (const run of vhist.runs) {
    const s = run.stats || {};
    const item = el("li");
    const open = el("button", "run-open");
    open.type = "button";
    open.setAttribute("aria-pressed", String(vhist.viewing === run.id));
    open.append(
      el("span", null, `${POWER_REASON_TEXT[run.reason] || run.reason} · `
        + `${fmtWhen(run.started_at)} → ${fmtWhen(run.ended_at)}`),
      el("span", "run-sub", [
        run.fw ? `fw ${run.fw}` : "fw not reported",
        s.drain_mv_per_day != null ? `${s.drain_mv_per_day.toFixed(1)} mV/day` : null,
        s.drain_ua_estimate != null ? `~${s.drain_ua_estimate} µA` : null,
        s.first_v != null ? `${s.first_v.toFixed(2)} → ${s.last_v.toFixed(2)} V` : null,
        run.note || null,
      ].filter(Boolean).join(" · ")),
    );
    open.addEventListener("click", () => showRun(run.id));
    const del = el("button", null, "Delete");
    del.type = "button";
    del.addEventListener("click", () => deleteRun(run));
    item.append(open, del);
    vui.runs.append(item);
  }
}

function setViewing(run) {
  vhist.viewing = run ? run.id : null;
  vui.viewingBox.hidden = !run;
  vui.range.disabled = Boolean(run);
  if (run) {
    vui.viewingText.textContent = `Archived: ${POWER_REASON_TEXT[run.reason] || run.reason}, `
      + `${fmtWhen(run.started_at)} → ${fmtWhen(run.ended_at)}`
      + (run.fw ? `, fw ${run.fw}` : "");
  }
}

async function showRun(id) {
  const mine = ++vhist.seq;
  try {
    const response = await fetch(`/api/power-runs?id=${id}`);
    const run = await response.json();
    if (mine !== vhist.seq || run.error || run.hex_id !== inspected) return;
    setViewing(run);
    const points = run.points || [];
    drawVoltage({ points });
    drawVoltageStats({ count: (run.stats && run.stats.count) || points.length, stats: run.stats });
    drawRuns();
  } catch (error) {
    vui.msg.textContent = `Could not load that measurement: ${error.message}`;
  }
}

async function deleteRun(run) {
  if (!confirm(`Delete the archived measurement of ${fmtWhen(run.started_at)} → `
      + `${fmtWhen(run.ended_at)}? Its readings stay in the voltage history.`)) return;
  try {
    const result = await postJSON("/api/power-runs/delete", { id: run.id });
    if (vhist.viewing === run.id) setViewing(null);
    vhist.runs = result.runs || [];
    vhist.since = result.current_since || 0;
    refreshVoltage();
  } catch (error) {
    vui.msg.textContent = `Not deleted: ${error.message}`;
  }
}

async function archiveMeasurement() {
  if (!inspected) return;
  const reason = vui.reason.value;
  if (!confirm(`Archive ${inspected}'s current measurement (${POWER_REASON_TEXT[reason]}) `
      + "and start a new one from now?")) return;
  vui.archive.disabled = true;
  vui.msg.textContent = "";
  try {
    const response = await fetch("/api/power-runs", {
      method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ tag: inspected, reason, note: vui.note.value }),
    });
    const result = await response.json();
    if (!result.ok) {
      vui.msg.textContent = `Not archived: ${result.error}`;
      return;
    }
    vui.note.value = "";
    vhist.runs = result.runs || [];
    vhist.since = result.current_since || 0;
    vui.msg.textContent = "Archived. A new measurement starts now.";
    setViewing(null);
    vui.range.value = "run";
    vui.custom.hidden = true;
    refreshVoltage();
  } catch (error) {
    vui.msg.textContent = `Not archived: ${error.message}`;
  } finally {
    vui.archive.disabled = false;
  }
}

async function refreshVoltage() {
  if (!inspected || !$("vhist-box").open) return;
  const mine = ++vhist.seq;           // only the newest request may draw
  try {
    const runsResponse = await fetch(`/api/power-runs?tag=${inspected}`);
    const runs = await runsResponse.json();
    if (mine !== vhist.seq || runs.error || runs.hex_id !== inspected) return;
    vhist.runs = runs.runs || [];
    vhist.since = runs.current_since || 0;
    vhist.installs = runs.installs || [];
    drawRuns();
    if (vhist.viewing != null) return;  // an archived measurement is on the chart
    const [since, until] = vhistWindow();
    const response = await fetch(`/api/voltage?tag=${inspected}&since=${since}&until=${until}`);
    const data = await response.json();
    if (mine !== vhist.seq || data.error || data.hex_id !== inspected) return;
    drawVoltage(data);
    drawVoltageStats(data);
  } catch (error) {
    /* the next refresh tries again */
  }
}

// The section folds like the tools below it; the choice is remembered in this browser, and
// nothing is fetched for it while it is closed.
const vhistBox = $("vhist-box");
vhistBox.open = stored("vhist.open", "1") === "1";
vhistBox.addEventListener("toggle", () => {
  store("vhist.open", vhistBox.open ? "1" : "0");
  if (vhistBox.open) refreshVoltage();
});
// The archived measurements are folded away unless this browser opened them last time.
vui.runsBox.open = stored("vhist.runs.open", "0") === "1";
vui.runsBox.addEventListener("toggle", () => {
  store("vhist.runs.open", vui.runsBox.open ? "1" : "0");
});

vui.archive.addEventListener("click", archiveMeasurement);
vui.back.addEventListener("click", () => {
  setViewing(null);
  refreshVoltage();
});

vui.range.addEventListener("change", () => {
  vui.custom.hidden = vui.range.value !== "custom";
  refreshVoltage();
});
vui.from.addEventListener("change", refreshVoltage);
vui.to.addEventListener("change", refreshVoltage);
setInterval(() => {
  if (inspected && !ui.inspector.hidden) {
    vhist.tag = inspected;
    refreshVoltage();
  }
}, 30000);
