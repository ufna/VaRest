// The cover: progress, the start-up steps, errors, the log download. A classic script: its top-level names are shared with the
// page's other scripts, which index.html loads in order (wasm-harness, wasm-compat, wasm-play, wasm-loader).
// The game starts by itself and the cover lifts when the engine says the game is ready. The loader reports each step (ueSteps),
// the bar never moves back, and the last step (the engine loading the startup level) eases towards the end until the ready
// signal. Sound waits for the first click or key; the key hint (ue-hint) stays at the top left while playing.
//
// The ready signal: the engine's page bridge (WasmPage module) dispatches 'ue-ready' and prints
// 'UE_RUN READY'. Older names count too, for one release: the events 'ue-site-ready' and 'ue-interactive', and the log lines
// 'LOADING_READY' (wasm-loader.js print). A build whose log reaches the page lifts the cover on the line
// (an event sent from the game thread can run ahead of the frame that shows the level); one that prints nothing lifts it on the
// event.

// (?harness=1 counts only on a Development page or a harness run: index.html ueHarnessRun)
const harness = ueHarnessRun;
const cover = $('cover');
const hint = $('hint');
const startOnClick = pageMeta('ue-start', 'auto') === 'click' && !harness;
if (harness) cover.hidden = true;
let failed = false;
// The game's Workers: every Worker made from here on (the engine's pthreads and I/O worker, which the browser main thread
// makes, and the page's prewarm workers) and those not yet terminated, so a fatal stop can end them (stopGame). The memory
// recorder (wasm-memory.js) reads the counts
const ueWorkers = (() => {
  const live = new Set();
  const workers = { made: 0, live, stopped: false, get alive() { return live.size; } };
  const Native = window.Worker;
  if (!Native) return workers;
  window.Worker = function (url, options) {
    const worker = new Native(url, options);
    workers.made++;
    live.add(worker);
    const terminate = worker.terminate ? worker.terminate.bind(worker) : null;
    worker.terminate = () => { live.delete(worker); if (terminate) terminate(); };
    if (workers.stopped) worker.terminate();   // a thread the engine asked for before the stop
    return worker;
  };
  window.Worker.prototype = Native.prototype;
  return workers;
})();
window.ueWorkers = ueWorkers;
// The cover's state, forward only, on every load path (cached, uncached, reload, hard reload):
//   loading (page, browser check, download) -> engine (script and runtime) -> level (the startup level, warm-up)
//   -> ready (the engine's ready signal) -> [click (ue-start=click)] -> lifted;   failed and ended (the end card) from any state.
// Each change is a 'PAGE COVER <state> <ms>' line and body[data-cover], so harnesses and tests read one sequence
const coverStates = ['loading', 'engine', 'level', 'ready', 'click', 'lifted'];
let coverState = 'loading';
let engineRan = false;   // the cover got past 'loading' (failed aside): the engine started, so it wrote a log, in OPFS or in memory
let stoppedAt = 0;       // Date.now() when the engine exited (gameEnded) or stopGame ended its Workers, the earlier (0: running)
const markEngineDone = () => { if (!stoppedAt) stoppedAt = Date.now(); };
function coverTo(state) {
  if (coverState === 'failed' || coverState === 'ended') return;
  const terminal = state === 'failed' || state === 'ended';
  if (!terminal && coverStates.indexOf(state) <= coverStates.indexOf(coverState)) return;   // never back
  coverState = state;
  if (state !== 'loading' && state !== 'failed') engineRan = true;
  document.body.dataset.cover = state;
  console.log('PAGE COVER ' + state + ' ' + Math.round(performance.now()));
}
let shown = 0;
let lifted = false;
let ready = false;
// The start-up download (wasm-loader.js: stage 'download' for each byte count from the data cache, 'downloaded' for the last)
// runs while the engine script loads and the engine module compiles. Until the engine is up (siteStarted) or the bytes are in,
// the bar and the line follow the download, and a later stage's report waits: its line shows then, its value is dropped (the
// level eases on from where the download left the bar; kept when no count came at all). After that a count moves the bar only. The engine's first report
// (0.76) came 2 s into a cold load, the bar kept that maximum for the whole download, and the line switched between the byte
// count and the level's seconds (UE-410987)
let download = 'none';   // 'active' while the counts hold the line, then 'over'
let counted = false;
let waiting = null;
function progress(text, fraction, stage) {
  if (lifted || ready) return;   // the game is ready; later reports (a late file) leave the cover's last line alone
  if (stage === 'download' || stage === 'downloaded') {
    if (download === 'over') { progressBar(fraction); return; }
    download = 'active';
    counted = counted || stage === 'downloaded' || fraction > 0.05;
    progressShow(text, fraction);
    if (stage === 'downloaded') downloadOver();
    return;
  }
  if (download === 'active') { waiting = { text, fraction }; return; }
  progressShow(text, fraction);
}
function progressShow(text, fraction) {
  $('progress-text').textContent = T(text);
  progressBar(fraction);
}
function progressBar(fraction) {
  if (fraction === undefined) return;
  shown = Math.max(shown, Math.min(1, fraction));
  $('bar').style.width = (shown * 100).toFixed(1) + '%';
  const pb = $('progressbar'); if (pb && pb.setAttribute) pb.setAttribute('aria-valuenow', String(Math.round(shown * 100)));
}
function downloadOver() {
  if (download === 'active' && waiting) progressShow(waiting.text, counted ? undefined : waiting.fraction);
  download = 'over';
  waiting = null;
}
// A stop that is this browser, GPU, device or site rather than a fault of the game (stop: 'browser', 'gpu', 'device', 'site' or 'file'; the compat
// check's stops pass one): the card takes the cover's middle under a plain headline with the reason in large type, so a player
// does not read it as the game breaking. No cross-origin isolation is the site's stop (the host's setup, in any browser and on
// any device: UE-411132); a page opened from disk (file://) is the 'file' stop, whose fix is to serve it (UE-411308). A browser
// the advice line would send to Chrome (not on iOS, where every browser is WebKit, and not when the project turned the advice
// off) also gets a button that copies the page's link and a link to Chrome
const unsupportedTitles = {
  browser: "%s can't run in this browser",
  gpu: "%s can't run on this GPU",
  device: "%s can't run on this device",
  site: "%s can't run on this site",
  file: "%s can't run from a file on disk",
};
// A GPU stop with no adapter (UE-411854): the headline names the browser's hardware acceleration rather than the GPU, by what
// the compat check's WebGL probe saw (software rendering: off; no WebGL or a hidden renderer: maybe off). A WebGL that names a
// GPU, and every other GPU stop (no BC textures, low limits), keep the GPU headline
const accelerationTitles = {
  software: "%s needs the browser's hardware acceleration",
  none: "%s can't use the GPU in this browser",
  unknown: "%s can't use the GPU in this browser",
};
// No adapter after a lost device in this tab (UE-415108: Chrome blocks a site's WebGPU after repeated GPU failures): the
// headline says the browser stopped giving the page its GPU, whatever the WebGL probe saw
const blockedTitle = 'The browser stopped giving %s a GPU';
function showUnsupported(stop) {
  cover.classList.add('unsupported');
  const title = $('cover-title');
  const error = $('error');
  if (title && error && typeof title.after === 'function') title.after(error);
  const who = window.ueCompat && window.ueCompat.browser ? window.ueCompat.browser() : { name: '', os: '' };
  const game = document.title && !document.title.includes('%') ? document.title : 'The game';
  // (on iOS the fix is the device or its system, never another browser)
  const kind = stop === 'browser' && who.os === 'iOS' ? 'device' : stop;
  const seen = kind === 'gpu' && window.ueCompat && window.ueCompat.noAdapter ? window.ueCompat.noAdapter() : null;
  $('error-title').textContent = T((seen && seen.lost ? blockedTitle : seen && accelerationTitles[seen.rendering]) || unsupportedTitles[kind]).replace('%s', game);
  console.log('PAGE UNSUPPORTED ' + kind + ' ' + (who.name || '?') + ' ' + (who.version || '') + ' ' + (who.os || ''));
  // every card that says the game cannot run in this browser, on this GPU or on this device offers the project's native build
  // (UE-416441); the site's and the file's stops are the host's to fix, not the player's
  if (kind === 'browser' || kind === 'gpu' || kind === 'device') nativeBuildLink();
  const policy = (window.ueCompat && window.ueCompat.policy) || {};
  if (who.name === 'Chrome' || who.os === 'iOS' || policy.browserAdvice || stop === 'site' || stop === 'file') return;
  const copy = $('error-copy');
  copy.addEventListener('click', async () => {
    const link = location.href;
    try { await navigator.clipboard.writeText(link); copy.textContent = T('Copied: paste it into Chrome'); } catch (e) { copy.textContent = link; }
  });
  $('error-fix').hidden = false;
}
// The native build's link on a can't-run card (setting NativeBuildUrl, <meta name="ue-native-build" content="<url>">,
// UE-416441): a real link under the card's text, only for an absolute http or https URL (anything else, javascript: or a
// relative path included, adds nothing, as an empty setting does: the card's text stays as it is). It opens in a new tab
// (rel noopener, as the card's Get Chrome link, and noreferrer): a page inside a portal's frame would otherwise load the store or download page
// in that frame, which such pages refuse to be shown in, and the card keeps its reason and its log download. Built here rather
// than in index.html, so a project's own template without it gets it too; its text goes through the page strings (T)
function nativeBuildUrl() {
  const value = String(pageMeta('ue-native-build') || '').trim();
  // (an unfilled template placeholder, %NAME%, is no URL; a percent-escape such as %20 is part of a valid one)
  if (!value || /%(?![0-9A-Fa-f]{2})/.test(value)) return '';
  try {
    const url = new URL(value);
    return url.protocol === 'https:' || url.protocol === 'http:' ? url.href : '';
  } catch (e) { return ''; }
}
function nativeBuildLink() {
  const href = nativeBuildUrl();
  const text = $('error-text');
  if (!href || !text || $('error-native')) return;
  const row = document.createElement('div');
  row.className = 'row';
  row.id = 'error-native';
  const a = document.createElement('a');
  a.id = 'error-native-link';
  a.className = 'button primary';
  a.href = href;
  a.target = '_blank';
  // noreferrer: the game page's address (and any query it carries) is not sent to the download or store page
  a.rel = 'noopener noreferrer';
  a.referrerPolicy = 'no-referrer';
  a.textContent = T('Get the downloadable version');
  row.appendChild(a);
  text.after(row);
  let origin = '';
  try { origin = new URL(href).origin; } catch (e) { /* checked above */ }
  console.log('PAGE NATIVE_BUILD link ' + origin);
}
function fail(message, stop) {
  if (failed || recovering) return;
  // a page opened from disk is a setup stop whatever its text holds (a project named OOM puts "OOM" in the launcher name); a
  // stop the page names (this browser, GPU, device or site) keeps its card whatever the browser's text in it says (a refused
  // WebGPU adapter's "out of memory" is the GPU's, not the game's memory)
  const kind = stop === 'file' ? null : classifyLine(String(message)) || (stop ? null : abortKind(String(message)));
  if (kind) { failKind(kind, String(message)); return; }
  // (a stop's own card wins: a page opened from disk fails its fetches too)
  if (!stop && networkLost(String(message))) {
    // (the page's error event too, as for every page failure below)
    window.dispatchEvent(new CustomEvent('ue-error', { detail: { kind: 'network', message: String(message) } }));
    failKind('network', String(message));
    return;
  }
  // no cross-origin isolation (the compat check's test) is the site's to fix, on every browser and device
  if (stop === 'browser' && window.ueCompat && window.ueCompat.failed && window.ueCompat.failed() === 'cross_origin_isolated') stop = 'site';
  // on iOS the fix is the device or its system, never another browser: a browser stop there is a device stop in the
  // UE_RUN ERROR line and the report as well as on the card
  if (stop === 'browser' && window.ueCompat && window.ueCompat.browser && window.ueCompat.browser().os === 'iOS') stop = 'device';
  // a stop of the game itself (not this browser, GPU, device or site) leads with a missing or cut-short file, or the engine's
  // fatal error line for an abort (stopLead)
  const lead = unsupportedTitles[stop] ? null : stopLead('page', String(message));
  const detail = { kind: 'page', message: String(message), ...(unsupportedTitles[stop] ? { stop } : {}), ...(lead && lead.file ? { file: lead.file } : {}) };
  console.log('UE_RUN ERROR ' + JSON.stringify(detail));
  window.dispatchEvent(new CustomEvent('ue-error', { detail }));
  if (unsupportedTitles[stop]) showUnsupported(stop);
  failQuiet(lead ? lead.text + '\n\n' + message : message);
  cardLead = lead && lead.file ? lead.text : '';
  gameStopped = !unsupportedTitles[stop];
  // a page opened from disk is no crash to report, and neither is a compatibility refusal (this browser, GPU, device or site:
  // UE-416442): the page found the game cannot run here, nothing of the game failed, so no report is built or sent and the
  // card offers none (the report button stays hidden). Real crashes, page script errors, ensures and out-of-memory stops report
  if (unsupportedTitles[stop]) {
    if (stop !== 'file') console.log('PAGE CRASH_REPORT not sent: compatibility stop (' + stop + ')');
    return;
  }
  // wasm traps, Emscripten aborts and script errors are the commonest crash: they reach the report too
  crashReport(/\b(Aborted|abort|RuntimeError|unreachable|trap)\b/i.test(String(message)) ? 'abort' : 'page', String(message));
}
function failQuiet(message) {
  if (failed || recovering) return;
  failed = true;
  coverTo('failed');
  cover.hidden = false;
  cover.classList.remove('lifting', 'click');
  hint.hidden = true;
  ueSteps.stop();
  $('error').style.display = 'block';
  $('error-text').textContent = message;
  if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
  if (document.pointerLockElement) document.exitPointerLock();
  Promise.resolve().then(stopGame);   // after fail() or failKind() has also handed the error report its lines
}
// Nothing of a stopped game runs on behind its card: the wasm runtime aborts only the thread that failed, so the page ends the
// engine's Workers (game, render, task and I/O threads) and closes the game's audio context. The log download and the error
// report read OPFS and the page's own data, not the Workers. A stop before the start (this browser, GPU or site) finds none
function stopGame() {
  if (ueWorkers.stopped) return;
  ueWorkers.stopped = true;
  const workers = ueWorkers.alive;
  for (const worker of [...ueWorkers.live]) { try { worker.terminate(); } catch (e) { /* already gone */ } }
  // (the log download's bound: this load's engine writes nothing after its Workers end, and they let go of its log file, which a
  // tab opened later may then take and write; an exit that came first keeps its earlier time)
  markEngineDone();
  const context = audioContext();
  const audio = context ? context.state : 'none';
  if (context && context.state !== 'closed') context.close().catch(() => {});
  if (workers || context) console.log('PAGE STOP workers=' + workers + ' audio=' + audio);
}
// What a player reads when the game stops, by kind. The engine raises 'ue-error' {kind, message}; the loader also
// recognises the engine's own lines (wasm-loader.js print/printErr) and Emscripten's abort text
const errorCards = {
  'device-lost': 'The graphics device stopped (the GPU driver reset or the browser took the GPU back). Reload the page to play on.',
  'out-of-memory': 'The game ran out of memory in this tab. Close other tabs or programs and reload; a computer with more memory helps.',
  // the same stop on an iPhone or iPad (the ios profile, wasm-profile.js, whichever browser: every iOS browser is WebKit), where
  // the browser gives each tab a share of the device's memory: other tabs and a browser that has run long hold some of it
  // (UE-413253: the start's memory refused at every size)
  'out-of-memory-ios': 'This iPhone or iPad could not give the game enough memory. Close the browser\'s other tabs, then close the browser (swipe it away in the app switcher), open it again and reload the game.',
  'abort': 'The game stopped with an error.',
  // UE-411928: the download's connection went away (the card said only "The game could not start: TypeError: Failed to fetch").
  // The data cache keeps what arrived and loads the rest on the next load (sw.js retryBroken, RESUME)
  'network': 'The connection to the game server was lost while the game was downloading. Reload to continue the download.',
  // a game code file that differs from wasm-cache.json (wasm-loader.js onMismatch); the detail names the file and both sha1s
  'mismatch': 'The game files on this site do not match their list, so the game was not started. Reload the page; if this repeats, the site has an incomplete or mixed upload.',
};
const errorTitles = {
  'network': 'The connection was lost.',
};
// A load the network broke (the host or the connection went away), as a page's fetch reports it in Chrome, Firefox and Safari:
// the request failed, or its body stopped with a read error. Only the page's own messages (fail) are matched, not engine lines
function networkLost(message) {
  return /\bTypeError: (?:Failed to fetch|NetworkError when attempting to fetch resource|Load failed|network error|Error in input stream)/i.test(message);
}
// This tab's lost graphics devices, for a later start's no-adapter card (wasm-compat.js deviceLostInTab, UE-415108): Chrome
// blocks a site's WebGPU after repeated GPU failures, and the next start in this tab (the automatic reload of
// <meta name="ue-device-lost" content="reload">, or the player's) then gets no adapter. sessionStorage { count, at }, one count
// per page load (the RHI's hook and its fatal line are one loss); storage off: nothing kept, the card stays the settings one
const deviceLostKey = 'ue.' + (pageMeta('ue-project') || 'game') + '.deviceLost';
let deviceLossNoted = false;
function noteDeviceLost() {
  if (deviceLossNoted) return;
  deviceLossNoted = true;
  // (counted on from an earlier load only when this load is a reload of this tab, as wasm-compat.js reads it: a tab opened from
  // another starts with a copy of its sessionStorage; an unreadable record counts as none and is replaced)
  const navigation = (() => {
    try { const entry = typeof performance.getEntriesByType === 'function' ? performance.getEntriesByType('navigation')[0] : null; return entry && entry.type ? entry.type : ''; } catch (e) { return ''; }
  })();
  let before = {};
  if (navigation === 'reload') {
    try { before = JSON.parse(sessionStorage.getItem(deviceLostKey) || 'null') || {}; } catch (e) { before = {}; }
  }
  try {
    sessionStorage.setItem(deviceLostKey, JSON.stringify({ count: (Number(before.count) || 0) + 1, at: Date.now() }));
  } catch (e) { /* storage off */ }
}
function failKind(kind, detail) {
  if (kind === 'device-lost') noteDeviceLost();
  if (failed || recovering) return;
  const ios = kind === 'out-of-memory' && !!window.ueProfile && window.ueProfile.name === 'ios';
  const text = T(errorCards[ios ? 'out-of-memory-ios' : kind] || errorCards.abort);
  if (errorTitles[kind]) $('error-title').textContent = T(errorTitles[kind]);
  const lead = stopLead(kind, String(detail || ''));
  console.log('UE_RUN ERROR ' + JSON.stringify({ kind, message: String(detail || ''), ...(lead && lead.file ? { file: lead.file } : {}) }));
  const body = text + (detail ? '\n\n' + detail : '');
  // a missing file comes first; the engine's fatal error line goes under the card's headline, above the engine's exit
  failQuiet(!lead ? body : lead.file ? lead.text + '\n\n' + body : text + '\n\n' + lead.text + (detail ? '\n\n' + detail : ''));
  cardLead = lead && lead.file ? lead.text : '';
  // (a GPU, memory or connection stop has its own cause: a file report that comes later does not lead its card)
  gameStopped = kind !== 'device-lost' && kind !== 'out-of-memory' && kind !== 'network';
  crashReport(kind, String(detail || ''));
}

// What the stop card leads with (UE-411936: a missing file stopped the game as "The game ended with code 1." or "native code
// called abort()", and a `debug crash` lost its "Fatal error:" line):
// - a file of the game the host is missing (HTTP 4xx or 5xx) or has cut short, which the data cache reports for any listed file
//   (sw.js fileProblem, message 'file-problem'), or the loader finds for the game's module; whatever the engine fails with
//   later, the file is the cause: the card names it and asks for it to be uploaded again;
// - else, for an abort, the engine's last "Fatal error:" line (redacted as the report's lines are);
// - else, for a compile error of a module cut short, that the game's module is incomplete on this site.
// The worker's report is listened for from this script on, before the loader binds the worker, so none is lost
const fileProblems = [];
let lastFatal = '';
let gameStopped = false;   // the card is a stop of the game (not of this browser, GPU, device or site)
let cardLead = '';   // the file line the card leads with now (a later report replaces it)
function noteFileProblem(d) {
  if (!d || typeof d.path !== 'string' || !d.path) return;
  // a page scope can hold two games: another game's file is not this load's
  const project = pageMeta('ue-project');
  // (the engine's shared files, below Engine/, are this load's too)
  if (project && !project.startsWith('%') && /^[^/]+\//.test(d.path) && !d.path.startsWith(project + '/') && !d.path.startsWith('Engine/')) return;
  if (fileProblems.some((f) => f.path === d.path)) return;
  const got = Number(d.got);
  const file = { path: d.path, status: Number(d.status) || 0, expected: Number(d.expected) || 0, got: Number.isFinite(got) ? got : -1 };
  console.log('PAGE FILE_PROBLEM ' + JSON.stringify(file));
  fileProblems.push(file);
  // the card is up already (the engine stopped before the report came): it leads with the files now, after each later report too
  if (failed && gameStopped) {
    const text = $('error-text').textContent;
    const body = cardLead && text.startsWith(cardLead + '\n\n') ? text.slice(cardLead.length + 2) : text;
    cardLead = fileProblemText();
    $('error-text').textContent = cardLead + '\n\n' + body;
  }
}
window.ueFileProblem = noteFileProblem;   // the loader's own finding (wasm-loader.js: a module read short)
if (navigator.serviceWorker && navigator.serviceWorker.addEventListener) {
  navigator.serviceWorker.addEventListener('message', (event) => { if (event.data && event.data.type === 'file-problem') noteFileProblem(event.data); });
}
function fileProblemText() {
  const files = fileProblems;
  const f = files[0];
  // (a 416 for a range inside the list's size is a file cut short: its card reads as a short file's). The values go in through
  // functions, so a $ in a path is not read as a replacement pattern
  const why = f.status >= 400 && f.status !== 416 ? 'HTTP ' + f.status : f.got >= 0 && f.expected ? T('%s of %s bytes').replace('%s', () => f.got).replace('%s', () => f.expected) : T('incomplete');
  const more = files.slice(1, 4).map((g) => g.path);
  return T('A file of the game is missing (or incomplete) on this site: %s. Upload it again.').replace('%s', () => f.path + ' (' + why + ')')
    + (more.length ? '\n' + T('Also missing or incomplete: %s').replace('%s', () => more.join(', ') + (files.length > 4 ? ', ...' : '')) : '');
}
// a module cut short fails its compile with a section that "extends past end of the module" or a read that "fell off end"
// (V8), "unexpected end" (V8, JavaScriptCore) or "end of stream"/"not enough data" (SpiderMonkey)
const truncatedModule = (t) => /CompileError/.test(t) && /past end|fell off end|unexpected end|end of (?:the )?(?:module|stream|file)|not enough data|truncated/i.test(t);
function stopLead(kind, message) {
  // (a stop with its own cause, the GPU, memory or the connection, keeps its card: a file problem leads an engine exit or abort)
  if (fileProblems.length && kind !== 'device-lost' && kind !== 'out-of-memory' && kind !== 'network') return { text: fileProblemText(), file: fileProblems[0] };
  if (truncatedModule(message)) {
    const module = window.ueModuleFile || '';
    return { text: T("The game's module is incomplete on this site: %s. Upload it again.").replace('%s', module || T('its .wasm file')) };
  }
  const abort = kind === 'abort' || /\b(Aborted|abort|RuntimeError|unreachable|trap)\b/i.test(message);
  if (abort && lastFatal) return { text: lastFatal };
  return null;
}

// Error reports to the project's endpoint (<meta name="ue-crash-url">, setting CrashReportUrl), off by default
// (Docs/CrashReporting.md). https only (http on localhost or 127.0.0.1, a secure context, for a local receiver).
// ue-crash-consent: "ask" (the default: the error card offers "Send a report"; nothing leaves before the click) or "always".
// ue-crash-format: "json" (the default: one JSON POST of WasmCrashInfo.json's fields and the crash context) or "crc"
// (CrashReportClient's Data Router upload, a zlib-compressed CR1 container of CrashContext.runtime-xml and WasmCrashInfo.json,
// which the engine's crash pipeline accepts). One crash report per page load. ue-crash-ensures "1" (bCrashReportEnsures, with
// consent "always" only): each of the engine's first four distinct ensures is a non-fatal report too. ue-crash-log is not read.
// ue-crash-detail (setting CrashReportDetail) says what a report holds, with CrashReportClient's meaning of each:
// - "minimal" (the setting's default and the template's, also a page without the meta): the allowlisted report below, no ID of
//   the player or the browser, no command line, log, game data or free text;
// - "standard": what CrashReportClient sends from a desktop game (standardContext): the context, its IDs (MachineId, LoginId,
//   EpicAccountId) only when the player ticked "Allow us to contact you" in the send dialog, and the game's log ([CrashReportClient] bSendLogFile,
//   ue-crash-send-log; crashLogFile).
// Either way the send dialog alone adds the player's comment (UserDescription) and bAllowToBeContacted (withPlayer).
// The crash context: the engine writes it before it aborts (a check() or fatal error, an out-of-memory; on any thread) into a
// block of its memory the page reads after the module stopped (Module.ueCrash, WasmPlatformCrashContext.cpp). A crash that never
// reaches C++ (a wasm trap, an Emscripten abort, a script error) gets the engine's session template (the same XML with the
// message and the call stack left open) filled from the JavaScript stack, or a minimal context when the engine never ran.
// What leaves under "minimal" is rebuilt from a list of fields (reportContext, crashJson): the report's ids and type, the build, the error's
// location, the call stacks, the memory figures, the web graphics tier, the browser's name and the switches the page chose for
// this device (reportCommandLine); every other field of the context (the ids the engine keeps for this browser and the
// account, the user name, the rest of the command line, folders, the activity
// hint, engine and game data, the CPU and the GPU's name) and every free text (an error's message, a script's text) is left out
// The crash report's CommandLine: only the switches on this list, each with the value the page writes (the engine's arguments,
// window.Module.arguments, filtered; the engine's own value, "[command line removed]", is not read). They are the page's
// decisions for this device: threading and sound (wasm-compat.js threading), the canvas size, the graphics tier and its
// texture set, the GPU check's quality, screen percentage and workers, the frame rate cap and the language. Every other
// argument is left out whatever its source (the link's ?args=, the staged command line, a page script), so a new switch that
// carries a credential or a token of the page's address never reaches a report; a switch is reported only once it is added
// here. null: a switch without a value
const reportSwitches = new Map(Object.entries({
  nothreading: null, nosound: null, WebAudioThread: null, NoWebAudioThread: null, WebGPUASTC: null,
  WebGPUSM5: null, WebGPUNoSM5: null, WebGPUMobileDeferred: null, WebGPUNoMobileDeferred: null, windowed: null, ForceRes: null,
  resx: /^\d{1,5}$/, resy: /^\d{1,5}$/, WebFrameRateLimit: /^\d{1,3}$/, WebWorkerThreads: /^\d{1,3}$/, WebScreenPercentage: /^\d{2,3}$/,
  WebQualityPreset: /^(?:Low|Medium|High|Epic|Cinematic)$/i,
  // (a language, its script and its region only: no private-use or extension subtags, which can hold any text)
  WebBrowserLang: /^[a-z]{2,3}(?:-[a-z]{4})?(?:-(?:[a-z]{2}|\d{3}))?$/i, culture: /^[a-z]{2,3}(?:-[a-z]{4})?(?:-(?:[a-z]{2}|\d{3}))?$/i,
}).map(([key, value]) => [key.toLowerCase(), value]));
function reportSwitch(arg) {
  // (a key may hold digits, as -WebGPUSM5 does, and a tier switch may be written with '/', as the engine also reads it)
  const m = /^[-/]([A-Za-z][A-Za-z0-9]*)(?:=(.*))?$/s.exec(String(arg));
  if (!m || !reportSwitches.has(m[1].toLowerCase())) return false;
  const value = reportSwitches.get(m[1].toLowerCase());
  return value === null ? m[2] === undefined : m[2] !== undefined && value.test(m[2]);
}
function reportCommandLine() {
  let all = [];
  const kept = [];
  // (each argument converted to text once, and the text checked is the text sent; an argument that cannot be read leaves the
  // field out)
  try {
    all = window.Module && Array.isArray(window.Module.arguments) ? window.Module.arguments : [];
    for (const arg of all) { const text = String(arg); if (reportSwitch(text)) kept.push(text); }
  } catch (e) { return null; }
  return kept.length ? kept.join(' ') : null;
}
const engineLines = [];
// The page's one line mask (redactLine), for every line the page writes out of what the engine or the page printed: the stop
// card's fatal line, the engine lines (wasm-debug.js), each line of "Download the log" (its first line, the card's message, the
// game's log and the page's log) and the error report's ErrorMessage (reportError). It fails closed:
// - a line that holds the command line (the engine's 'LogInit: Command Line:', the CSV profiler's 'commandline="..."' metadata,
//   UE_RUN CONFIG, staged_cmdline) is dropped whole: it holds ?args= and the tokens a portal adds;
// - a URL's credentials (scheme://user:pw@), URL queries and fragments with a value, a JWT (by its "eyJ" header and three
//   parts), a cookie (Cookie:, Set-Cookie:, cookie=, to the end of the line), and key=value secrets are masked (auth*, token,
//   *_token, password, passphrase, pw, secret, *_secret, key,
//   *_key, code, ticket, sig, signature, session*, epicapp*, exchangecode), the key bare or quoted, the value bare or in double
//   or single quotes;
// - a run of 32 or more of [A-Za-z0-9+/_-] (a token: base64 with or without '/', base64url, hex, a JWT's parts) is masked,
//   except a path (pathRun) and a CrashGUID (UECC-..., which names a report on the receiving side):
//   . the engine's own source file field of a check, ensure or fatal line, "[File:<path>]" (that spelling, up to the first ']'),
//     when the whole field is a source path (FILE_FIELD_PATH: a start the engine's __FILE__ has, ./, ../, .\, a drive, the
//     build's prefix maps /Engine, /Project, /emsdk, or an Engine/Source top folder, Runtime, Developer, Editor, ThirdParty;
//     path characters only, letters, digits, _ . + - / \; and an extension a C or C++ compile reads in the engine's source
//     tree): the field is kept whole; so is an absolute source path of a Mac or Linux build host (an unmapped build,
//     -WasmKeepSourcePaths: '/', path characters, a source extension) under a module's Source folder ('/Source/', as every
//     engine, project, plugin and platform module's file is) whose every name is shorter than 32 characters, as the report's
//     reduced ErrorMessage has always carried it;
//   . any other run with a '/' in it that starts where a path starts (pathStart): a long package name's root (/Game/, /Engine/,
//     /Script/, /Memory/, /Temp/, /Config/, /<project>/, or a plugin's mount point the engine logged in this page's life or in
//     the log being written, "Mount point added: '...' mounted to '/<Root>/'"), the prefix maps /Project/ and /emsdk/, a
//     relative path (right after './' or '../'), an Engine/Source top folder, Engine/, Plugins/, Platforms/, <project>/, or a
//     '\' path, is kept when every name in it reads as a name (pathWords: shorter than 32 characters, no '+' or '=', words
//     split by '_' or '-' that read as names do); else the whole run is masked, so a token used as a folder or file name under
//     /Game, a plugin's mount or a source folder stays masked (a root the page knows, as the project's name, is a name).
// Known limits: a token that forms part of a kept relative, drive or mapped [File:] path is kept; a path whose root the page
// does not know (a plugin mounted at startup, whose mount the engine logs only at Verbose), and an asset or file name of 32 or
// more characters or one that does not read as words, outside [File:], are masked as before. Kept paths count toward the 300-character line cap
// and the 400-character card cap. The browser console has the whole line
const FILE_FIELD = /\[File:([^\]\n]*)\]/g;
// the source file extensions a [File:] field ends in, for the line mask and the crash report's ErrorMessage (reportFile) alike
const SOURCE_EXT = '(?:c|cc|cpp|cxx|h|hh|hpp|hpp11|hxx|inl|inc|ipp|def|isph|ih|ispc|m|mm|out|prebuilt)';
const FILE_FIELD_PATH = new RegExp('^(?:\\.{1,2}[\\\\/]|[A-Za-z]:[\\\\/]|\\/(?:Engine|Project|emsdk)\\/|(?:Runtime|Developer|Editor|ThirdParty)[\\\\/])[A-Za-z0-9_.+\\\\/-]*\\.' + SOURCE_EXT + '$');
const FILE_FIELD_ABSOLUTE = new RegExp('^\\/[A-Za-z0-9_.+\\/-]*\\.' + SOURCE_EXT + '$');
const fileFieldKept = (p) => FILE_FIELD_PATH.test(p)
  || (FILE_FIELD_ABSOLUTE.test(p) && p.indexOf('/Source/') > 0 && p.split('/').every((n) => n.length < 32));
const PATH_ROOTS = new Set(['Game', 'Engine', 'Script', 'Memory', 'Temp', 'Config', 'Project', 'emsdk']);
const PATH_TOP = /^(?:Engine|Runtime|Developer|Editor|ThirdParty|Plugins|Platforms)\//;
// The mount points the engine logged (FPackageName, after startup: game feature plugins and others mounted later), as roots
const mountRoots = new Set();
function learnMounts(text) {
  const s = String(text);
  if (s.indexOf('Mount point added') < 0) return;
  for (const m of s.matchAll(/Mount point added: '[^'\n]*' mounted to '\/([A-Za-z0-9_]{1,31})\/'/g)) {
    if (mountRoots.size < 512) mountRoots.add(m[1]);
  }
}
// Whether a run with a '/' in it starts where a path starts (the run is at 'at' in 'line')
function pathStart(run, at, line) {
  if (line[at - 1] === '\\' || line[at + run.length] === '\\') return true;
  const project = pageMeta('ue-project');
  if (run[0] === '/') {
    // after './' or '../' that does not follow a token's character (a JWT's part, a dotted token)
    if (/(?:^|[^A-Za-z0-9+_=.-])\.{1,2}$/.test(line.slice(Math.max(0, at - 3), at))) return true;
    const end = run.indexOf('/', 1);
    const root = end > 0 ? run.slice(1, end) : '';
    return PATH_ROOTS.has(root) || mountRoots.has(root) || (!!project && root === project);
  }
  return PATH_TOP.test(run) || (!!project && run.startsWith(project + '/'));
}
// A long run as the mask writes it: kept when it is a path (pathStart) whose every name reads as a name (pathWords), else masked
// whole (a token, or a path with a token as a folder or file name). Linear in the run's length
function pathRun(run, at, line) {
  if (run.indexOf('/') < 0 || !pathStart(run, at, line)) return '[token removed]';
  const names = run.split('/');
  // (a root the page knows is a name: MyGame, /ShooterCore; an empty name only at either end: '//' inside is no path's)
  const project = pageMeta('ue-project');
  const name = (n) => n === project || PATH_ROOTS.has(n) || mountRoots.has(n) || (n.length < 32 && !/[+=]/.test(n) && pathWords(n));
  return names.every((n, i) => (n ? name(n) : i === 0 || i === names.length - 1)) ? run : '[token removed]';
}
// Whether a path's name reads as a name: words split by '_' or '-', each a lowercase start, then capitalised words and capitals,
// at most two numbers, no lowercase letter right after a number, no capital with a single lowercase letter inside a word, a
// vowel in every lowercase run of three or more (MM_Run_Fwd, B_TeleportToUserFacingExperience, T_Wall_01_D, D3D12RHI; not
// the pieces of a random base64 token)
function pathWords(name) {
  const lower = (c) => c >= 'a' && c <= 'z', upper = (c) => c >= 'A' && c <= 'Z', digit = (c) => c >= '0' && c <= '9';
  const vowel = (from, to) => to - from < 3 || /[aeiouy]/.test(name.slice(from, to));
  let i = 0;
  for (const w of name.split(/[_-]/)) {
    const end = i + w.length;
    let numbers = 0, j = i;
    while (j < end && lower(name[j])) j++;
    if (!vowel(i, j)) return false;
    for (i = j; i < end; ) {
      if (upper(name[i])) {
        for (j = i; j < end && upper(name[j]); ) j++;
        let k = j;
        while (k < end && lower(name[k])) k++;
        if ((k - j === 1 && k < end) || !vowel(j, k)) return false;
        i = k;
      } else if (digit(name[i])) {
        while (i < end && digit(name[i])) i++;
        if (++numbers > 2 || (i < end && lower(name[i]))) return false;
      } else return false;
    }
    i = end + 1;
  }
  return true;
}
function redactLine(t) {
  const s = String(t);
  if (/Command ?Line\s*[:=]|UE_RUN CONFIG|staged_cmdline/i.test(s)) return '[command line removed]';
  const masked = s
    // a URL's credentials (scheme://user:password@host): the userinfo is masked, the host stays
    .replace(/\b([a-z][a-z0-9+.-]{0,31}:\/\/)[^\s/?#@"'<>]+@/gi, '$1[removed]@')
    // a query (a '?' run with an '=' in it): each '?' run is read once, so a long run without '=' takes linear time
    .replace(/\?[^\s"'<>]*/g, (m) => (m.indexOf('=') > 0 ? '?[query removed]' : m))
    // a fragment with a value in it (#access_token=..., #frag=tok), as a query is
    .replace(/#[^\s"'<>]*/g, (m) => (m.indexOf('=') > 0 ? '#[fragment removed]' : m))
    // a JWT by its shape (a base64url JSON header, "eyJ", then two more dot-separated parts), whatever its parts' lengths
    .replace(/\beyJ[A-Za-z0-9_-]{2,}\.[A-Za-z0-9_-]{2,}\.[A-Za-z0-9_-]*/g, '[token removed]')
    // a cookie (a Cookie or Set-Cookie header, or a cookie key): to the end of the line, as a header holds several
    // name=value pairs after "; " whose names say nothing of what they hold
    .replace(/\b((?:set-)?cookie["']?\s*[=:]\s*)[^\n]*/gi, '$1[removed]')
    // (a key quoted as JSON writes it, "access_token":"...", and a value in double or single quotes, escaped quotes in it
    // included, are masked whole. Any name that ends in token, secret or key, in any case (apiKey, accessToken, client_secret),
    // counts; an HTTP authorization scheme after the key (Authorization: Bearer ...) stays and what follows it is masked)
    // An unquoted value ends at a ',' that starts another key (apiKey=null,"password":"...": each is masked on its own), so a
    // match never reaches into the next field's value
    .replace(/(-?\b(?:auth\w*["']?\s*[=:]\s*(?:(?:Bearer|Basic|Digest|Negotiate|NTLM|Token|Hawk)\s+(?=\S))?|(?:\w*(?:token|secret|key)|password|passwd|passphrase|pass|pwd|pw|code|ticket|sig|signature|session\w*|epicapp\w*|exchangecode)["']?\s*[=:]\s*))("(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'|(?:[^\s,]|,(?!\s*["']?\w+["']?\s*[=:]))+)/gi, '$1[removed]');
  // the kept fields' contents, found after the masks above (a mask that reached into a field has consumed it). A field ends at
  // a ']' before the next line break, so no field ends after a line segment's last ']': each '\n'-separated segment is searched
  // only up to it, and an unclosed '[File:' after it is not scanned to the segment's end once per prefix
  const kept = [];
  let at0 = 0;
  for (const seg of masked.split('\n')) {
    const part = seg.slice(0, seg.lastIndexOf(']') + 1);
    FILE_FIELD.lastIndex = 0;
    for (let m = FILE_FIELD.exec(part); m; m = FILE_FIELD.exec(part)) {
      if (fileFieldKept(m[1])) kept.push([at0 + m.index + 6, at0 + m.index + 6 + m[1].length]);
    }
    at0 += seg.length + 1;
  }
  // the kept ranges are in order and do not overlap, and the runs come in order, so one index walks the ranges
  let k = 0;
  return masked.replace(/[A-Za-z0-9+/_\-]{32,}={0,2}/g, (run, at) => {
    while (k < kept.length && kept[k][1] <= at) k++;
    if (k < kept.length && at >= kept[k][0]) return run;
    return /^UECC-\w+-[0-9A-F]{32}_\d+$/.test(run) ? run : pathRun(run, at, masked);
  });
}
function rememberLine(t) {
  learnMounts(t);
  const line = redactLine(t);
  engineLines.push(line.slice(0, 300));
  if (engineLines.length > 60) engineLines.shift();
  // the engine's fatal error, for the stop card (stopLead): "Fatal error: [File:...] [Line: n]" and its message, on that line or
  // the next one of the same print, without the call stack that can follow ("at ..." lines) or a repeated "Fatal error:". Only
  // where the engine prints it: at the start of the print or after a log line's prefix ("[time][frame]LogX: "), so a line that
  // quotes "Fatal error:" (a browser's or a script's text) is not taken. The engine's one-line harness marker after it
  // (WasmPlatformOutputDevices.cpp: "HARNESS ABORT <message>", the stack joined in) is not taken. The prefix is matched before
  // the redaction (which would mask a long category name as a token), the rest is redacted as the report's lines are
  const raw = String(t);
  const at = /^HARNESS /.test(raw) ? null : /^(?:\[[^\]\n]*\])*(?:Log\w+: )?(?=Fatal error:)/.exec(raw);
  const rest = at ? redactLine(raw.slice(at[0].length)) : '';
  if (rest.startsWith('Fatal error:')) {
    lastFatal = rest.replace(/^(?:Fatal error:\s*)+/, 'Fatal error: ').split('\n').map((l) => l.trim())
      .filter((l) => l && !/^at\s/.test(l)).slice(0, 2).join(' ').slice(0, 400);
  }
}
function crashUrl() {
  const url = pageMeta('ue-crash-url');
  return /^https:\/\//i.test(url) || /^http:\/\/(localhost|127\.0\.0\.1)(:\d+)?([/?#]|$)/i.test(url) ? url : '';
}
// What the page saw of a crash before it assembles the report (wasm-loader.js crashNote calls): the JavaScript stacks of traps
// and aborts (a pthread's comes as printErr 'UE_CRASH_STACK <json>' from Build/Link/wasm_crash.js, or as Emscripten's own stack
// line with ASSERTIONS), the abort's text, and when the first sign came
const crashSeen = { stacks: [], abort: '', first: 0, thread: '' };
// Whether a pthread's 'UE_CRASH_STACK <json>' line (Build/Link/wasm_crash.js) is a wasm trap or an abort (a
// WebAssembly.RuntimeError, which Emscripten's abort throws too), which leave the module's state undefined, rather than a
// JavaScript exception in a callback; a glue without the trap field: by its message
function crashStackFatal(line) {
  let d = null;
  try { d = JSON.parse(String(line).slice(15)); } catch (e) { return false; }
  return d && typeof d.trap === 'boolean' ? d.trap : /^(?:Uncaught )?RuntimeError\b|Aborted\(/.test(String((d && d.message) || ''));
}
function crashNote(source, text) {
  const t = String(text || '');
  // (a pthread's JavaScript exception that is no trap or abort is not a crash: its stack would stand for a later one's)
  if (t.startsWith('UE_CRASH_STACK ') && !crashStackFatal(t)) return;
  if (!crashSeen.first && (source !== 'err' || /UE_CRASH_|RuntimeError|Aborted\(|sent an error!|uncaught exception/.test(t))) crashSeen.first = performance.now();
  if (source === 'abort') { crashSeen.abort = crashSeen.abort || t; return; }
  let stack = '';
  if (t.startsWith('UE_CRASH_STACK ')) { try { const d = JSON.parse(t.slice(15)); stack = String(d.stack || d.message || ''); } catch (e) { stack = ''; } }
  else if (source === 'start' && /\n\s*at |@/.test(t)) stack = t;   // a start-up error (wasm-loader.js), wasm frames or not
  else if ((source === 'error' || (source === 'err' && /RuntimeError|Aborted\(|uncaught|sent an error!/i.test(t))) && /\n\s*at |@/.test(t) && /wasm-function\[|\.wasm/.test(t)) stack = t;
  if (stack && crashSeen.stacks.length < 8 && !crashSeen.stacks.includes(stack)) crashSeen.stacks.push(stack.slice(0, 32768));
  // where the first stack came from: a pthread Worker (its UE_CRASH_STACK line, or Emscripten's printErr of it) or this thread
  if (stack && !crashSeen.thread) crashSeen.thread = source === 'error' || source === 'start' ? 'main' : 'pthread';
}
// The engine's crash block (WasmPlatformCrashContext.cpp): { state, context, session } as text, or null when the engine never
// registered it (it stopped before PlatformPreInit, or a page script stopped the start)
function readCrashBlock() {
  const block = window.Module && Module.ueCrash;
  if (!block || typeof block.words !== 'function') return null;
  try {
    const w = block.words();
    if (w[0] !== 0x43574555) return null;
    const text = (offset, length) => new TextDecoder().decode(block.bytes(offset, Math.min(length, 1 << 20)));
    const load = (i) => (typeof SharedArrayBuffer !== 'undefined' && w.buffer instanceof SharedArrayBuffer ? Atomics.load(w, i) : w[i]);
    const state = load(2), seq = load(4);
    const session = seq > 0 && seq % 2 === 0 ? text(block.session, w[5]) : '';
    return { state, flags: w[7], context: state === 2 ? text(block.context, w[3]) : '', session: load(4) === seq ? session : '' };
  } catch (e) { console.log('PAGE CRASH_REPORT crash block unreadable: ' + e); return null; }
}
// Waits for what the report needs: the engine's context (its fatal path writes it before the abort that ends the module) or, for
// a crash that never reaches C++, a JavaScript stack; at most 2 s after the first sign of the crash
async function crashSettle() {
  const start = crashSeen.first || performance.now();
  for (;;) {
    const block = readCrashBlock();
    const now = performance.now();
    if (block && block.state === 2) return block;
    if (now - start > 2000 || (!block && now - start > 300) || (crashSeen.stacks.length && (!block || block.state === 0) && now - start > 300)) return block;
    await new Promise((r) => setTimeout(r, 50));
  }
}
// (the characters XML 1.0 does not allow, such as a control character in a script error's message, are dropped)
const xmlEscape = (s) => String(s).replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\uFFFE\uFFFF]/g, '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&apos;');
const xmlUnescape = (s) => String(s).replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&apos;/g, "'").replace(/&amp;/g, '&');
const tagRe = (tag) => tag.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
const xmlField = (xml, tag) => { const m = new RegExp('<' + tagRe(tag) + '>([^]*?)</' + tagRe(tag) + '>').exec(xml); return m ? xmlUnescape(m[1]) : ''; };
const xmlSet = (xml, tag, escaped) => xml.replace(new RegExp('<' + tagRe(tag) + '>[^]*?</' + tagRe(tag) + '>'), () => '<' + tag + '>' + escaped + '</' + tag + '>');
// The game's module file, as the stage lists it (window.ueStageFiles); its symbol map is <game script>.symbols
function crashBinaries() {
  const all = window.ueStageFiles || [];
  const files = all.slice(0, 20);
  const wasm = all.find((f) => /\.wasm$/.test(f.url));
  const game = pageMeta('ue-game') || pageMeta('ue-project');
  const base = (f) => f.url.split('/').pop();
  const script = all.find((f) => game && (base(f) === game + '.js' || (base(f).startsWith(game + '-Wasm-') && base(f).endsWith('.js')))) || all.find((f) => /\.js$/.test(f.url) && !/worklet|worker/i.test(base(f)));
  return { files, module: wasm ? wasm.url.split('/').pop() : '', symbols: script ? script.url.split('/').pop() + '.symbols' : '' };
}
// A JavaScript stack's wasm frames as the engine's portable call stack (module, base 0, the byte offset in the module) and their
// hash (FGenericCrashContext::AddPortableCallStackHash: SHA-1 over each offset as a little-endian uint64, upper-case hex)
async function portableStack(stack, module) {
  const offsets = [...String(stack).matchAll(/wasm-function\[\d+\]:0x([0-9a-f]+)/gi)].map((m) => BigInt('0x' + m[1]));
  const name = xmlEscape(module || 'game.wasm');
  const lines = offsets.map((o) => (name + ' ').padEnd(name.length + 1) + ' 0x0000000000000000 + ' + o.toString(16).padEnd(16));
  let hash = '';
  if (offsets.length && window.crypto && crypto.subtle) {
    const bytes = new Uint8Array(offsets.length * 8);
    const view = new DataView(bytes.buffer);
    offsets.forEach((o, i) => view.setBigUint64(i * 8, o, true));
    try { hash = [...new Uint8Array(await crypto.subtle.digest('SHA-1', bytes))].map((b) => b.toString(16).padStart(2, '0')).join('').toUpperCase(); } catch (e) { hash = ''; }
  }
  return { section: offsets.length ? '<PCallStack>\n' + lines.join('\n') + '\n</PCallStack>' : '<PCallStack></PCallStack>', hash };
}
// The JavaScript stack as <CallStack> lines: the frames, without the page's query strings (all of a query, up to the frame's
// :line:column or :wasm-function[N] or its end)
// (every frame is kept, repeated ones too: a recursion's depth is part of the stack; a query ends at the frame's line and
// column, or at the frame's end, so a ")" inside it does not end it; JavaScriptCore's unnamed function, "<?>", is no query)
const stackLines = (stack) => String(stack).split('\n').map((l) => l.trim()).filter((l) => l && l !== 'Error')
  .map((l) => l.replace(/\?(?!>)[^\s]*?(?=(?::\d+){1,2}\)?(?:\s|$)|:wasm-function\[|\)?(?:\s|$))/g, '')).join('\n');
// A URL's file name (no folders, query or fragment): a stack frame's and a staged file's, as a report names them
const urlFile = (u) => String(u).replace(/[?#].*$/, '').replace(/\/+$/, '').split('/').pop();
// A stack frame's file as a report names it: the URL's last path segment only when it is a script, module or page file name
// (Game.js, Game.wasm, index.html); a frame whose URL names no file (an inline script of the page, at its folder URL), a host,
// credentials or a path token reads <page>, and a wasm: or blob: URL <wasm> or <blob>. Only the page's own origin names a file
// (the game's files load from the page's folder, wasm-loader.js locateFile): a frame of another host's script (a portal's ad
// or analytics tag) reads <other>, and one of a browser extension's script (chrome-extension:, moz-extension:,
// safari-web-extension:, Safari's webkit-masked-url:, any scheme but http and https) <extension>, so the report names no
// other site's file and no installed extension (a fingerprint of the player's browser) (UE-415553)
function frameFile(u) {
  let path = String(u).replace(/[?#].*$/, '');
  try {
    // (against the page's address, so a protocol-relative //host/file.js is another host's and a relative path is the page's)
    const parsed = new URL(path, location.href);
    if (parsed.protocol === 'wasm:') return '<wasm>';
    if (parsed.protocol === 'blob:') return '<blob>';
    if (parsed.protocol !== 'http:' && parsed.protocol !== 'https:') return '<extension>';
    if (parsed.origin !== location.origin) return '<other>';
    path = parsed.pathname;
  } catch (e) { /* not an absolute URL: its last segment, checked the same way */ }
  // (a path that ends in a folder names no file, also after the URL parser resolved its dot segments)
  if (path.endsWith('/')) return '<page>';
  const file = path.split('/').pop();
  if (!/^[A-Za-z0-9_.~+-]{1,100}\.(?:m?js|wasm|html?)$/i.test(file)) return '<page>';
  // (a token used as a file name, shorter than the line mask's 32 characters once the host and folders are gone, reads <page>:
  // a dot-separated name of 32 characters or more, or of 16 or more with both letters and digits in it; the game's own files,
  // MyGame-Wasm-Shipping.wasm, wasm-play.js, have neither)
  const names = file.replace(/\.(?:m?js|wasm|html?)$/i, '').split('.');
  const token = (n) => n.length >= 32 || (n.length >= 16 && /\d/.test(n) && /[A-Za-z]/.test(n));
  return names.every((n) => n && !token(n)) ? file : '<page>';
}
// A call stack as a report sends it: only its frames, each as "at <function> (<file>:<location>)" (V8) or
// "<function>@<file>:<location>" (SpiderMonkey, JavaScriptCore), the URL reduced to its file name; a function name is kept only
// when it is an identifier path (Module._main, $func12, Object.<anonymous>, Foo::Bar), else it reads <function>. Every other
// line (an exception's message, a script's text) is left out. The engine's PCallStack, not this, is what the crash pipeline
// symbolicates
const frameName = (n) => (n && /^(?:async |new )?[\w$.<>[\]:~-]{1,200}$/.test(n) ? n : '');
const frameLocation = '(\\S+?)(:\\d+(?::\\d+)?|:wasm-function\\[\\d+\\]:0x[0-9a-f]+)';
const v8Frame = new RegExp('^at (?:(.+?) \\()?(?:' + frameLocation + '|(<anonymous>|native))(\\)?)$', 'i');
const otherFrame = new RegExp('^(.*?)@(?:' + frameLocation + '|(\\[(?:wasm|native) code\\]))$', 'i');
function reportStack(stack) {
  const out = [];
  for (const l of stackLines(stack).split('\n')) {
    let m = v8Frame.exec(l);
    // (a named frame closes its parenthesis, an unnamed one has none)
    // (a frame of another host's or an extension's script keeps no function name either: its names can identify that script)
    if (m && (m[1] === undefined) === (m[5] === '')) {
      const file = m[4] ? '' : frameFile(m[2]);
      const at = m[4] || file + m[3];
      const foreign = file === '<other>' || file === '<extension>';
      out.push(m[1] === undefined ? 'at ' + at : 'at ' + ((!foreign && frameName(m[1])) || '<function>') + ' (' + at + ')');
    } else if ((m = otherFrame.exec(l))) {
      const file = m[4] ? '' : frameFile(m[2]);
      const foreign = file === '<other>' || file === '<extension>';
      out.push((foreign ? '' : frameName(m[1])) + '@' + (m[4] || file + m[3]));
    }
  }
  return out.slice(0, 200).join('\n');
}
// The engine's error message, reduced to where it happened: "Fatal error: [File:...] [Line: n]", "Assertion failed: [File:...]
// [Line: n]" or "Ensure condition failed: [File:...] [Line: n]" (the engine's own line, FDebug, without the checked expression:
// the file and line name it in the build's source), or a WebAssembly trap's kind, one of the browser engines' own trap texts
// (trapKinds: "RuntimeError: memory access out of bounds"). Everything else (the expression, the message a fatal log line or a
// checkf formats, which can hold anything the game printed, a script's own RuntimeError text, the browser's other text) is
// left out
const trapKinds = new Set(['unreachable', 'unreachable executed', 'unreachable code should not be executed', 'memory access out of bounds',
  'out of bounds memory access', 'index out of bounds', 'divide by zero', 'integer divide by zero', 'division by zero', 'remainder by zero',
  'integer overflow', 'invalid conversion to integer', 'float unrepresentable in integer range', 'out of bounds trunc operation',
  'null function or function signature mismatch', 'indirect call to null', 'indirect call signature mismatch', 'table index is out of bounds',
  'out of bounds call_indirect', 'call_indirect to a null table entry', 'call_indirect to a signature that does not match',
  'operation does not support unaligned accesses', 'data segment out of bounds', 'array element access out of bounds',
  'dereferencing a null pointer', 'illegal cast']);
// The [File:] of that line: a path the build mapped (/Engine/..., /Project/..., or relative, the default) is kept as it is
// when it is one run of letters, digits and _ . + / -; any other path (an absolute one from -WasmKeepSourcePaths or
// -WasmSeparateDwarf, one with a space, ',', '@' or a letter outside ASCII) is reduced to its file name, or <file> when that
// does not read as a source file name, so the report keeps a place to bucket on without the builder's folders
// A kept path is relative to the engine's or project's source tree as the engine's own lines write it: /Engine/, /Project/,
// ./ or ../, or Engine/Source's Runtime/, Developer/, Editor/ or ThirdParty/ (the roots the line mask keeps, FILE_FIELD_PATH);
// a reduced file name is one run of letters, digits and _ . + - and needs no further mask
const reportFile = (path) => {
  if (/^(?:\/Engine\/|\/Project\/|\.\.?\/|(?:Runtime|Developer|Editor|ThirdParty)\/)[\w.+\/-]{1,280}$/.test(path)
    && !/(?:^|\/)\.\.?(?:\/|$)/.test(path.replace(/^(?:\.\.\/)+|^\.\//, ''))) return { file: path, mapped: true };
  const file = path.split(/[\/\\]/).pop();
  return { file: new RegExp('^[\\w.+-]{1,100}\\.' + SOURCE_EXT + '$', 'i').test(file) ? file : '<file>', mapped: false };
};
function reportError(text) {
  const first = String(text).split('\n')[0].trim();
  const m = /^(Fatal error:|Assertion failed:|Ensure condition failed:)(?: .*?)? ?\[File:([^\]\n]{1,300})\] \[Line: (\d{1,9})\](?:\s|$)/.exec(first);
  if (m) {
    const where = reportFile(m[2]);
    const line = m[1] + ' [File:' + where.file + '] [Line: ' + m[3] + ']';
    return where.mapped ? redactLine(line) : line;
  }
  const trap = /^(?:Uncaught )?RuntimeError: (.{1,80})$/.exec(first);
  return trap && trapKinds.has(trap[1].toLowerCase()) ? first : '';
}
// The crash context's fields a report sends, by section, each with the form its value must have (a RegExp) or the reduction it
// goes through (a function); a field that is not listed, or whose value does not have its form, is left out. Each form is the
// shape of the values the engine writes, so a field cannot carry free text: the engine's own words (CrashType, EngineMode,
// BuildConfiguration) by name; names (GameName UE-<Project>, ExecutableName, PlatformName, the RHI's) one run of letters,
// digits and _ . + -; version: a build label (EngineVersion, BuildVersion, Symbols: the build's branch, changelist and
// SymbolsVersion), one run of letters, digits and _ . + * @ - (no ':' or '/', so no URL, path or credentials). MemoryStats.*:
// every memory figure the engine writes (numbers). The page's own fields (Wasm.*) have the forms the page gives them
const num = /^-?\d{1,20}(?:\.\d{1,6})?$/, flag = /^(?:true|false|0|1)$/i, name = /^[\w.+-]{1,64}$/, version = /^[\w.+*@-]{0,160}$/;
const crashTypes = /^(?:Crash|Assert|Ensure|Stall|GPUCrash|Hang|AbnormalShutdown|OutOfMemory|VerseRuntimeError)$/;
const reportFields = {
  RuntimeProperties: { CrashVersion: num, ExecutionGuid: /^[0-9A-F]{32}$/i, CrashGUID: /^UECC-\w+-[0-9A-F]{32}_\d+$/, IsEnsure: flag, IsStall: flag,
    IsAssert: flag, CrashType: crashTypes, ErrorMessage: reportError, CrashReporterMessage: /^(?:Attended|Unattended)?$/, SecondsSinceStart: num,
    IsInternalBuild: flag, IsPerforceBuild: flag, IsWithDebugInfo: flag, IsSourceDistribution: flag, IsUERelease: flag, IsRequestingExit: flag,
    GameName: name, ExecutableName: name, BuildConfiguration: /^(?:Debug|DebugGame|Development|Test|Shipping)$/, PlatformName: name,
    PlatformFullName: name, PlatformNameIni: name, EngineMode: /^(?:Game|Editor|Server|Commandlet)$/, EngineModeEx: /^(?:Unset|Dirty|Vanilla)$/, EngineVersion: version, EngineCompatibleVersion: version, BuildVersion: version, Symbols: version,
    CommandLine: reportCommandLine, CrashDumpMode: num, NumMinidumpFramesToIgnore: num, 'MemoryStats.*': num, CallStack: reportStack,
    PCallStack: (v) => '\n' + v.split('\n').filter((l) => /^\s*[\w.+-]{1,128}\s+0x[0-9a-f]{16} \+ [0-9a-f]{1,16}\s*$/i.test(l)).join('\n') + '\n',
    PCallStackHash: /^(?:[0-9A-F]{40})?$/i },
  PlatformProperties: { 'Wasm.Module': /^[\w.+-]{1,100}\.wasm$/, 'Wasm.Symbols': /^[\w.+-]{1,256}$/, 'Wasm.ContextSource': /^(?:engine|session|page)$/,
    'Wasm.PageKind': /^(?:abort|out-of-memory|device-lost|network|mismatch|page|ensure)$/, 'Wasm.JsThread': /^(?:main|pthread|unknown)$/,
    'Wasm.Browser': /^[\w .]{0,64}$/, 'Wasm.Pointer64': num, 'Wasm.IsGameThread': num, 'Wasm.IsOutOfMemory': num, 'Wasm.HeapBytes': num, 'Wasm.HeapMaxBytes': num },
  EngineData: { 'RHI.RHIName': name, 'RHI.FeatureLevel': name },
};
// The crash context as it leaves the page: a new FGenericCrashContext of the listed fields (reportFields), in the engine's order
function reportContext(xml) {
  const out = ['<?xml version="1.0" encoding="UTF-8"?>', '<FGenericCrashContext>'];
  for (const [section, fields] of Object.entries(reportFields)) {
    out.push('<' + section + '>');
    const body = (new RegExp('<' + section + '>([^]*?)</' + section + '>').exec(xml) || ['', ''])[1];
    // The engine writes property names as given (AddCrashPropertyInternal escapes values only), so a game's SetEngineData or
    // SetGameData key with '<' or '>' could write an element of its own here. A key that holds this section's own tag ends or
    // opens the section early, so the section's text read here can be plain elements only: a section whose tag comes more than
    // once in the context is sent empty. Otherwise such a key is written twice around its escaped value, which leaves text that
    // is not a plain element: a section with any is sent empty too. (A name may repeat: the engine writes CrashReporterMessage
    // twice, and Wasm.Module comes from the engine and from the page)
    // (a name may hold '-', as an XML name may: <Build-Flavor> from a game's own data is a plain element)
    if (xml.split('<' + section + '>').length > 2 || xml.split('</' + section + '>').length > 2) {
      console.log('PAGE CRASH_REPORT ' + section + ' left out: its tag comes more than once');
      out.push('</' + section + '>');
      continue;
    }
    const elements = [...body.matchAll(/<([\w.-]+)>([^<]*)<\/\1>/g)];
    if (body.replace(/<([\w.-]+)>([^<]*)<\/\1>/g, '').trim()) {
      console.log('PAGE CRASH_REPORT ' + section + ' left out: it holds more than plain elements');
      out.push('</' + section + '>');
      continue;
    }
    for (const m of elements) {
      const rule = Object.hasOwn(fields, m[1]) ? fields[m[1]] : m[1].startsWith('MemoryStats.') ? fields['MemoryStats.*'] : null;
      const value = xmlUnescape(m[2]);
      const kept = !rule ? null : typeof rule === 'function' ? rule(value) : rule.test(value) ? value : null;
      if (kept !== null) out.push('<' + m[1] + '>' + xmlEscape(kept) + '</' + m[1] + '>');
    }
    out.push('</' + section + '>');
  }
  out.push('<GameData>', '</GameData>', '</FGenericCrashContext>', '');
  return out.join('\n');
}
// A context before it leaves: the frames the engine names by UBT's module name take the staged file's name, then reportContext
function cleanContext(xml) {
  // The engine names a frame without a file name in its URL by the module name UBT would give (Wasm.Module); the staged file
  // the page loaded is the name the .psym has, so those frames take it (a fatal context and an ensure's alike)
  const bin = crashBinaries();
  const named = xmlField(xml, 'Wasm.Module');
  if (bin.module && named && named !== bin.module) {
    xml = xml.replace(/<PCallStack>[^]*?<\/PCallStack>/, (s) => s.split('\n').map((l) => (l.startsWith(named + ' ') ? bin.module + l.slice(named.length) : l)).join('\n'));
    xml = xmlSet(xml, 'Wasm.Module', xmlEscape(bin.module));
  }
  return reportContext(xml);
}
// ue-crash-detail: "standard" only when the page says so; a page without the meta (a project's template from before the setting)
// sends the minimal report it always sent
const crashDetail = () => (pageMeta('ue-crash-detail', 'minimal').trim().toLowerCase() === 'standard' ? 'standard' : 'minimal');
// The project's [CrashReportClient] bSendLogFile as UAT wrote it (CrashReportCoreConfig.cpp; CrashReportClient's own default,
// Programs/CrashReportClient/Config/DefaultEngine.ini, is true)
const crashSendsLog = () => pageMeta('ue-crash-send-log', '1') !== '0';
// A standard report's error message: the engine appends the JavaScript stack to a fatal message, a frame on each line with
// the page's address in it, so each frame line is written as the call stack's frames are (reportStack: the URL as its file
// name), and any other URL of this page's own (or a blob:) is reduced to its file name the same way (frameFile); another
// host's URL stays for the line mask (its query masked)
// (a line is a frame only in a frame's own form: V8's "at ...", or SpiderMonkey's and JavaScriptCore's "<function>@" before a
// URL or a "[wasm code]" location, so a line of the message's text with an '@' in it, an address, is not taken for one; a URL
// keeps parentheses it holds in pairs, and gives back a closing one the text around it opened)
const messageFrame = (l) => /^\s*at\s/.test(l) || /@(?:(?:blob:)?https?:\/\/|\[(?:wasm|native) code\])/i.test(l);
function reportMessage(text) {
  return String(text).split('\n').map((l) => (messageFrame(l) && reportStack(l)) || l.replace(/\b(?:blob:)?https?:\/\/[^\s"'<>]+/gi, (m) => {
    let u = m, tail = '';
    while (u.endsWith(')') && (u.match(/\(/g) || []).length < (u.match(/\)/g) || []).length) { u = u.slice(0, -1); tail = ')' + tail; }
    const file = frameFile(u);
    return (file === '<other>' || file === '<extension>' ? u : file) + tail;
  })).join('\n');
}
// The crash context as CrashReportClient sends it (ue-crash-detail standard): every section and field the engine wrote, with
// the changes CrashReportClient makes before its upload (FPrimaryCrashProperties::UpdateIDs, FGenericErrorReport::SetUserComment):
// UserName only for an internal build; EpicAccountId, and the ID the game keeps for this browser (MachineId, LoginId), only
// when the player ticked "Allow us to contact you" in the send dialog (contact; never without the dialog: consent "always",
// an ensure; the InfoSec review of web crash reports: the browser ID is the same for every game of the site and every load,
// so it goes with the player's opt-in, as the account ID does); the command line replaced with "CommandLineRemoved"
// outside internal builds. UserDescription and bAllowToBeContacted are left out: the send dialog's withPlayer adds them, so a
// report carries each once. The structural rule of the minimal report stays: a
// section that holds anything but plain elements (a game key with '<' or '>', which the engine writes unescaped) is sent
// empty. The error message (free text the page itself fills for a trap or a script error) has its frames and the page's URLs
// reduced (reportMessage), then passes the page's line mask (redactLine), as the log does; the call stack keeps its frames,
// each URL as its file name (reportStack). Every other field passes the same reduction and mask (the InfoSec review of web
// crash reports: a game can write anything in UserActivityHint, BuildURL, GameSessionID or its GameData), unless its value
// has the form the minimal report lists the field with (reportFields: a GUID or a version label is no free text, and the
// mask would take a GUID for a token) or it is one of the IDs the report carries as they are (the browser and account IDs,
// sent only with the player's tick)
const listedForm = (section, name, value) => {
  const fields = reportFields[section] || {};
  const rule = Object.hasOwn(fields, name) ? fields[name] : name.startsWith('MemoryStats.') ? fields['MemoryStats.*'] : null;
  return rule instanceof RegExp && rule.test(value);
};
function standardContext(xml, contact) {
  const internal = /^(true|1)$/i.test(xmlField(xml, 'IsInternalBuild'));
  // (masked as one text, so a key and its value on two lines are masked too)
  const masked = (v) => (v.trim() ? redactLine(reportMessage(v)) : v);
  // (the command line: the page's own options, as a minimal report has them (reportCommandLine); with none, CrashReportClient's
  // CommandLineRemoved outside an internal build)
  const options = reportCommandLine();
  const id = contact ? null : '';
  const set = { UserName: internal ? null : '', EpicAccountId: id, MachineId: id, LoginId: id, CommandLine: options || (internal ? null : 'CommandLineRemoved') };
  const out = ['<?xml version="1.0" encoding="UTF-8"?>', '<FGenericCrashContext>'];
  const root = (/<FGenericCrashContext>([^]*)<\/FGenericCrashContext>/.exec(xml) || ['', ''])[1];
  for (const sec of root.matchAll(/<([A-Za-z]\w*)>([^]*?)<\/\1>/g)) {
    const [, section] = sec;
    let body = sec[2];
    // (the one nested block the engine writes in RuntimeProperties, FGenericCrashContext::AddGPUBreadcrumbs: its GPU marker
    // names are left out with it, so the rest of the section is still sent)
    if (section === 'RuntimeProperties' && /<GPUBreadcrumbs>/.test(body)) {
      body = body.replace(/<GPUBreadcrumbs>[^]*?<\/GPUBreadcrumbs>/g, '');
      console.log('PAGE CRASH_REPORT GPUBreadcrumbs left out');
    }
    out.push('<' + section + '>');
    if (body.replace(/<([\w.-]+)>([^<]*)<\/\1>/g, '').trim()) {
      console.log('PAGE CRASH_REPORT ' + section + ' left out: it holds more than plain elements');
      out.push('</' + section + '>');
      continue;
    }
    const seen = new Set();
    for (const m of body.matchAll(/<([\w.-]+)>([^<]*)<\/\1>/g)) {
      let value = xmlUnescape(m[2]);
      let done = false;
      if (section === 'RuntimeProperties') {
        if (Object.hasOwn(set, m[1]) && set[m[1]] !== null) { value = set[m[1]]; done = true; }
        // (a call stack's frames with each URL as its file name, as a minimal report has them: the line mask would mask the
        // page's address in every frame, and the module's file name with it)
        if (m[1] === 'CallStack') { value = reportStack(value); done = true; }
        // (the portable call stack's frame lines only, as a minimal report has them: the line mask would take a long module
        // name for a token, and the frame could not be symbolized)
        if (m[1] === 'PCallStack') { value = reportFields.RuntimeProperties.PCallStack(value); done = true; }
        if (m[1] === 'UserDescription' || m[1] === 'bAllowToBeContacted') continue;
        if (m[1] === 'MachineId' || m[1] === 'LoginId' || m[1] === 'EpicAccountId') done = true;
        seen.add(m[1]);
      }
      if (!done && !listedForm(section, m[1], value)) value = masked(value);
      out.push('<' + m[1] + '>' + xmlEscape(value) + '</' + m[1] + '>');
    }
    if (section === 'RuntimeProperties') {
      // (a context the page built, or one from before the engine wrote them, gets the fields CrashReportClient sets; the browser
      // ID fields only where the engine writes them)
      for (const [k, v] of Object.entries(set)) if (!seen.has(k) && v !== null && k !== 'CommandLine' && k !== 'MachineId' && k !== 'LoginId') out.push('<' + k + '>' + v + '</' + k + '>');
    }
    out.push('</' + section + '>');
  }
  out.push('</FGenericCrashContext>', '');
  return out.join('\n');
}
// A context as it leaves, by ue-crash-detail: the minimal list of fields (cleanContext) or CrashReportClient's (standardContext).
// The module rename of cleanContext applies to both. contact: the player ticked "Allow us to contact you" (standard only: the
// account ID is sent)
function leavingContext(xml, contact) {
  if (crashDetail() !== 'standard') return cleanContext(xml);
  const bin = crashBinaries();
  const named = xmlField(xml, 'Wasm.Module');
  if (bin.module && named && named !== bin.module) {
    xml = xml.replace(/<PCallStack>[^]*?<\/PCallStack>/, (s) => s.split('\n').map((l) => (l.startsWith(named + ' ') ? bin.module + l.slice(named.length) : l)).join('\n'));
    xml = xmlSet(xml, 'Wasm.Module', xmlEscape(bin.module));
  }
  return standardContext(xml, !!contact);
}
// The game's log of this page load (OPFS logs/<Project>.log; the engine names its file in globalThis.ueLogFile), as "Download
// the log" and a standard report take it: { name, text, why, error, cut }. Without the engine's start-up line of the ID it keeps
// for this browser and any line that names the login or Epic account ID (a standard report's context carries the IDs it sends).
// tailBytes: read at most the file's last that many bytes, from its first whole line (cut: the bytes left out before it);
// forUpload: a file last written in the stop's own millisecond is not taken either (it may be another tab's write)
async function readGameLog({ tailBytes = 0, forUpload = false } = {}) {
  // UE's log lives in OPFS (Saved/Logs/<Project>.log, lowercased by the icase backend), unless Saved is in memory. The engine
  // names its file in globalThis.ueLogFile (WasmPlatformOutputDevices.cpp, when it picks the file at start-up): <Project>_2.log
  // when another tab of this site holds <Project>.log
  const named = typeof window.ueLogFile === 'string' && window.ueLogFile ? window.ueLogFile : '';
  const name = (named || (pageMeta('ue-project') || 'game') + '.log').toLowerCase();
  // Saved in memory this load: the browser refused OPFS (wasm-loader.js set ueSavedInMemory), or the engine's rule keeps it there
  // (?saved=memory, iOS: wasm-compat.js threading().savedOnOpfs, the rule WasmStartup.cpp applies)
  const refusedOpfs = window.ueSavedInMemory === true;
  const savedInMemory = refusedOpfs || !!(window.ueCompat && typeof window.ueCompat.threading === 'function' && window.ueCompat.threading().savedOnOpfs === false);
  try {
    // Only this page load's log (UE-415553). OPFS is shared by every page of this site, so a file there is this load's only when
    // this load's engine wrote it: the engine started, named its log (a stop before it picked its log, a module that did not
    // compile or a memory the browser refused, leaves the file of an earlier session, or of another tab running the game now),
    // and keeps Saved on OPFS (with Saved in memory the OPFS file of that name is an earlier session's, or another tab's that
    // writes it now). The engine holds the file it named with the one sync access handle OPFS gives a file
    // (WasmPlatformOutputDevices.cpp: another tab's engine takes <Project>_2.log), so no other page writes it while it runs. Its
    // Workers end when the game stops (stopGame), which lets go of the file: a tab opened after that may take the name and write
    // it, so a file last written after the stop is that tab's
    if (!engineRan) throw Object.assign(new Error('the game did not start in this page load'), { name: 'NotStarted' });
    if (!named) throw Object.assign(new Error('the game stopped before it opened its log'), { name: 'NotNamed' });
    if (savedInMemory) throw Object.assign(new Error('the game keeps Saved in memory in this page load'), { name: 'SavedInMemory' });
    const root = await navigator.storage.getDirectory();
    const logs = await (await root.getDirectoryHandle('logs')).getFileHandle(name);
    const file = await logs.getFile();
    // (no margin: a write after the stop may be another tab's, so it fails closed, as does a file with no time; an engine still
    // running holds the file, so no other page has written it)
    if (!(typeof file.lastModified === 'number' && (forUpload && stoppedAt ? file.lastModified < stoppedAt : file.lastModified <= (stoppedAt || Date.now())))) {
      throw Object.assign(new Error('the log file was written after the game stopped (it may be another tab\'s)'), { name: 'NotThisSession' });
    }
    // without the engine's start-up line of the ID it keeps for this browser (App.cpp: "MachineId=<LoginId>", the field a crash
    // report leaves out), and any line that names the login or Epic account ID
    // (only the tail when asked: a long session's log is not read whole for a report that keeps its end)
    const tail = tailBytes > 0 && typeof file.size === 'number' && file.size > tailBytes && typeof file.slice === 'function';
    let raw = await (tail ? file.slice(file.size - tailBytes) : file).text();
    let cut = 0;
    if (tail) {
      const nl = raw.indexOf('\n');
      cut = file.size - tailBytes + (nl >= 0 ? new TextEncoder().encode(raw.slice(0, nl + 1)).length : tailBytes);
      raw = nl >= 0 ? raw.slice(nl + 1) : '';
    }
    const text = raw.split('\n').filter((l) => !/\b(?:MachineId|LoginId|EpicAccountId)\s*[=:]/i.test(l)).join('\n');
    return { name, text, why: text ? '' : 'The game\'s log (' + name + ') is empty.', error: '', cut };
  } catch (e) {
    const kind = e && e.name;
    const why = kind === 'NotStarted' ? 'The game did not start, so it wrote no log of its own.'
      : kind === 'NotNamed' ? 'The game stopped before it opened its log, so this file has no log of the game.'
      : kind === 'SavedInMemory' ? (refusedOpfs
        ? 'The game\'s log is kept in memory in this browser (it does not let the game store files here, e.g. in private browsing), so the page cannot read it.'
        : 'The game\'s log is kept in memory in this browser (Saved is in memory: iOS, or ?saved=memory), so the page cannot read it.')
      : kind === 'NotFoundError' ? 'The game\'s log (' + name + ') is not in this site\'s storage.'
      : kind === 'NotThisSession' ? 'The game\'s log file in this site\'s storage was written after the game stopped, so it may be another tab\'s and this file has no log of the game.'
      : 'The game\'s log could not be read (' + e + ').';
    return { name, text: '', why, error: String(e && e.message ? e.message : e), cut: 0 };
  }
}
// The log a standard report carries (CrashReportClient uploads the game's log with bSendLogFile): this page load's game log,
// each line through the page's line mask (redactLine: no command line, query, key=value secret or token-like run), at most its
// last 4 MiB (UTF-8 bytes, as uploaded). { file: <Project>.log, text } or { file: '', why } when there is none (the game did not
// start, Saved in memory)
const CRASH_LOG_MAX = 4 * 1024 * 1024;
async function crashLogFile() {
  if (crashDetail() !== 'standard' || !crashSendsLog()) return { file: '', text: '', why: 'not sent (' + (crashDetail() !== 'standard' ? 'ue-crash-detail minimal' : 'ue-crash-send-log 0') + ')' };
  const log = await readGameLog({ tailBytes: CRASH_LOG_MAX, forUpload: true });
  if (!log.text) return { file: '', text: '', why: log.why };
  learnMounts(log.text);
  let text = log.text.split('\n').map(redactLine).join('\n');
  let cut = log.cut;
  // (the mask can lengthen a line: the cap is applied again to the masked bytes, at a character's start, with room kept for
  // the line that says how much was left out)
  const room = CRASH_LOG_MAX - 64;
  const bytes = new TextEncoder().encode(text);
  if (bytes.length > room) {
    let start = bytes.length - room;
    while (start < bytes.length && (bytes[start] & 0xc0) === 0x80) start++;
    text = new TextDecoder().decode(bytes.subarray(start));
    cut += start;
  }
  if (cut) text = '[the log\'s first ' + cut + ' bytes left out]\n' + text;
  return { file: (pageMeta('ue-project') || 'game').replace(/[^\w.+-]/g, '_').slice(0, 100) + '.log', text, why: '' };
}
// The crash type of a context the page completes, by the page's kind (the engine's own context has its type: OutOfMemory
// after FPlatformMemory::OnOutOfMemory, GPUCrash after the RHI's lost device, WasmPlatformCrashContext.cpp)
const pageCrashTypes = { 'out-of-memory': 'OutOfMemory', 'device-lost': 'GPUCrash' };
// The crash context of a stop: the engine's, else its session template or a minimal context completed from what the page saw,
// with the page's fields; leavingContext then reduces it as ue-crash-detail says. kind: the page's kind (abort, out-of-memory,
// device-lost, page)
async function crashContext(block, kind, message) {
  const bin = crashBinaries();
  let xml = block && block.context ? block.context : '';
  const source = xml ? 'engine' : block && block.session ? 'session' : 'page';
  const stack = crashSeen.stacks[0] || '';
  const jsMessage = crashSeen.abort ? 'Aborted(' + crashSeen.abort + ')' : message;
  if (!xml) {
    const guid = 'UECC-Wasm-' + [...crypto.getRandomValues(new Uint8Array(16))].map((b) => b.toString(16).padStart(2, '0')).join('').toUpperCase() + '_0000';
    xml = block && block.session ? block.session : '<?xml version="1.0" encoding="UTF-8"?>\n<FGenericCrashContext>\n<RuntimeProperties>\n'
      + '<CrashVersion>3</CrashVersion>\n<CrashGUID>' + guid + '</CrashGUID>\n<IsEnsure>false</IsEnsure>\n<IsAssert>false</IsAssert>\n'
      + '<CrashType>' + (pageCrashTypes[kind] || 'Crash') + '</CrashType>\n<ErrorMessage>@@UE_WASM_ERROR_MESSAGE@@</ErrorMessage>\n'
      + '<GameName>UE-' + xmlEscape(pageMeta('ue-project')) + '</GameName>\n<ExecutableName>' + xmlEscape(pageMeta('ue-game') || pageMeta('ue-project')) + '</ExecutableName>\n'
      + '<MemoryStats.bIsOOM>0</MemoryStats.bIsOOM>\n<PlatformName>Wasm</PlatformName>\n<PlatformNameIni>Wasm</PlatformNameIni>\n<CommandLine></CommandLine>\n'
      + '<CallStack>@@UE_WASM_CALLSTACK@@</CallStack>\n<PCallStack></PCallStack>\n<PCallStackHash></PCallStackHash>\n</RuntimeProperties>\n'
      + '<PlatformProperties>\n</PlatformProperties>\n</FGenericCrashContext>\n';
    // (the session template says Crash: a stop the page classified is an out-of-memory or a lost GPU device)
    if (pageCrashTypes[kind]) xml = xmlSet(xmlSet(xml, 'CrashType', pageCrashTypes[kind]), 'IsAssert', 'false');
    if (kind === 'out-of-memory') xml = xmlSet(xml, 'MemoryStats.bIsOOM', '1');
    const portable = await portableStack(stack, bin.module);
    xml = xml.replace('@@UE_WASM_ERROR_MESSAGE@@', () => xmlEscape(jsMessage)).replace('@@UE_WASM_CALLSTACK@@', () => xmlEscape(stack))
      .replace(/<PCallStack>[^]*?<\/PCallStack>/, () => portable.section);
    xml = xmlSet(xml, 'PCallStackHash', portable.hash);
    // the session template was serialized when the engine started; the crash is when the page first saw it (crashSeen.first),
    // not when the report is built
    const started = window.Module && Module.ueCrash && Number(Module.ueCrash.started) || 0;
    xml = xmlSet(xml, 'SecondsSinceStart', String(Math.max(0, Math.round(((crashSeen.first || performance.now()) - started) / 1000))));
  }
  // what the page knows: its kind, the thread of a trap's JavaScript stack
  return pageFields(xml, [['Wasm.ContextSource', source], ['Wasm.PageKind', kind], ...(source === 'engine' ? [] : [['Wasm.JsThread', crashSeen.thread || 'unknown']])]);
}
// The page's own platform fields added to a context (a stop's and an ensure's): the given ones, the browser's name, major version
// and OS (what the upload's own User-Agent header says), the module and its symbol map; each replaces any the context had
// (Wasm.Module stays the engine's too: cleanContext renames it)
function pageFields(xml, fields) {
  const bin = crashBinaries();
  const browser = window.ueCompat && window.ueCompat.browser ? window.ueCompat.browser() : {};
  const all = [...fields, ['Wasm.Browser', [browser.name, browser.version ? String(browser.version).split('.')[0] : '', browser.os].filter(Boolean).join(' ')],
    ['Wasm.Module', bin.module], ['Wasm.Symbols', bin.symbols]];
  for (const [k] of all) if (k !== 'Wasm.Module') xml = xml.replace(new RegExp('<' + tagRe(k) + '>[^<]*</' + tagRe(k) + '>\\n?', 'g'), '');
  const extra = all.map(([k, v]) => '<' + k + '>' + xmlEscape(v) + '</' + k + '>\n').join('');
  return xml.includes('</PlatformProperties>') ? xml.replace('</PlatformProperties>', () => extra + '</PlatformProperties>') : xml;
}
// CrashReportClient's upload (Engine/Source/Runtime/CrashReportCore/Private/CrashUpload.cpp FCrashUploadToDataRouter): the header
// ('CR1', the report folder and <folder>.uecrash as 260-character ANSI arrays, the uncompressed size, the file count), then
// each file (its index, its name as a 260-character array, its bytes as a sized array), all little-endian, the whole
// zlib-compressed (CompressionStream 'deflate' is zlib; without it, stored deflate blocks, still valid zlib)
function crashContainer(folder, files) {
  const ansi = (s, min) => { const b = new Uint8Array(Math.max(s.length, min)); for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) < 128 ? s.charCodeAt(i) : 63; return b; };
  const parts = [];
  const int = (v) => { const b = new Uint8Array(4); new DataView(b.buffer).setInt32(0, v, true); parts.push(b); };
  const arr = (s, min) => { const b = ansi(s, min); int(b.length); parts.push(b); };
  parts.push(new Uint8Array([67, 82, 49]));   // 'CR1'
  arr(folder, 260); arr(folder + '.uecrash', 260);
  const sizeAt = parts.length; int(0); int(files.length);
  files.forEach((f, i) => { int(i); arr(f.name, 260); int(f.data.length); parts.push(f.data); });
  const total = parts.reduce((n, p) => n + p.length, 0);
  new DataView(parts[sizeAt].buffer).setInt32(0, total, true);
  const out = new Uint8Array(total);
  let at = 0; for (const p of parts) { out.set(p, at); at += p.length; }
  return out;
}
async function zlib(bytes) {
  if (typeof CompressionStream === 'function') {
    try { return new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(new CompressionStream('deflate'))).arrayBuffer()); } catch (e) { /* stored blocks below */ }
  }
  const blocks = Math.max(1, Math.ceil(bytes.length / 65535));
  const out = new Uint8Array(2 + bytes.length + blocks * 5 + 4);
  out[0] = 0x78; out[1] = 0x01;
  let at = 2, a = 1, b = 0;
  for (let i = 0; i < blocks; i++) {
    const chunk = bytes.subarray(i * 65535, (i + 1) * 65535);
    out[at++] = i === blocks - 1 ? 1 : 0;
    out[at++] = chunk.length & 255; out[at++] = chunk.length >> 8; out[at++] = ~chunk.length & 255; out[at++] = (~chunk.length >> 8) & 255;
    out.set(chunk, at); at += chunk.length;
  }
  for (let i = 0; i < bytes.length; i++) { a = (a + bytes[i]) % 65521; b = (b + a) % 65521; }
  new DataView(out.buffer).setUint32(at, ((b << 16) | a) >>> 0, false);
  return out;
}
// The JSON report (ue-crash-format json, and WasmCrashInfo.json in the container), from the context as it leaves (cleanContext):
// its kind, the context's type, GUID, reduced error message and call stack, and the staged binaries' file names and sha1s (the
// build's public file hashes)
function crashJson(kind, xml, log) {
  const bin = crashBinaries();
  const detail = crashDetail();
  return { version: 3, project: pageMeta('ue-project'), kind, crash_type: xmlField(xml, 'CrashType'), crash_guid: xmlField(xml, 'CrashGUID'),
    error_message: xmlField(xml, 'ErrorMessage'), callstack: xmlField(xml, 'CallStack'), context_source: xmlField(xml, 'Wasm.ContextSource') || (kind === 'ensure' ? 'engine' : 'page'),
    files: bin.files.map((f) => ({ url: urlFile(f.url), ...(/^[0-9a-f]{1,128}$/i.test(f.sha1 || '') ? { sha1: f.sha1 } : {}) })), symbols: bin.symbols,
    // what the player gave in the send dialog (withPlayer): the opt-in to be contacted (false unless the player ticked it), and
    // the comment and the address only when there are any
    allow_contact: xmlField(xml, 'bAllowToBeContacted') === 'true',
    ...(xmlField(xml, 'UserDescription') ? { user_comment: xmlField(xml, 'UserDescription') } : {}),
    ...(xmlField(xml, 'Wasm.UserContact') ? { contact: xmlField(xml, 'Wasm.UserContact') } : {}),
    // (standard: the log's file name in the upload, or why there is none)
    // (standard only: a minimal report's fields are as before the setting)
    ...(detail === 'standard' ? { detail, log: log && log.file ? log.file : '', ...(log && !log.file && log.why ? { log_missing: log.why } : {}) } : {}) };
}
// What an upload's log line says, so the receiver can find the report: its CrashGUID, the endpoint (origin and path; never
// its query) and the response's own request id. A cross-origin response shows the page a header only when it lists it in
// Access-Control-Expose-Headers (Data Router answers X-Epic-Correlation-ID without exposing it), else "none". Each value as a
// plain token, so no response or context text reaches the log as it is
const logToken = (s) => String(s || '').replace(/[^\w.:\-]/g, '').slice(0, 100) || 'none';
const crashGuid = (xml) => logToken(xmlField(xml, 'CrashGUID'));
const crashEndpoint = (target) => { try { const u = new URL(target); return u.origin + u.pathname; } catch (e) { return 'none'; } };
function crashRequestId(response) {
  const headers = response && response.headers;
  if (!headers || typeof headers.get !== 'function') return 'none';
  for (const name of ['X-Epic-Correlation-ID', 'X-Request-ID']) { const v = headers.get(name); if (v) return logToken(v); }
  return 'none';
}
// One report in the chosen format, ready to upload: { format, kind, guid, target, type, body }; kind 'ensure' is the engine's
// non-fatal report (its own context); xml: the context as it leaves (leavingContext); log: crashLogFile's (standard only)
async function crashBuild(url, kind, xml, log) {
  const format = pageMeta('ue-crash-format', 'json') === 'crc' ? 'crc' : 'json';
  const report = crashJson(kind, xml, log);
  const withLog = !!(log && log.file && log.text);
  let body, type, target = url;
  if (format === 'json') {
    body = new TextEncoder().encode(JSON.stringify({ ...report, context: xml, ...(withLog ? { log_text: log.text } : {}) }));   // bytes: the keepalive limit counts them
    type = 'application/json';
  } else {
    const encode = (s) => new TextEncoder().encode(s);
    const folder = xmlField(xml, 'CrashGUID') || 'UECC-Wasm-unknown_0000';
    const files = [{ name: 'CrashContext.runtime-xml', data: encode(xml) }, { name: 'WasmCrashInfo.json', data: encode(JSON.stringify(report, null, 1)) }];
    // (CrashReportClient uploads the game's log beside the context, under the log's own file name)
    if (withLog) files.push({ name: log.file, data: encode(log.text) });
    body = await zlib(crashContainer(folder, files));
    type = 'application/octet-stream';
  }
  target = crashTarget(url, xml);
  return { format, kind, guid: crashGuid(xml), target, type, body };
}
// Where a report goes, whole (the upload's URL, and what the send dialog's details show): the endpoint without a fragment; the
// crc format adds FCrashUploadToDataRouter's query: AppID, AppVersion (the engine version), AppEnvironment (Dev for an internal
// build), UploadType, UserID (LoginId|EpicAccountId|OperatingSystemId: minimal, each empty, a report carries no id of the player
// or browser; standard, the context's LoginId and EpicAccountId as it sends them, so both empty without the player's tick, and
// no operating system ID, which the web has none of)
// (Data Router refuses a report without an AppVersion: the minimal context the page builds before the engine registered its
// crash block has no EngineVersion)
function crashTarget(url, xml) {
  const u = new URL(url);
  u.hash = '';
  if (pageMeta('ue-crash-format', 'json') === 'crc') {
    const params = new URLSearchParams({ AppID: 'CrashReporter', AppVersion: xmlField(xml, 'EngineVersion') || 'Wasm-unknown',
      AppEnvironment: /^(true|1)$/i.test(xmlField(xml, 'IsInternalBuild')) ? 'Dev' : 'Release', UploadType: 'crashreports',
      UserID: crashDetail() === 'standard' ? [xmlField(xml, 'LoginId'), xmlField(xml, 'EpicAccountId')].map((v) => v.replace(/[^\w-]/g, '').slice(0, 64)).join('|') + '|' : '||' });
    params.forEach((v, k) => u.searchParams.set(k, v));
  }
  return u.toString();
}
// One upload of a built report (crashBuild); a retry sends the same bytes
async function crashPost(r) {
  // keepalive (the upload outlives a reload) only under the browser's 64 KB keepalive limit
  const response = await fetch(r.target, { method: 'POST', mode: 'cors', keepalive: r.kind !== 'ensure' && r.body.length < 60000, credentials: 'omit', referrerPolicy: 'no-referrer', headers: { 'Content-Type': r.type }, body: r.body });
  console.log('PAGE CRASH_REPORT sent ' + r.format + ' ' + r.kind + ' ' + r.body.length + ' bytes, status ' + (response && response.status)
    + ', CrashGUID ' + r.guid + ', endpoint ' + crashEndpoint(r.target) + ', request id ' + crashRequestId(response));
  // (an endpoint that refuses the report is a failed upload: the button offers it again)
  if (!response || response.status < 200 || response.status >= 300) throw new Error('the endpoint answered HTTP ' + (response && response.status));
}
let crashSent = false;
let crashPending = null;   // the stop's report as it is assembled: a promise of { url, kind, full, xml, log } (prepared), or of null when none is sent
// Out-of-memory stops are reported only when the project asks for them (ue-crash-oom 1, setting bCrashReportOutOfMemory): on
// phones and tablets the browser's memory limit, not a bug, ends most of them
const reportsOutOfMemory = () => pageMeta('ue-crash-oom', '0') === '1';
// What the player adds in the send dialog (consent "ask" only; UE-415554), as CrashReportClient's dialog has it: a comment
// (UserDescription, at most CrashReportClient's UserCommentSizeLimit default of 4000 characters) and "Allow us to contact you"
// (bAllowToBeContacted), which is off until the player ticks it (the InfoSec review of web crash reports); with it ticked, the
// email address the player types (Wasm.UserContact), and under ue-crash-detail standard the context's EpicAccountId, which is
// what CrashReportClient's opt-in adds (playerContext). The comment passes the page's line mask (redactLine), as every line the page writes out does, so a pasted
// address's query or a token in it is masked (as one text, so a key and its value on two lines are masked too); the dialog's details show the report as it leaves. A report sent without the
// dialog (consent "always", an ensure) says bAllowToBeContacted false and carries no comment and no address
const COMMENT_LIMIT = 4000;
// The address is checked where the player types it, so what the report carries is a plain address and nothing else: ASCII
// only, a local part of RFC 5322's atext and dots (no space, control, bidirectional or zero-width character, look-alike letter
// or quote), a domain of letters, digits and hyphens with at least one dot
const CONTACT_SHAPE = /^(?=[^@]{1,64}@)[A-Za-z0-9!#$%&'*+/=?^_`{|}~-]+(?:\.[A-Za-z0-9!#$%&'*+/=?^_`{|}~-]+)*@[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)+$/;
// (at most COMMENT_LIMIT UTF-16 units, never cut between the two halves of a character)
const clipComment = (t) => t.length <= COMMENT_LIMIT ? t : t.slice(0, COMMENT_LIMIT).replace(/[\uD800-\uDBFF]$/, '');
// Characters that change how a comment reads without being seen, Unicode's format characters (bidirectional controls, marks
// and isolates, zero-width characters, the soft hyphen, the byte order mark): left out of the comment; the line and paragraph
// separators are written as line breaks
const INVISIBLE = /\p{Cf}/gu;
// The comment's own masks, after the page's line mask (redactLine): a value after a key whose letters mix Latin with Cyrillic
// or Greek (a look-alike of a key the line mask knows, "password" with a Cyrillic letter for its "a": no word of any language
// mixes them), and a run of 20 or more letters and digits with both in it (a code or token shorter than the line mask's 32);
// a run next to a '/' or '\' is a path's name, left to the line mask's path rule
const MIXED_KEY = /(?=[\p{L}\p{N}_-]*\p{Script=Latin})(?=[\p{L}\p{N}_-]*[\p{Script=Cyrillic}\p{Script=Greek}])[\p{L}\p{N}_-]+(["']?\s*[=:]\s*)("(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'|[^\s,]+)/gu;
function commentMask(t) {
  return t.replace(MIXED_KEY, (m, sep, value) => m.slice(0, m.length - sep.length - value.length) + sep + '[removed]')
    .replace(/[A-Za-z0-9+_-]{20,}={0,2}/g, (run, at, s) => (/[A-Za-z]/.test(run) && /\d/.test(run) && !/^UECC-/.test(run)
      && !/[/\\]/.test((s[at - 1] || '') + (s[at + run.length] || '')) ? '[token removed]' : run));
}
// The full-width forms of ASCII (U+FF01 to U+FF5E, a full-width "=" in "password=") as ASCII, so the masks read them; no other
// compatibility mapping (NFKC would turn some characters into a space and a mark, which ends a value early)
const halfWidth = (t) => t.replace(/[\uFF01-\uFF5E]/g, (c) => String.fromCharCode(c.charCodeAt(0) - 0xFEE0));
function playerInput(comment, allowContact, address) {
  const text = clipComment(halfWidth(String(comment || '').normalize('NFC')).replace(/\r\n?|[\u2028\u2029]/g, '\n').replace(INVISIBLE, '')
    .replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F]/g, '').trim());
  const contact = allowContact ? String(address || '').trim() : '';
  const valid = !!allowContact && contact.length <= 254 && CONTACT_SHAPE.test(contact);
  return { comment: text ? clipComment(commentMask(redactLine(text))) : '', allowContact: valid, contact: valid ? contact : '',
    // (ticked without a usable address: the dialog asks for one instead of sending)
    contactMissing: !!allowContact && !valid };
}
// A report's context (as leavingContext left it, without either field) with the player's fields, in CrashReportClient's places:
// UserDescription and bAllowToBeContacted in RuntimeProperties; the page's own Wasm.UserContact in PlatformProperties
function withPlayer(xml, player) {
  const p = player || { comment: '', allowContact: false, contact: '' };
  let out = xml.replace('</RuntimeProperties>', () => (p.comment ? '<UserDescription>' + xmlEscape(p.comment) + '</UserDescription>\n' : '')
    + '<bAllowToBeContacted>' + (p.allowContact ? 'true' : 'false') + '</bAllowToBeContacted>\n</RuntimeProperties>');
  if (p.allowContact && p.contact) out = out.replace('</PlatformProperties>', () => '<Wasm.UserContact>' + xmlEscape(p.contact) + '</Wasm.UserContact>\n</PlatformProperties>');
  return out;
}
// The stop's context as it leaves for one player input (crashReport's prepared): a standard report sends the account and
// browser IDs only when the player ticked "Allow us to contact you" (with a usable address), so its context is rebuilt then;
// otherwise the one assembled at the stop
function playerContext(prepared, player) {
  const contact = !!(player && player.allowContact);
  return withPlayer(contact && crashDetail() === 'standard' ? leavingContext(prepared.full, true) : prepared.xml, player);
}
// What the dialog's "Show details" shows: the files the report is made of, as they leave (the json format's body, or the crc
// container's files, a standard report's log too), and where they go (the whole URL the upload uses, its query included)
function reportPreview(prepared, xml) {
  const format = pageMeta('ue-crash-format', 'json') === 'crc' ? 'crc' : 'json';
  const log = prepared.log;
  const withLog = !!(log && log.file && log.text);
  const report = crashJson(prepared.kind, xml, log);
  const to = 'POST ' + crashTarget(prepared.url, xml) + '\n\n';
  return format === 'json' ? to + JSON.stringify({ ...report, context: xml, ...(withLog ? { log_text: log.text } : {}) }, null, 1)
    : to + 'CrashContext.runtime-xml\n' + xml + '\nWasmCrashInfo.json\n' + JSON.stringify(report, null, 1) + (withLog ? '\n' + log.file + '\n' + log.text : '');
}
// The stop's report is settled and assembled at the stop under either consent, from what the page has then (its crash block,
// the JavaScript stacks), so a later error (a render-fence timeout after a main-thread stop, say) cannot supply its context;
// under consent "ask" the button opens the send dialog, and nothing leaves before its Send
function crashReport(kind, message) {
  const url = crashUrl();
  if (!url || crashPending) return;
  if (kind === 'out-of-memory' && !reportsOutOfMemory()) { console.log('PAGE CRASH_REPORT not sent: out of memory (ue-crash-oom 0)'); return; }
  crashSeen.first = crashSeen.first || performance.now();
  let guid = 'none';   // (for the failure line: none until the context is assembled)
  crashPending = (async () => {
    const block = await crashSettle();
    const args = (window.Module && Array.isArray(Module.arguments) ? Module.arguments : []).map(String);
    if ((block && block.flags & 1) || args.some((a) => /^-nocrashreports$/i.test(a))) { console.log('PAGE CRASH_REPORT not sent: -nocrashreports'); return null; }
    const full = await crashContext(block, kind, message);
    // (as it leaves without the player's tick: a standard report's context is rebuilt with the account ID for a ticked send)
    const xml = leavingContext(full, false);
    guid = crashGuid(xml);
    // (the engine's context can say out-of-memory where the page saw only the abort that followed it)
    if (xmlField(xml, 'CrashType') === 'OutOfMemory' && !reportsOutOfMemory()) { console.log('PAGE CRASH_REPORT not sent: out of memory (ue-crash-oom 0)'); return null; }
    console.log('PAGE CRASH_CONTEXT ' + JSON.stringify({ source: xmlField(xml, 'Wasm.ContextSource') === 'engine' ? 'engine' : block && block.session ? 'session' : 'page',
      type: xmlField(xml, 'CrashType'), guid: xmlField(xml, 'CrashGUID'), frames: (xml.match(/^.* 0x0{16} \+ /gm) || []).length }));
    // (the log as it was at the stop; the report's context and log are what the note describes, the comment is the player's)
    const log = await crashLogFile();
    if (crashDetail() === 'standard') console.log('PAGE CRASH_REPORT detail standard: log ' + (log.file ? log.file + ' ' + log.text.length + ' characters' : 'none (' + log.why + ')'));
    return { url, kind, full, xml, log };
  })().catch((e) => { console.log('PAGE CRASH_REPORT failed, CrashGUID ' + guid + ': ' + e); return null; });
  const b = $('report');
  // (a report that will not be sent is not offered: the button, its note and the dialog are withdrawn, and the dialog no longer opens)
  let withdrawn = false;
  crashPending.then((r) => {
    if (r) return;
    withdrawn = true;
    for (const id of ['report', 'report-note', 'report-dialog']) { const e = $(id); if (e) e.hidden = true; }
  });
  // one built report per player input: a retry of the same input sends the same bytes
  const built = new Map();
  // (true: uploaded; false: not uploaded; null: one was uploaded already or is on its way, so this asks for nothing)
  const send = async (player) => {
    if (crashSent) return null;
    crashSent = true;
    const prepared = await crashPending;
    if (!prepared) { if (b) { b.disabled = true; b.textContent = 'Report not sent'; } return false; }
    const key = JSON.stringify(player || null);
    let report = null;
    try {
      if (!built.has(key)) built.set(key, crashBuild(prepared.url, prepared.kind, playerContext(prepared, player), prepared.log));
      report = await built.get(key);
      await crashPost(report);
      if (b) { b.hidden = false; b.disabled = true; b.textContent = T('Report sent'); b.onclick = null; }
      return true;
    } catch (e) {
      // (a build that failed is not kept: a retry builds it again; a built report that failed to upload is sent again as is)
      if (!report) built.delete(key);
      console.log('PAGE CRASH_REPORT failed, CrashGUID ' + (report ? report.guid : crashGuid(prepared.xml)) + ': ' + e);
      // a failed upload can be sent again (with consent always from the card's button, under ask from the dialog)
      crashSent = false;
      if (b && !player) { b.disabled = false; b.hidden = false; b.onclick = () => send(null); }
      return false;
    }
  };
  if (pageMeta('ue-crash-consent', 'ask') === 'always') { send(null); return; }
  if (b) {
    b.hidden = false;
    b.disabled = false;
    b.onclick = () => { if (!withdrawn) reportDialog(send); };
    reportNote(url, null);
    // (once the report is assembled the line says what it holds: until then it names the log whenever ue-crash-send-log may
    // send one, so it never says less than the report sends)
    crashPending.then((r) => { if (r && !withdrawn) reportNote(url, r.log); });
  }
}
// One line under the error card's buttons (consent "ask" only): what the report holds (reportContext, crashJson) and the
// endpoint's host, so the player sees what is sent before opening the dialog
// log: the stop's assembled log (crashLogFile; null: not yet), for whether a standard report names the game's log
function reportNote(url, log) {
  const card = $('error');
  if (!card) return;
  let host = '';
  try { host = new URL(url).host; } catch (e) { return; }
  let note = $('report-note');
  const added = !note;
  if (added) {
    note = document.createElement('p');
    note.id = 'report-note';
    Object.assign(note.style, { margin: '8px 0 0', fontSize: '12px', color: 'var(--muted)' });
  }
  // (the browser and account IDs go only with the player's tick in the send dialog, which the line says; the log once the
  // report is assembled only when there is one)
  const sendsLog = log ? !!(log.file && log.text) : crashSendsLog();
  // (through the page strings, T, as the card's other texts; {host} is the endpoint's)
  note.textContent = (crashDetail() === 'standard'
    ? T("Sends this to {host}: the game's error report (where the error happened and its call stack, the game's name and version, its settings and memory figures, and, if you allow us to contact you, the ID the game keeps for this browser and your account ID if you signed in), your browser's name and version, the game files' checksums{log}.")
      .replace('{log}', () => (sendsLog ? T(" and the game's log") : ''))
    : T("Sends this to {host}: where the error happened and its call stack, the game's name and version, your browser's name and version, the web graphics tier, memory figures, the settings the page chose for this device (threading, sound, resolution, graphics tier), the game files' checksums and random IDs for this report.")).replace('{host}', () => host);
  if (!added) return;
  card.appendChild(note);
  // (the button's description too, so a screen reader reads it with the button)
  const button = $('report');
  if (button) button.setAttribute('aria-describedby', 'report-note');
}
// The send dialog (consent "ask"), CrashReportClient's in the error card: "Show details" (the report as it leaves), a comment,
// "Allow us to contact you" (off by default, and the dialog says so; with it ticked, an email address), Send and Don't send.
// Built here rather than in index.html, so a project's own template without it gets it too; ue-crash-contact "0" leaves the
// contact option out (CrashReportClient's bHideAllowToBeContactedOption). Its texts go through the page strings (T)
function reportDialog(send) {
  const card = $('error');
  const button = $('report');
  if (!card) return;
  let dialog = $('report-dialog');
  if (dialog) {
    dialog.hidden = false;
    if (button) button.hidden = true;
    const title = $('report-dialog-title');
    if (title && title.focus) title.focus();
    return;
  }
  const el = (tag, props, style) => { const e = document.createElement(tag); Object.assign(e, props || {}); if (style) Object.assign(e.style, style); return e; };
  const field = { width: '100%', boxSizing: 'border-box', font: 'inherit', fontSize: '14px', padding: '8px', marginTop: '4px', borderRadius: '6px',
    border: '1px solid var(--line)', background: '#1b1b1b', color: 'var(--text)' };
  const small = { margin: '4px 0 0', fontSize: '12px', color: 'var(--muted)' };
  dialog = el('div', { id: 'report-dialog' }, { marginTop: '12px', paddingTop: '12px', borderTop: '1px solid var(--line)', textAlign: 'left' });
  dialog.setAttribute('role', 'group');
  dialog.setAttribute('aria-labelledby', 'report-dialog-title');
  const title = el('strong', { id: 'report-dialog-title', textContent: T('Send an error report'), tabIndex: -1 }, { display: 'block', marginBottom: '8px', outline: 'none' });
  // Show details: the report as Send would upload it now (the comment and contact as they are typed, after the mask)
  const details = el('pre', { id: 'report-details', hidden: true });
  const toggle = el('button', { id: 'report-details-toggle', type: 'button', textContent: T('Show details') });
  toggle.setAttribute('aria-expanded', 'false');
  toggle.setAttribute('aria-controls', 'report-details');
  const commentLabel = el('label', { id: 'report-comment-label', htmlFor: 'report-comment', textContent: T('What were you doing when the game stopped? (optional)') }, { display: 'block', marginTop: '10px', fontSize: '14px' });
  const comment = el('textarea', { id: 'report-comment', rows: 3, maxLength: COMMENT_LIMIT, value: '' }, { ...field, resize: 'vertical' });
  comment.setAttribute('aria-describedby', 'report-comment-note');
  const commentNote = el('p', { id: 'report-comment-note', textContent: T('Your comment is sent with the report. Do not include passwords or other personal information.') }, small);
  const showContact = pageMeta('ue-crash-contact', '1') !== '0';
  const contact = el('input', { id: 'report-contact', type: 'checkbox', checked: false }, { margin: '0 8px 0 0' });
  contact.setAttribute('aria-describedby', 'report-contact-note');
  const contactLabel = el('label', { id: 'report-contact-label', htmlFor: 'report-contact', textContent: T('Allow us to contact you about this report') });
  const contactRow = el('div', { id: 'report-contact-row' }, { display: 'flex', alignItems: 'center', marginTop: '10px', fontSize: '14px' });
  const contactNote = el('p', { id: 'report-contact-note', textContent: T('Off by default. Unless you tick this, the report has no way to contact you.') }, small);
  const emailLabel = el('label', { id: 'report-email-label', htmlFor: 'report-email', textContent: T('Your email address'), hidden: true }, { display: 'none', marginTop: '8px', fontSize: '14px' });
  const email = el('input', { id: 'report-email', type: 'email', autocomplete: 'email', maxLength: 254, value: '', hidden: true, disabled: true }, field);
  const status = el('p', { id: 'report-status', textContent: '' }, { ...small, minHeight: '1em' });
  status.setAttribute('aria-live', 'polite');
  const sendButton = el('button', { id: 'report-send', type: 'button', className: 'primary', textContent: T('Send') });
  const cancel = el('button', { id: 'report-cancel', type: 'button', textContent: T("Don't send") });
  const actions = el('div', { className: 'row' }, { marginTop: '10px' });
  const input = () => playerInput(comment.value, showContact && !!contact.checked, email.value);
  const refresh = async () => {
    if (details.hidden) return;
    const prepared = await crashPending;
    details.textContent = prepared ? reportPreview(prepared, playerContext(prepared, input())) : '';
  };
  toggle.onclick = () => {
    details.hidden = !details.hidden;
    toggle.textContent = T(details.hidden ? 'Show details' : 'Hide details');
    toggle.setAttribute('aria-expanded', details.hidden ? 'false' : 'true');
    return refresh();
  };
  comment.oninput = () => refresh();
  email.oninput = () => { status.textContent = ''; return refresh(); };
  contact.onchange = () => {
    // the address is asked for only while the box is ticked, and is not kept when it is unticked
    const on = !!contact.checked;
    emailLabel.hidden = email.hidden = !on;
    // (the label's style says block, which would show it in spite of hidden)
    emailLabel.style.display = on ? 'block' : 'none';
    email.disabled = !on;
    if (!on) email.value = '';
    status.textContent = '';
    return refresh();
  };
  sendButton.onclick = async () => {
    const player = input();
    if (player.contactMissing) { status.textContent = T('Enter your email address, or untick "Allow us to contact you about this report".'); return false; }
    // (the inputs Send took are locked until it is done, so the details and the boxes show what leaves)
    sendButton.disabled = cancel.disabled = comment.disabled = contact.disabled = email.disabled = true;
    status.textContent = T('Sending...');
    const ok = await send({ comment: player.comment, allowContact: player.allowContact, contact: player.contact });
    sendButton.disabled = cancel.disabled = comment.disabled = contact.disabled = false;
    email.disabled = !contact.checked;
    if (ok !== false) { dialog.hidden = true; status.textContent = ''; } else status.textContent = T('The report could not be sent. Try again.');
    return ok;
  };
  cancel.onclick = () => {
    // nothing leaves: the dialog closes and the card's button offers it again
    dialog.hidden = true;
    if (button) { button.hidden = false; if (button.focus) button.focus(); }
    console.log('PAGE CRASH_REPORT dialog closed without sending');
  };
  dialog.appendChild(title);
  dialog.appendChild(toggle);
  dialog.appendChild(details);
  dialog.appendChild(commentLabel);
  dialog.appendChild(comment);
  dialog.appendChild(commentNote);
  if (showContact) {
    contactRow.appendChild(contact);
    contactRow.appendChild(contactLabel);
    dialog.appendChild(contactRow);
    dialog.appendChild(contactNote);
    dialog.appendChild(emailLabel);
    dialog.appendChild(email);
  }
  dialog.appendChild(status);
  actions.appendChild(sendButton);
  actions.appendChild(cancel);
  dialog.appendChild(actions);
  card.appendChild(dialog);
  if (button) button.hidden = true;
  console.log('PAGE CRASH_REPORT dialog opened' + (showContact ? ', contact off' : ', no contact option'));
  if (title.focus) title.focus();
}
// The engine's ensures ('ue-ensure' {context}, WasmPlatformCrashContext.cpp): non-fatal reports, only with ue-crash-ensures 1
// and consent always (the game goes on, so nobody is asked); the engine sends its first four distinct ones
window.addEventListener('ue-ensure', (event) => {
  const url = crashUrl();
  const d = event.detail || {};
  if (!url || pageMeta('ue-crash-ensures', '0') !== '1' || pageMeta('ue-crash-consent', 'ask') !== 'always' || typeof d.context !== 'string') return;
  // (no send dialog: no comment, bAllowToBeContacted false, and a standard ensure has no account ID)
  const xml = withPlayer(leavingContext(pageFields(d.context, [['Wasm.ContextSource', 'engine'], ['Wasm.PageKind', 'ensure']]), false), null);
  // (a standard ensure carries the log as it is then, when the browser lets the page read it while the game writes it)
  crashLogFile().then((log) => crashBuild(url, 'ensure', xml, log)).then(crashPost)
    .catch((e) => console.log('PAGE CRASH_REPORT ensure failed, CrashGUID ' + crashGuid(xml) + ': ' + e));
});
// The end card. The engine says it is ending ('ue-exit' {code}, WasmPage at engine exit: QuitGame, the console's
// exit, -UERunExitAfterReady); the page shows the card over the last frame: "Play again" reloads, and a project link
// (<meta name="ue-end-link" content="https://..."> with ue-end-link-text) is offered as a plain link the player clicks (a page
// cannot open a tab without a click). Code 0 is a normal end; any other code is an error card. When the engine says why it
// exited ({message}: the message box it exited on, which the browser cannot show; {question}: the box asked something, e.g.
// "load the default map instead?" for a map that is not packaged, and got no answer), the card shows that text instead of
// "The game has ended."
function gameEnded(code, doneLogged, message, question) {
  if (failed || coverState === 'ended') return;
  // (the engine closed its log file as it exited: a later error card's log download takes no file written after this)
  markEngineDone();
  message = String(message || '').trim().slice(0, 1000);
  if (code) { failKind('abort', 'The game ended with code ' + code + '.' + (message ? '\n\n' + message : '')); return; }
  coverTo('ended');
  if (message) console.log('PAGE END_MESSAGE ' + JSON.stringify({ message, question: !!question }));
  if (!doneLogged) console.log('UE_RUN DONE 0');   // the engine printed it already under -UERunExitAfterReady
  // A project's own template may lack the elements (Build/Wasm/Template): the card then keeps its own text
  const title = $('ended-title'), sub = $('ended-sub'), why = $('ended-why');
  if (message && sub) {
    if (title) title.textContent = T('The game stopped.');
    sub.textContent = message;
    if (question && why) { why.textContent = T('The game asked a question that cannot be answered in the browser, so it ended.'); why.hidden = false; }
  }
  if (harness) return;
  if (document.pointerLockElement) document.exitPointerLock();
  if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
  hint.hidden = true;
  const card = $('ended');
  const link = pageMeta('ue-end-link');
  const a = $('ended-link');
  if (link && /^https:\/\//.test(link)) { a.href = link; a.textContent = pageMeta('ue-end-link-text') || link; a.hidden = false; }
  card.hidden = false;
  cover.hidden = false;
  cover.classList.remove('lifting', 'click');
  $('art').hidden = true;
  $('steps').hidden = true;
}
window.addEventListener('ue-exit', (event) => {
  const d = event.detail || {};
  gameEnded(Number(d.code) || 0, !!d.done, typeof d.message === 'string' ? d.message : '', !!d.question);
});

// The engine opened a link (FPlatformProcess::LaunchURL) and the browser blocked the new tab: the page offers the
// link for the player to click (a click is a gesture, so that tab opens). Only http(s) links
window.addEventListener('ue-open-url', (event) => {
  const d = event.detail || {};
  const url = String(d.url || '');
  if (!d.blocked || !/^https?:\/\//i.test(url)) return;
  let bar = $('openurl');
  if (!bar) {
    bar = document.createElement('div');
    bar.id = 'openurl';
    bar.className = 'openurl';
    if (bar.setAttribute) bar.setAttribute('role', 'status');
    document.body.appendChild(bar);
  }
  bar.textContent = '';
  const a = document.createElement('a');
  a.href = url; a.target = '_blank'; a.rel = 'noopener'; a.textContent = T('Open the link') + ': ' + url;
  a.addEventListener('click', () => { bar.hidden = true; });
  bar.appendChild(a);
  bar.hidden = false;
  console.log('PAGE OPEN_URL offered');
});

// The engine's events ('page' is the page's own, sent by fail())
window.addEventListener('ue-error', (event) => {
  const d = event.detail || {};
  if (d.kind && d.kind !== 'page') failKind(d.kind, d.message);
});
// Lines that name a failure the player should hear about. A printed line opens the device-lost card only when the line is the
// RHI's: "WEBGPU ERROR device lost" or "WebGPU device lost" at the start of a line, after one or two "Fatal error: " or
// "HARNESS ABORT ", after the fatal line's "Fatal error: [File:...] [Line: n]" and its line break, after LogWebGPU's error
// or fatal prefix, or in Emscripten's "Aborted(...)". A printed line opens the out-of-memory card only when it is a stop:
// "Ran out of memory" (the line every out-of-memory stop prints: the platform's sized stop, the RHI's stop after a buffer mapped
// at creation fails, and the graphics device's out-of-memory stop, which comes with the RHI change that calls
// ueOnWebGPUOutOfMemory) or TraceLog's "OOM allocating <n> bytes" at the start of a line, after one or two "Fatal error: " or
// "HARNESS ABORT " (the fatal output device's lines, which the error stream can print twice), after the fatal line's
// "Fatal error: [File:...] [Line: n]" and its line break, or after LogMemory's or LogTrace's fatal prefix; and Emscripten's
// "Cannot enlarge memory" and its "Aborted(OOM)". A line that only carries the text (a WebGPU error the RHI or the bindings
// print with the browser's "Out of memory", "Freeing ... to handle out of memory") opens no card, nor does a line that only
// quotes a lost device. "The start of a line" is the start of the print: text after a line break inside a print is the
// engine's only in the fatal line's shape. An abort's message keeps the whole patterns (fail: abortKind)
function classifyLine(t) {
  if (/(?:^(?:HARNESS ABORT )?(?:Fatal error: ){0,2}|^(?:HARNESS ABORT )?(?:Fatal error: ){1,2}\[File:[^\]\n]*\] \[Line: \d+\]\s+|^(?:\[[^\]\n]*\])*LogWebGPU: (?:Error|Fatal(?: error)?): |^Aborted\()(?:WEBGPU ERROR device lost|WebGPU device lost)/.test(t)) return 'device-lost';
  if (/(?:^(?:HARNESS ABORT )?(?:Fatal error: ){0,2}|^(?:HARNESS ABORT )?(?:Fatal error: ){1,2}\[File:[^\]\n]*\] \[Line: \d+\]\s+|^(?:\[[^\]\n]*\])*Log(?:Memory|Trace): Fatal(?: error)?: )(?:Ran out of memory|OOM allocating \d)|^Cannot enlarge memory|^Aborted\((?:OOM\b|Cannot enlarge memory)/.test(t)) return 'out-of-memory';
  return null;
}
// An abort's message (onAbort, the window's error event, the game module's start failing): any text that names a lost device
// or running out of memory (in capitals: "Out of memory"; OOM only as a whole word, so "room" is not one), and each engine's
// refusal of the game's memory as its whole message, alone or after the loader's "The game could not start: " (or the error
// event's "Uncaught "): WebKit's
// "RangeError: Out of memory", V8's "RangeError: WebAssembly.Memory(): could not allocate memory" and SpiderMonkey's thrown
// string "out of memory". Another text that only contains "out of memory" in lower case (a TypeError's) is not one
const memoryRefusal = /^(?:Uncaught )?(?:The game could not start: )?(?:RangeError: (?:Out of memory|WebAssembly\.Memory\(\): could not allocate memory)|out of memory)$/;
function abortKind(t) {
  if (/WEBGPU ERROR device lost|WebGPU device lost/.test(t)) return 'device-lost';
  return /Ran out of memory|Out of memory|Cannot enlarge memory|\bOOM\b/.test(t) || memoryRefusal.test(t) ? 'out-of-memory' : null;
}
// This page's stops are anchored (PageContract.md, Page hooks): classifyLine and rememberLine take only the engine's own line
// shapes, so a printed line that quotes a browser's text cannot stop the game or lead its card. The WebGPU bindings may then
// print that text as the browser gave it. A project's own wasm-play.js without these anchors leaves it unset
window.ueStopsAnchored = true;

// A line under the bar that stays while loading (browser advice, a compat warning)
function notice(text) {
  const n = $('notice');
  n.textContent = n.hidden ? text : n.textContent + ' ' + text;
  n.hidden = false;
}
// A note for the playing page (a line under the bar is gone once the cover lifts): shown when the cover lifts, under the key hint
// (index.html #corner stacks them, so a sound prompt that shows after it moves it down instead of covering it),
// for 10 s or until its x is clicked; on a harness run (no cover) when the game is ready, so its captures show it. One at a
// time: a later note replaces one not shown yet
let toastText = '';
function toast(text) {
  toastText = String(text || '');
  if (lifted) showToast();
}
function showToast() {
  const box = $('toast');
  if (!toastText || failed || !box) return;
  $('toast-text').textContent = toastText;
  console.log('PAGE TOAST ' + toastText);
  toastText = '';
  box.hidden = false;
  let timer = 0;
  const close = () => {
    clearTimeout(timer);
    box.classList.add('leaving');
    setTimeout(() => { box.hidden = true; box.classList.remove('leaving'); }, 400);
  };
  timer = setTimeout(close, 10000);
  $('toast-close').onclick = close;
}
// GPU failures the page recovers from (Build/Template's part of the web RHI's hooks, WebGPUPipelines.cpp and WebGPUDevice.cpp):
// - a pipeline whose creation failed validation (a GPU short of a limit or a storage format a shader needs), or that the RHI did
//   not create because the shader exceeds the device's workgroup limits: the RHI skips it and calls ueOnWebGPUPipelineFailed
//   (kind, entry, message, fallback, limit): fallback is true on the deferred and desktop renderers, where a compute or
//   frame-critical failure reloads the page once on the forward renderer for this tab's session (sessionStorage: a saved menu
//   choice stands), except a compute failure with limit set (the shader exceeds the device's workgroup limits) on the deferred
//   renderer (tier, the RHI's sixth argument), unless the kernel is frame-critical: deferred runs the mobile renderer's kernels, so
//   forward fails the same way, and it is only logged. On the forward renderer a frame-critical failure
//   stops the game with a message instead of drawing broken frames; any other failure is logged (PAGE PIPELINE_FAILED) and the
//   game goes on. <meta name="ue-pipeline-fallback">: mobile (the default: the reload on the forward renderer; forward is the
//   same) or off (log only). A harness run reloads only with ?pipelinefallback=1
// - a lost device: the RHI calls ueOnWebGPUDeviceLost before its fatal error. <meta name="ue-device-lost">: stop (the default:
//   the error card; after a deferred or desktop start it also keeps this tab on the forward renderer, so the player's reload
//   starts forward) or reload (the page reloads, on the forward renderer after a deferred or desktop start; a
//   second loss within a minute, a loss after two automatic reloads in this tab's session, a harness run, or a page that
//   cannot keep the marker stops on the card)
// - a graphics device out of memory (an uncaptured GPUOutOfMemoryError): the RHI calls ueOnWebGPUOutOfMemory just before its
//   out-of-memory stop, whose card follows; after a deferred or desktop start the hook keeps this tab on the forward renderer,
//   as a lost device's stop does (recordGpuFallback), so the player's reload starts forward
// The next load says what happened in a toast after the cover lifts
const gpuFallbackKey = 'ue.' + (pageMeta('ue-project') || 'game') + '.gpuFallback';
const gpuRestartKey = 'ue.' + (pageMeta('ue-project') || 'game') + '.gpuRestart';
var recovering = false;   // a reload is under way: later errors are this failure's echo, not a new stop (var: fail() reads it)
(() => {
  let restart = null;
  try { restart = sessionStorage.getItem(gpuRestartKey); sessionStorage.removeItem(gpuRestartKey); } catch (e) { restart = null; }
  if (!restart) return;
  console.log('PAGE RESTART ' + restart);
  if (restart === 'pipeline' || restart === 'pipeline-desktop') toast("Switched to the forward renderer: this GPU couldn't run the desktop one.");
  else if (restart === 'pipeline-deferred') toast("Switched to the forward renderer: this GPU couldn't run the deferred one.");
  else if (restart === 'device-lost-mobile' || restart === 'device-lost-forward') toast('The graphics device was lost, so the game restarted on the forward renderer.');
  else if (restart === 'device-lost') toast('The graphics device was lost, so the game restarted.');
  else if (restart === 'gpu-oom-forward') toast('The graphics device ran out of memory, so the game now runs on the forward renderer.');
})();
function restartPage(marker, fallback, line) {
  try {
    if (fallback) sessionStorage.setItem(gpuFallbackKey, JSON.stringify(fallback));
    sessionStorage.setItem(gpuRestartKey, marker);
  } catch (e) { return false; }   // storage off: the next load could not tell (a loop), so no reload
  recovering = true;
  console.log(line);
  if (siteTimer) clearInterval(siteTimer);
  lifted = true;
  cover.hidden = false;
  cover.classList.remove('lifting', 'click');
  hint.hidden = true;
  $('progress-text').textContent = T(fallback ? 'Switching to the forward renderer...' : 'Restarting...');
  if (document.pointerLockElement) document.exitPointerLock();
  setTimeout(() => location.reload(), 1500);
  return true;
}
const fellBack = () => { try { return !!sessionStorage.getItem(gpuFallbackKey); } catch (e) { return true; } };
// The renderer this start runs, from its whole command line as the engine reads it (wasm-compat.js runningTier and its one
// reader of the tier switches, tierSwitches: any case, '-' or '/'): desktop, deferred or forward. Every fallback record reads
// it (recordGpuFallback; the failed-pipeline hook when the RHI names no tier). Without wasm-compat.js (which index.html loads
// before this script), the link's or the stage's own tier arguments, in any case with '-' or '/'
const runningTier = () => {
  const a = (window.Module && window.Module.arguments) || [];
  if (window.ueCompat && typeof window.ueCompat.runningTier === 'function') return window.ueCompat.runningTier(a);
  const has = (name) => a.some((x) => String(x).toLowerCase().replace(/^\//, '-') === name);
  return has('-webgpusm5') ? 'desktop' : has('-webgpumobiledeferred') && !has('-webgpunomobiledeferred') ? 'deferred' : 'forward';
};
// The kernels whose loss leaves no usable frame: without instance culling the forward scene is garbled, without it or the light
// grid the deferred or desktop frame is black. A render pipeline loses one material; three, the frame
const frameCritical = [
  { kind: 'compute', entry: /^(InstanceCull|GPUScene)/, what: 'GPU scene culling' },
  { kind: 'compute', entry: /^LightGrid/, what: 'the light grid' },
  { kind: 'render', entry: /^/, count: 3, what: 'the base pass' },
];
const pipelineFailures = { render: 0, compute: 0 };
const appleShaderFixes = 27;   // the Safari and iOS version with the shader validation fixes named below
window.ueOnWebGPUPipelineFailed = (kind, entry, message, fallback, limit, rhiTier) => {
  const test = /TestFailPipeline/.test((window.Module && window.Module.arguments || []).join(' '));   // the RHI's repro switch
  pipelineFailures[kind] = (pipelineFailures[kind] || 0) + 1;
  // fallback: the RHI runs the deferred or the desktop renderer (the switches say which; with neither, the engine started its
  // desktop tier by itself, as a true fourth argument meant before the deferred tier)
  const tier = rhiTier || (fallback ? (runningTier() === 'deferred' ? 'deferred' : 'desktop') : 'forward');
  console.log('PAGE PIPELINE_FAILED ' + kind + ' ' + (entry || '-') + ' ' + tier + (test ? ' (test)' : '') + (limit ? ' (device limit)' : '') + ': ' + String(message || '').slice(0, 300));
  if (pageMeta('ue-pipeline-fallback', 'mobile') === 'off' || failed || recovering) return;
  const critical = frameCritical.find((c) => c.kind === kind && c.entry.test(entry || '') && pipelineFailures[kind] >= (c.count || 1));
  // A device limit on deferred is one forward has too (the same mobile renderer kernels), so only a frame-critical kernel is
  // worth the reload; from desktop the kernel may not exist on forward, so it still reloads
  if (fallback && (critical || (kind === 'compute' && !(limit && tier === 'deferred'))) && !fellBack() && (!harness || query.get('pipelinefallback') === '1')) {
    if (restartPage('pipeline-' + tier, { why: 'pipeline', from: tier, kind, entry: entry || kind, at: Date.now() }, 'PAGE PIPELINE_FALLBACK forward from ' + tier + ' (' + (entry || kind) + ')')) return;
  }
  if (critical && !fallback) {
    const game = document.title && !document.title.includes('%') ? document.title : 'the game';
    // Safari and iOS before 27 reject some valid web shaders (WebKit 176473479 binary arithmetic, 177008615 identifiers,
    // 177012957 short-circuit && and ||, fixed in 27.0), so there the likely cause is the system, not the GPU: the stop names the
    // update (a browser stop, which fail() shows as a device stop on iOS); a Mac can also play now in another browser
    // An iOS browser other than Safari (Chrome's CriOS, ...) names no version (webkit 0): every iOS browser is WebKit, so the
    // system is still the likely cause; the stop names the update for a system older than 27 without guessing this one's version
    const who = window.ueCompat && window.ueCompat.browser ? window.ueCompat.browser() : {};
    // (an iPad in desktop mode whose user agent names a Safari version below 26 is not telling the system's: it runs WebGPU)
    const iosUnknown = who.os === 'iOS' && (!(who.webkit > 0) || (/Macintosh/.test(who.ua || '') && who.webkit < 26));
    if ((who.os === 'iOS' || (who.name === 'Safari' && who.os === 'macOS')) && ((who.webkit > 0 && who.webkit < appleShaderFixes) || iosUnknown)) {
      const ios = who.os === 'iOS';
      const what = ios ? (who.device === 'tablet' ? 'iPadOS' : 'iOS') : 'Safari';
      const where = ios ? 'Settings > General > Software Update' : 'System Settings > General > Software Update';
      const device = who.device === 'tablet' ? 'iPad' : 'iPhone';
      fail(iosUnknown
        ? `This ${device} could not build ${critical.what} (${entry || kind}). ${what} ${appleShaderFixes} fixed shader bugs that can cause this: `
          + `if this ${device} has an older version, update it in ${where}.` + (test ? ' [test]' : '')
        : `${what} ${Math.floor(who.webkit)} could not build ${critical.what} (${entry || kind}). ${what} ${appleShaderFixes} fixed shader bugs that `
          + `can cause this: update it in ${where}` + (ios ? '.' : ', or play it now in Chrome.') + (test ? ' [test]' : ''), 'browser');
      return;
    }
    fail("This GPU can't run " + game + ': it could not build ' + critical.what + ' (' + (entry || kind) + ').' + (test ? ' [test]' : ''), 'gpu');
  }
};
// A GPU stop on the deferred or desktop renderer (a lost device's stop, a graphics device out of memory): this tab's next start
// takes the forward renderer (wasm-compat.js gpuFallback), so the player's reload does not start the failing renderer again,
// and the restart marker makes that start say why in a toast. Only for a start with an explicit upper-tier argument: a start
// without one runs whatever the RHI picks. The tier is read from the switches (runningTier, the page's one reader), not from
// the RHI's 'ue-webgpu-tier' event: that comes only once the RHI has decided its tier, and a loss can come before it. Nothing
// on forward, after this tab's fallback, while the page reloads, after it
// stopped or ended, or on a harness run unless the link asks with ?gpufallback=1. Prints PAGE GPU_FALLBACK when it records
function recordGpuFallback(why, marker, extra) {
  const from = runningTier();
  if (from === 'forward' || fellBack() || recovering || failed || coverState === 'ended') return false;
  if (harness && query.get('gpufallback') !== '1') return false;
  // (the RHI's precedence: -WebGPUSM5 wins over -WebGPUNoSM5, except in a Linux browser, where -WebGPUNoSM5 wins and
  // runningTier() gives the mobile tier; -WebGPUNoMobileDeferred wins over -WebGPUMobileDeferred), read by the same reader as
  // runningTier (UE-414068: any case, '-' or '/')
  const asksUpperTier = window.ueCompat && window.ueCompat.asksUpperTier;   // (a project's own older wasm-compat.js: none)
  if (typeof asksUpperTier !== 'function' || !asksUpperTier((window.Module && window.Module.arguments) || [])) return false;
  try { sessionStorage.setItem(gpuFallbackKey, JSON.stringify({ why, from, at: Date.now(), ...extra })); sessionStorage.setItem(gpuRestartKey, marker); } catch (e) { return false; }   // storage off
  console.log('PAGE GPU_FALLBACK ' + marker + ' (from ' + from + ')');
  return true;
}
window.ueOnWebGPUDeviceLost = (reason, message) => {
  const why = String(reason || 'unknown') + ': ' + String(message || '');
  console.log('PAGE DEVICE_LOST ' + why.slice(0, 300));
  noteDeviceLost();   // before the reload: the reloaded start reads it if it gets no adapter
  // a lost device on the deferred or desktop renderer: this tab's next start takes the forward renderer, whether the page
  // reloads by itself (ue-device-lost reload) or the player reloads after the stop card (the default), so a reload does not
  // start the failing renderer again. A loss on forward records nothing, as before. The reload path deliberately keeps
  // runningTier(), the highest cooked tier
  const from = runningTier();
  const upper = from !== 'forward' && !fellBack();
  recordGpuFallback('device-lost', 'device-lost-forward');
  if (pageMeta('ue-device-lost', 'stop') !== 'reload' || harness || failed || recovering || coverState === 'ended') return false;
  const lastKey = 'ue.' + (pageMeta('ue-project') || 'game') + '.deviceLostAt';
  const countKey = 'ue.' + (pageMeta('ue-project') || 'game') + '.deviceLostReloads';
  let last = 0, count = 0;
  try {
    last = Number(sessionStorage.getItem(lastKey)) || 0;
    count = Number(sessionStorage.getItem(countKey)) || 0;
    sessionStorage.setItem(lastKey, String(Date.now()));
  } catch (e) { return false; }
  if (Date.now() - last < 60000) return false;   // twice in a minute: the card
  // a loss that comes back on every start, each more than a minute apart: two automatic reloads in this tab, then the card
  if (count >= 2) { console.log('PAGE DEVICE_LOST no reload: ' + count + ' automatic reloads in this tab'); return false; }
  try { sessionStorage.setItem(countKey, String(count + 1)); } catch (e) { return false; }   // counted before the reload is set up
  if (restartPage(upper ? 'device-lost-forward' : 'device-lost', upper ? { why: 'device-lost', from, at: Date.now() } : null,
    'PAGE DEVICE_LOST reload' + (upper ? ' on the forward renderer (from ' + from + ')' : ''))) return true;
  try { sessionStorage.setItem(countKey, String(count)); } catch (e) { /* storage off: no reload either way */ }   // no reload: not counted
  return false;
};
// A graphics device out of memory (an uncaptured GPUOutOfMemoryError): the RHI calls this on the browser main thread just before
// its out-of-memory stop, with device 'page' (the page's device) or 'engine' (a device the engine made). The stop and its card
// follow, so the hook only records (recordGpuFallback); its return value is not read
window.ueOnWebGPUOutOfMemory = (device) => {
  recordGpuFallback('gpu-out-of-memory', 'gpu-oom-forward', { device: device === 'engine' ? 'engine' : 'page' });
};

// The start-up steps, in order; the loader sets each one's state ('active', 'done', 'warn') and a detail line
const ueSteps = (() => {
  const order = [
    ['browser', 'Checking the browser'],
    ['gpu', 'Finding the graphics card'],
    ['settings', 'Picking the settings'],
    ['download', 'Downloading the game'],
    ['engine', 'Starting the engine'],
    ['site', 'Loading the level'],
  ];
  const list = $('steps');
  const rows = new Map();
  const started = new Map();
  for (const [id, label] of order) {
    const li = document.createElement('li');
    li.className = 'pending';
    li.innerHTML = '<span><span class="label"></span> <span class="detail"></span></span>';
    li.querySelector('.label').textContent = T(label);
    list.appendChild(li);
    rows.set(id, li);
  }
  function set(id, state, detail) {
    const li = rows.get(id);
    if (!li || (state === 'active' && failed)) return;   // after a stop no step spins again (a late byte count)
    if (state === 'active' && !started.has(id)) started.set(id, performance.now());
    li.className = state;
    if (detail !== undefined) li.querySelector('.detail').textContent = detail ? '(' + detail + ')' : '';
    if (state !== 'active') console.log('LOADSTEP ' + id + ' ' + state + ' ' + Math.round(performance.now()) + (detail ? ' ' + detail : ''));
  }
  // Seconds since the step went active, for its detail line ("0.3 s")
  const took = (id) => started.has(id) ? ((performance.now() - started.get(id)) / 1000).toFixed(1) + ' s' : '';
  // A step still active when the game is ready (no byte count reached its total) ends as done
  const finish = (id) => { const li = rows.get(id); if (li && li.className === 'active') set(id, 'done'); };
  // A stop (fail()): a step still active stops its spinner under the card and goes back to pending
  const stop = () => { for (const [id, li] of rows) if (li.className === 'active') set(id, 'pending'); };
  return { set, took, finish, stop };
})();

// The last stretch: the engine is up and loads the startup level (pipelines, textures). The page counts what the engine
// reports ('ue-progress' {fraction}, 'ue-warmup' {pso, textures}); without reports the bar eases from where it is towards 99 %
// (time constant tau s) until the ready signal
let siteTimer = null;
let warm = null;
window.addEventListener('ue-warmup', (event) => {
  const d = event.detail || {};
  if (!warm) warm = { most: 0, pso: 0, textures: 0 };
  warm.most = Math.max(warm.most, d.pso || 0);
  warm.pso = d.pso || 0;
  warm.textures = d.textures || 0;
});
let levelFraction = null;
window.addEventListener('ue-progress', (event) => {
  const d = event.detail || {};
  if (typeof d.fraction === 'number') levelFraction = Math.max(levelFraction || 0, Math.min(1, d.fraction));
});
// The level takes the line from the start-up download (progress above) and eases on from where the download left the bar.
// The engine streams the level's files while the download runs on, so on a slow network the level waits for bytes: the easing's
// time constant is a quarter of the download's remaining time at its rate so far, at least tau (Lyra, mobile tier: the engine
// was up at 7 s and ready at 19 s at 50 Mbit with half the start-up bytes in; at 10 Mbit up at 28 s, ready at 89 s, where tau
// alone left the bar at 98 % for the last 45 s). The level's line counts seconds or percent, whichever it started with: an
// engine's first 'ue-progress' (0 %) after seconds had been counted read as a step back
function siteStarted(tau) {
  coverTo('level');
  downloadOver();
  const from = shown, t0 = performance.now();
  const boot = window.ueBootDownload;
  if (boot && boot.at > boot.since && boot.total > boot.bytes) tau = Math.max(tau, (boot.total - boot.bytes) * (boot.at - boot.since) / boot.bytes / 4000);
  let unit = null;
  ueSteps.set('site', 'active');
  siteTimer = setInterval(() => {
    const t = (performance.now() - t0) / 1000;
    const eased = from + (0.99 - from) * (1 - Math.exp(-t / tau));
    if (warm && warm.most > 0 && warm.pso > 0) {
      const compiled = warm.most - warm.pso;
      progress(`Preparing shaders ${compiled} / ${warm.most}`, Math.max(eased * 0.5, from + (0.99 - from) * compiled / warm.most));
      ueSteps.set('site', 'active', `${compiled} / ${warm.most}`);
    } else if (warm && warm.textures > 0) {
      progress(`Loading textures (${warm.textures} left)`, eased);
      ueSteps.set('site', 'active', `${warm.textures} textures left`);
    } else {
      if (!unit) unit = levelFraction ? 'percent' : 'seconds';
      const counted = levelFraction !== null ? from + (0.99 - from) * levelFraction : 0;
      if (unit === 'percent') progress(`Loading the level... ${Math.round(levelFraction * 100)} %`, Math.max(eased * 0.5, counted));
      else progress('Loading the level... ' + t.toFixed(0) + ' s', Math.max(eased, counted));
    }
  }, 250);
  // A build that never sends the ready signal still gets the page back after two minutes
  setTimeout(gameReady, 120000);
}
// The pipeline hold (web.ReadyHoldPipelines, WasmPageBridge.cpp): the engine can keep the cover up after the ready signal while draws
// are still skipped for pipelines that compile (r.WebGPU.AsyncPipelines). It announces the hold with 'UE_RUN HOLD <cap ms>'
// before 'UE_RUN READY' and ends it with 'UE_RUN SETTLED <held ms> <settled|cap>' (main-thread lines, as the ready line; a
// build whose log does not reach the page sends the events 'ue-hold' {capMs} and 'ue-settled' {heldMs, reason}). The page
// only waits when the engine announced a hold, and at most the engine's cap plus 1 s. The engine's game-thread log (the
// 'Wasm pipelines: N draws skipped' reports) does not pass through Module.print, so the page cannot decide this itself.
// The hold pays only when the start-up download is in by ready: at 50 Mbit the boot containers were still
// arriving, the engine's sky light recapture waited on textures over the link, the hold reached its cap every time and the
// front end came 1.6-2.4 s later than with the cover lifted at ready. So the page follows the engine only when every start-up
// byte is in (wasm-loader.js ueBootDownload), or the rest arrives within 0.5 s at the rate measured so far, and otherwise
// lifts at ready; a load without byte counts (no service worker) follows the engine.
// <meta name="ue-pipeline-hold">: engine (follow the engine once the download is in, the default), always (follow the engine
// whatever the download) or off (lift at ready); ?hold= overrides it
const pipelineHold = (() => {
  const mode = String(query.get('hold') ?? pageMeta('ue-pipeline-hold', 'engine')).trim();
  let capMs = null, settled = null, proceed = null, readyAt = 0, timer = 0;
  // Why the start-up download rules the hold out ('' when it does not), and a PAGE HOLD download line
  function downloadPending() {
    const d = window.ueBootDownload;
    if (!d || !d.total) { console.log('PAGE HOLD download: no byte counts'); return ''; }
    const left = Math.max(0, d.total - d.bytes);
    const seconds = (d.at - d.since) / 1000;
    const rate = d.netBytes > 0 && seconds > 0 ? d.netBytes / seconds : 0;
    const eta = left <= 0.001 * d.total ? 0 : rate ? left / rate : Infinity;
    const text = `${megabytes(d.bytes)} of ${megabytes(d.total)} MB in at ready, ${megabytes(d.netBytes)} MB from the network`
      + (rate ? ` at ${(rate * 8 / 1e6).toFixed(0)} Mbit/s` : '') + (eta > 0 ? `, ${eta === Infinity ? 'no rate' : eta.toFixed(1) + ' s'} to go` : '');
    console.log('PAGE HOLD download: ' + text);
    return eta > 0.5 ? text : '';
  }
  function release(why) {
    if (!proceed) return;
    const next = proceed;
    proceed = null;
    clearTimeout(timer);
    console.log(`PAGE HOLD released ${why} ${Math.round(performance.now() - readyAt)} ms after ready`);
    next();
  }
  function announce(ms) {
    if (proceed || readyAt) return;   // announced after ready: too late to hold
    capMs = Math.max(0, Number(ms) || 0);
  }
  function settle(text) {
    settled = text || 'settled';
    release(settled);
  }
  window.addEventListener('ue-hold', (e) => announce(e.detail && e.detail.capMs));
  window.addEventListener('ue-settled', (e) => settle(e.detail && e.detail.reason));
  return {
    // 'UE_RUN HOLD <cap ms>' and 'UE_RUN SETTLED <held ms> <reason>' (wasm-loader.js print)
    line(t) {
      const hold = /UE_RUN HOLD (\d+)/.exec(t);
      if (hold) announce(hold[1]);
      const done = /UE_RUN SETTLED (\d+) (\w+)/.exec(t);
      if (done) settle(done[2]);
    },
    begin(next) {
      readyAt = performance.now();
      if (mode === 'off' || mode === '0' || capMs === null || capMs === 0 || settled) { next(); return; }
      const pending = mode === 'always' ? '' : downloadPending();
      if (pending) { console.log('PAGE HOLD skipped: the download is not in (' + pending + ')'); next(); return; }
      proceed = next;
      console.log(`PAGE HOLD start: the engine holds up to ${capMs} ms`);
      if (!harness) $('progress-text').textContent = T('Ready: preparing shaders...');
      timer = setTimeout(() => release('page cap'), capMs + 1000);
    },
  };
})();
// The game's own ready signal. By default (<meta name="ue-ready" content="engine">) the engine's ready marker lifts the cover. A
// game whose first playable moment comes later (its own loading screen, a streamed level, a menu that builds after the first
// frame) sets "game": the engine's marker then starts a wait of at most ue-ready-wait seconds (default 60) for the game's signal,
// and the cover lifts on the signal, or on the engine's marker when the wait runs out (a PAGE READY fallback line). A game can
// also ask for the wait itself before the engine's marker: window.ue.expectGameReady(), or the log line UE_RUN GAME_READY_EXPECTED.
// The signal: window.ue.gameReady() on the page's main thread (from the engine: MAIN_THREAD_ASYNC_EM_ASM), the event
// 'ue-game-ready', or the log line UE_RUN GAME_READY (wasm-loader.js print). ?ready=engine|game overrides the meta
const readySignal = (() => {
  const mode = String(query.get('ready') ?? pageMeta('ue-ready', 'engine')).trim();
  const waitMs = Math.max(0, Number(pageMeta('ue-ready-wait', '60')) || 60) * 1000;
  let expected = mode === 'game';
  let engineAt = 0, timer = 0, signalled = false;
  return {
    expect() {
      if (expected || ready || engineAt) return;
      expected = true;
      console.log('PAGE READY the game will signal it is ready');
    },
    // the engine's marker: true when the page should go on to the ready state now
    engine() {
      if (!expected || signalled) return true;
      if (!engineAt) {
        engineAt = performance.now();
        console.log(`PAGE READY engine marker: waiting for the game's signal (at most ${waitMs / 1000} s)`);
        timer = setTimeout(() => {
          console.log(`PAGE READY fallback: no game signal ${waitMs / 1000} s after the engine marker`);
          readyNow();
        }, waitMs);
      }
      return false;
    },
    signal() {
      if (signalled || ready || failed) return;
      if (!expected) {
        // ue-ready engine (the default), and no expectGameReady(): the engine's marker alone lifts the cover, as before
        console.log('PAGE READY game signal ignored: the page waits for the engine marker (ue-ready engine)');
        return;
      }
      signalled = true;
      clearTimeout(timer);
      console.log('PAGE READY game signal ' + (engineAt ? Math.round(performance.now() - engineAt) + ' ms after the engine marker' : 'before the engine marker'));
      readyNow();
    },
  };
})();
// The game is ready (the engine's marker; with ue-ready=game, the game's signal): the last line, then the cover lifts (at once, or
// on the player's click with ue-start=click), after the engine's pipeline hold when it announced one
function gameReady() {
  if (ready || failed) return;
  if (!readySignal.engine()) return;
  readyNow();
}
function readyNow() {
  if (ready || failed) return;
  ready = true;
  coverTo('ready');
  if (siteTimer) clearInterval(siteTimer);
  ueSteps.set('site', 'done', ueSteps.took('site'));
  ueSteps.finish('download');
  $('progress-text').textContent = T(startOnClick ? 'Ready: click to play' : 'Ready');
  if (cover.setAttribute) cover.setAttribute('aria-busy', 'false');
  progressBar(1);
  document.body.dataset.ready = '1';
  pipelineHold.begin(readyProceed);
}
function readyProceed() {
  if (failed || coverState === 'ended') return;   // a hold that ends after the game did must not hide the end card
  if (harness) { lifted = true; showToast(); return; }
  $('progress-text').textContent = T(startOnClick ? 'Ready: click to play' : 'Ready');
  if (startOnClick) {
    coverTo('click');
    cover.classList.add('click');
    const start = () => {
      resumeAudio();
      if (window.Module && Module.ueWebPage) Module.ueWebPage.lock();
      liftCover();
    };
    cover.addEventListener('click', start, { once: true });
    // The keyboard starts it too (the cover takes the focus; Enter or Space)
    if (cover.setAttribute) cover.setAttribute('tabindex', '0');
    if (cover.focus) cover.focus();
    cover.addEventListener('keydown', (event) => { if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); start(); } });
    return;
  }
  liftCover();
}
// The intro-shell slot. A project script (index.html <meta name="ue-shell" content="shell.js">, staged through the
// project's Build/Wasm/Template) plays something of its own while the engine boots and hands over when the game is ready:
//   ue.shell.register({ show(container) { ... }, handoff() { return a Promise }, hideLoader: true });
// show() gets the cover's #shell element (the default art is hidden); hideLoader hides the steps and the bar; at ready the
// page calls handoff() and lifts the cover when it resolves (at most 3 s later). Arguments for the engine go in
// window.ueExtraArgs before the game starts. The shell's events are PAGE SHELL lines
const ueShell = (() => {
  let shell = null;
  let handedOff = false;
  return {
    register(s) {
      if (shell || lifted || failed || !s) return false;
      shell = s;
      console.log('PAGE SHELL registered ' + Math.round(performance.now()));
      try {
        // only the default art (background, title) goes; #art also holds the bar and the notices, which stay
        // unless the shell asks (hideLoader)
        $('art').classList.add('shell');
        if (s.hideLoader) { $('steps').hidden = true; $('loader').hidden = true; }
        if (s.show) s.show($('shell'));
      } catch (e) { console.log('PAGE SHELL show failed: ' + e); }
      return true;
    },
    get active() { return !!shell; },
    get handedOff() { return handedOff; },
    async handoff() {
      if (!shell || handedOff) return;
      handedOff = true;
      const t0 = performance.now();
      try {
        if (shell.handoff) await Promise.race([Promise.resolve(shell.handoff()), new Promise((r) => setTimeout(r, 3000))]);
      } catch (e) { console.log('PAGE SHELL handoff failed: ' + e); }
      console.log('PAGE SHELL handoff ' + Math.round(performance.now() - t0) + ' ms');
    },
  };
})();
window.ue = window.ue || {};
window.ue.shell = ueShell;
window.ue.gameReady = () => readySignal.signal();
window.ue.expectGameReady = () => readySignal.expect();
window.addEventListener('ue-game-ready', () => readySignal.signal());

// (The cover lifted onto an empty canvas for 0.3-0.7 s; frame 1 presents before anything drew): the
// WebGPU RHI fires ue-first-canvas-frame on the first frame it copies to the canvas, and the cover waits for it, at most 3 s past
// the ready signal, so a build without the event still lifts
let canvasFrame = false, liftWaiting = false;
window.addEventListener('ue-first-canvas-frame', () => {
  canvasFrame = true;
  console.log('LOADTIME first_canvas_frame ' + Math.round(performance.now()));
  if (liftWaiting) liftCover(true);
});
function liftCover(force) {
  if (lifted || failed) return;
  if (!canvasFrame && force !== true) {
    if (!liftWaiting) { liftWaiting = true; setTimeout(() => liftCover(true), 3000); }
    return;
  }
  if (ueShell.active && !ueShell.handedOff) { ueShell.handoff().then(() => liftCover(true)); return; }
  lifted = true;
  coverTo('lifted');
  cover.classList.remove('click');
  cover.classList.add('lifting');
  setTimeout(() => { if (!failed) cover.hidden = true; }, 600);
  if (hintKeys.length) {
    hint.hidden = false;
    hint.classList.add('fresh');   // a few pulses so the player sees the keys
  }
  showToast();
  $('canvas').focus();
}
// Old name of gameReady() (scripts written for the previous page call it)
const coverReady = gameReady;
let logPrinting = false;   // wasm-loader.js sets it at the first printed line
const readyEvent = () => {
  if (!logPrinting) gameReady();
  else setTimeout(gameReady, 65000);   // the ready line should follow; the longest a cover waited for it was 60 s (Firefox)
};
for (const name of ['ue-ready', 'ue-site-ready', 'ue-interactive']) window.addEventListener(name, readyEvent);

// Sound: an AudioContext made before a gesture starts suspended (the autoplay rules). The first click, key or touch anywhere
// resumes it; the hint says so while it waits. A return visit that the browser trusts plays at once
function audioContext() { return window.Module && Module.ueAudioContext; }
let audioHidden = null;     // the context the page suspended while the tab is hidden (below)
let audioResuming = null;   // { context } of the page's latest resume still in flight (the context still reads 'suspended')
function resumeContext(context) {
  const resuming = { context };
  audioResuming = resuming;
  context.resume().catch(() => {}).then(() => { if (audioResuming === resuming) audioResuming = null; });
}
function resumeAudio() {
  const context = audioContext();
  if (context && context.state !== 'running' && document.visibilityState !== 'hidden') resumeContext(context);
}
for (const type of ['pointerdown', 'keydown', 'touchend']) window.addEventListener(type, resumeAudio, { capture: true });
// A hidden tab is silent (WebKit browsers on iOS otherwise play on in the background and show the page as Now Playing): when the
// tab hides or the page goes, the page suspends a running context, one WebKit holds 'interrupted' (it plays again by itself when
// the interruption ends), or one the page's own resume is still starting, and on the way back resumes only the one it suspended.
// A context the game suspended or closed stays as it is; the gesture resume above waits while the tab is hidden
function mediaState(state) {
  try { if (navigator.mediaSession) navigator.mediaSession.playbackState = state; } catch (e) { /* no media session */ }
}
function hideAudio() {
  const context = audioContext();
  if (!context || !(context.state === 'running' || context.state === 'interrupted'
    || (audioResuming && audioResuming.context === context && context.state !== 'closed'))) return;
  audioResuming = null;
  audioHidden = context;
  context.suspend().catch(() => {});
  mediaState('paused');
}
function showAudio() {
  const context = audioHidden;
  if (!context || document.visibilityState === 'hidden') return;
  audioHidden = null;
  mediaState('none');
  // (not only 'suspended': a suspend still in flight reads 'running', and the resume queues behind it)
  if (context === audioContext() && context.state !== 'closed') resumeContext(context);
}
// A context the game makes while the tab is hidden (a tab hidden while the game loads; a return visit the browser trusts plays
// without a gesture) has no hide event of its own: while the tab is hidden the page looks for one once a second (hidden tabs
// run timers about that often anyway) and suspends it as above; a context the game leaves suspended stays as it is
let audioWatch = 0;
function watchHiddenAudio() {
  if (audioWatch || document.visibilityState !== 'hidden') return;
  audioWatch = setInterval(() => {
    if (document.visibilityState !== 'hidden') { unwatchHiddenAudio(); return; }
    // (also the context the page suspended, if the game plays it again while the tab is hidden)
    const context = audioContext();
    if (context && (context.state === 'running' || context.state === 'interrupted')) hideAudio();
  }, 1000);
}
function unwatchHiddenAudio() {
  if (audioWatch) clearInterval(audioWatch);
  audioWatch = 0;
}
function hidePage() { hideAudio(); watchHiddenAudio(); }
function showPage() {
  if (document.visibilityState === 'hidden') watchHiddenAudio();   // (a pageshow in a hidden tab)
  else unwatchHiddenAudio();
  showAudio();
}
document.addEventListener('visibilitychange', () => (document.visibilityState === 'hidden' ? hidePage() : showPage()));
window.addEventListener('pagehide', hidePage);
window.addEventListener('pageshow', showPage);
watchHiddenAudio();   // a page that starts in a hidden tab (opened in the background) has no hide event

// The key hint from <meta name="ue-hint" content="Esc=Menu;Tab=Controls"> (none by default). A game that installs
// Module.ueWebPage and sets wanted=false (its menu is open) shows only the first key's entry ("Back to the game" for Esc)
const hintKeys = pageMeta('ue-hint').split(';').map((s) => s.trim()).filter(Boolean)
  .map((s) => { const i = s.indexOf('='); return i > 0 ? [s.slice(0, i).trim(), s.slice(i + 1).trim()] : [s, '']; });
(() => {
  const keys = $('hint-keys');
  for (const [key, label] of hintKeys) {
    const span = document.createElement('span');
    span.className = 'key';
    const kbd = document.createElement('kbd');
    kbd.textContent = key;
    span.appendChild(kbd);
    span.appendChild(document.createTextNode(label));
    keys.appendChild(span);
  }
})();
setInterval(() => {
  // no key hints (ue-hint empty, the template default): the plate shows only the sound prompt, while the game plays
  const context = audioContext();
  const suspended = !!(context && context.state === 'suspended');
  if (!hintKeys.length) hint.hidden = !(suspended && lifted && !failed && !recovering && coverState !== 'ended');
  if (hint.hidden) return;
  const page = window.Module && Module.ueWebPage;
  const inMenu = !!(page && !page.wanted);
  const spans = $('hint-keys').children;
  for (let i = 0; i < spans.length; i++) {
    spans[i].hidden = inMenu && i > 0;
    if (i === 0 && spans[i].lastChild) spans[i].lastChild.textContent = inMenu ? 'Back to the game' : hintKeys[0][1];
  }
  $('hint-sound').hidden = !suspended;
}, 150);   // 150 ms: at 500 ms the text lagged the game's menu by 0.4-0.9 s

// Tab reaches the game: without a fullscreen keyboard lock the browser's default for Tab moves the focus off the canvas. While
// the game plays, the page cancels that default; the key still reaches the game's listeners. ?tab=browser leaves Tab alone
window.addEventListener('keydown', (event) => {
  if (query.get('tab') === 'browser') return;
  if (lifted && !failed && event.key === 'Tab' && !event.altKey && !event.ctrlKey && !event.metaKey) event.preventDefault();
}, { capture: true });

// The clipboard (UE-411653). The engine keeps its own clipboard text; the browser lets the page write the clipboard only in a
// copy or cut event or inside a user activation, and read it only in a paste event. The engine numbers Slate's clipboard keys
// (paste: Ctrl+V, Shift+Insert; copy and cut: Ctrl+C, Ctrl+X, Ctrl+Insert, Shift+Delete) and names each one to the page inside
// the key's event ('ue-clipboard-key' {seq, kind}); with the in-process clipboard on it names none (Docs/PageContract.md).
// - Paste: the page answers each paste key once, with its number: the paste event's text, or null when no paste event came in
//   the key's task (Ctrl+V in Safari on a Mac). The engine holds the key until that answer; a late one is dropped.
// - Copy, cut: the engine sends what Slate copied after the key ('ue-clipboard-copy' {seq, text}, null for nothing): the page
//   raises a copy event (execCommand) and writes it with clipboardData.setData, or, where that is refused,
//   navigator.clipboard.writeText. WebKit lets a page write only inside the key's own event, so there the copy key writes a
//   ClipboardItem whose text is a promise that key's own 'ue-clipboard-copy' settles.
// - Command+C/V on Apple devices is not mapped to Ctrl (a follow-up): Slate does not see Command on the web.
// Lines: PAGE CLIPBOARD paste <chars> seq=<n>, PAGE CLIPBOARD paste none seq=<n>, PAGE CLIPBOARD copy <via> (no text is logged).
const clipboard = (() => {
  const ua = navigator.userAgent || '';
  const webkit = /iPhone|iPad|iPod/.test(ua) || (/AppleWebKit\//.test(ua) && !/(Chrome|Chromium|Edg|OPR|Firefox)\//.test(ua));
  const editable = (t) => !!t && (t.isContentEditable === true || /^(input|textarea|select)$/i.test(t.tagName || ''));
  const answer = (seq, text) => {
    const M = window.Module;
    if (M && typeof M.ueClipboardAnswer === 'function') M.ueClipboardAnswer(seq, text);
  };
  // paste: the paste key whose paste event may still come in this task; items: WebKit's pending writes by copy key
  const state = { paste: 0, items: new Map(), armed: null, webkit };
  window.addEventListener('ue-clipboard-key', (event) => {
    const seq = event.detail && event.detail.seq;
    if (!(seq > 0)) return;
    if (event.detail.kind === 'paste') {
      state.paste = seq;
      setTimeout(() => {
        if (state.paste !== seq) return;
        state.paste = 0;
        answer(seq, null);
        console.log('PAGE CLIPBOARD paste none seq=' + seq);
      }, 0);
    } else if (event.detail.kind === 'copy' && webkit && navigator.clipboard && typeof navigator.clipboard.write === 'function'
      && typeof ClipboardItem === 'function') {
      // a refused write falls back to the copy event or writeText with the key's text, whenever that text comes
      let settle = null;
      const text = new Promise((resolve, reject) => { settle = { resolve, reject, failed: false, text: null }; });
      text.catch(() => {});
      state.items.set(seq, settle);
      const refused = () => {
        settle.failed = true;
        if (settle.text !== null) { state.items.delete(seq); writeCopy(seq, settle.text); }
      };
      try {
        navigator.clipboard.write([new ClipboardItem({ 'text/plain': text })]).then(
          () => { state.items.delete(seq); console.log('PAGE CLIPBOARD copy ClipboardItem seq=' + seq); }, refused);
      } catch (e) {
        state.items.delete(seq);
      }
    }
  });
  document.addEventListener('paste', (event) => {
    // only a paste key's own paste event: another (the browser's menu) is not the engine's
    const seq = state.paste;
    if (!seq) return;
    state.paste = 0;
    const data = event.clipboardData;
    const text = data && typeof data.getData === 'function' ? String(data.getData('text/plain') || '') : '';
    // a field of the page's own (none in this template) keeps its paste
    if (!editable(event.target)) event.preventDefault();
    answer(seq, text);
    console.log('PAGE CLIPBOARD paste ' + text.length + ' seq=' + seq);
  }, { capture: true });
  const onCopy = (event) => {
    if (state.armed === null || !event.clipboardData) return;
    event.clipboardData.setData('text/plain', state.armed);
    event.preventDefault();
    state.armed = null;
  };
  document.addEventListener('copy', onCopy, { capture: true });
  document.addEventListener('cut', onCopy, { capture: true });
  window.addEventListener('ue-clipboard-copy', (event) => {
    const seq = (event.detail && event.detail.seq) || 0;
    const value = event.detail ? event.detail.text : null;
    const text = value === null || value === undefined ? null : String(value);
    const item = state.items.get(seq);
    if (item && !item.failed) {
      if (text === null) { state.items.delete(seq); item.reject(new Error('the game copied nothing')); return; }
      item.text = text;
      item.resolve(new Blob([text], { type: 'text/plain' }));
      return;
    }
    if (item) state.items.delete(seq);
    if (text !== null) writeCopy(seq, text);
  });
  function writeCopy(seq, text) {
    state.armed = text;
    let raised = false;
    try { raised = document.execCommand('copy') === true; } catch (e) { raised = false; }
    const written = raised && state.armed === null;
    state.armed = null;
    if (written) { console.log('PAGE CLIPBOARD copy event seq=' + seq); return; }
    if (navigator.clipboard && typeof navigator.clipboard.writeText === 'function') {
      navigator.clipboard.writeText(text).then(() => console.log('PAGE CLIPBOARD copy writeText seq=' + seq),
        (e) => console.log('PAGE CLIPBOARD copy refused: ' + (e && e.name ? e.name : e)));
    } else {
      console.log('PAGE CLIPBOARD copy refused: no clipboard API');
    }
  }
  return state;
})();

// The gesture a player's first click gives, for scripted checks (Runtime.evaluate with userGesture)
window.uePage = {
  // the page answers every paste key the engine names to it (the clipboard above): the engine holds a paste key until it does
  clipboard: 1,
  gesture() {
    resumeAudio();
    $('canvas').focus();
    if (window.Module && Module.ueWebPage) Module.ueWebPage.lock();
    return true;
  },
};

$('reload').addEventListener('click', () => location.reload());
$('again').addEventListener('click', () => location.reload());
$('log').addEventListener('click', async () => {
  // A page that stopped before the game ran (an unsupported browser) has no game log (readGameLog): the file is then the card's
  // message and the page's own log (index.html pageLog), with a line that says so instead of the storage error. The page's
  // address goes without its query (it can carry ?args= and tokens)
  const { name, text: game, why, error } = await readGameLog();
  if (error) console.log('PAGE LOG_DOWNLOAD no game log: ' + error);
  // Every part of the file passes the page's line mask (redactLine), as the card's and the debug panel's lines do: its first
  // line, the card's message and the game's log line by line, the page's log entry by entry (no command line, query, key=value
  // secret or token-like run; paths and a CrashGUID are kept). The game's log file in OPFS is left as written (the unmasked log,
  // for a developer). The mount points the game's log names are learnt first, so its plugin paths are kept as paths
  learnMounts(game);
  const mask = (t) => String(t).split('\n').map(redactLine).join('\n');
  const text = [mask((document.title || name) + ', ' + new Date().toISOString() + ', ' + location.origin + location.pathname), navigator.userAgent, '',
    'The game stopped: ' + mask($('error-text').textContent), '']
    .concat(game ? ['== The game\'s log (masked; the file in this site\'s storage is unchanged)', mask(game), ''] : [why, ''])
    .concat(['== The page\'s log (seconds since the page opened)'], typeof pageLog !== 'undefined' ? pageLog.map(redactLine) : []).join('\n');
  const link = document.createElement('a');
  link.href = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
  link.download = name;
  link.click();
});
document.addEventListener('fullscreenchange', () => {
  if (!document.fullscreenElement && navigator.keyboard && navigator.keyboard.unlock) navigator.keyboard.unlock();
});
