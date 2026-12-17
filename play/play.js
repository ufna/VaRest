// The same VaRestWeb adapter serves the standalone probe and the Wasm plugin.
'use strict';
const byId = id => document.getElementById(id);
const show = (id, value) => { byId(id).textContent = value; };
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));
const web = globalThis.VaRestWeb;
const decoder = new TextDecoder();
const engine = new URLSearchParams(location.search).get('mode') === 'unreal';

async function service() {
  if (!isSecureContext || !navigator.serviceWorker) throw Error();
  await navigator.serviceWorker.register('./sw.js?isolate=1', {updateViaCache:'none'});
  await navigator.serviceWorker.ready;
  // The worker claims its clients on activation. No reload is needed for Quick play.
  for (let i = 0; i < 100; ++i) {
    if (navigator.serviceWorker.controller) return;
    await wait(50);
  }
  throw Error();
}

// Choose render pixels once. Resizing a live UE 5.9 canvas can give one frame
// mismatched depth and color targets. Keep the 8:5 Slate layout for touch input.
function fitGame(host, frame) {
  const narrow = matchMedia('(pointer:coarse)').matches && Math.min(innerWidth, innerHeight) <= 660;
  const physical = Math.min(host.clientWidth, host.clientHeight * 8 / 5) * devicePixelRatio;
  const width = narrow ? 1024 : Math.min(2880, Math.max(1920, Math.ceil(physical / 16) * 16));
  const height = width * 5 / 8;
  frame.width = width;
  frame.height = height;
  function fit() {
    const scale = Math.min(1, host.clientWidth / width, host.clientHeight / height);
    frame.style.transform = 'translate(-50%, -50%) scale(' + scale + ')';
  }
  fit();
  new ResizeObserver(fit).observe(host);
}

async function launchUnreal() {
  byId('unreal').hidden = byId('back').hidden = false;
  document.body.classList.add('playing');
  show('edition', 'Unreal Engine 5.9');
  if (!navigator.gpu) {
    show('boot', 'Unreal Engine needs WebGPU. Choose Quick play above to run all four experiments in this browser.');
    return;
  }
  const adapter = await navigator.gpu.requestAdapter().catch(() => null);
  if (!adapter || !['bc', 'astc'].some(format => adapter.features.has('texture-compression-' + format))) {
    show('boot', 'This browser needs a WebGPU adapter with ASTC or BC textures to run Unreal Engine. Quick play works without a GPU.');
    return;
  }
  await service();
  if (!crossOriginIsolated) {
    if (sessionStorage.getItem('relay.reload')) throw Error();
    sessionStorage.setItem('relay.reload', '1');
    location.reload();
    return;
  }
  sessionStorage.removeItem('relay.reload');
  const host = byId('screen');
  const frame = document.createElement('iframe');
  frame.title = 'Relay in Unreal Engine';
  frame.allow = 'cross-origin-isolated; fullscreen; autoplay';
  frame.src = './game.html?v=6cbc90924b6f1745645a';
  frame.onload = () => {
    const cover = frame.contentDocument.getElementById('cover');
    if (!cover) {
      byId('touch').hidden = !frame.contentDocument.querySelector('canvas');
      return;
    }
    const observe = new MutationObserver(ready);
    function ready() {
      if (cover.isConnected && cover.getClientRects().length) return;
      observe.disconnect();
      byId('touch').hidden = false;
    }
    observe.observe(cover.parentElement, {childList:true});
    observe.observe(cover, {attributes:true});
    ready();
  };
  if (document.fullscreenEnabled) {
    byId('full').hidden = false;
    byId('full').onclick = () => byId('unreal').requestFullscreen();
  }
  byId('boot').hidden = true;
  fitGame(host, frame);
  host.append(frame);

  // The narrow-screen controls press the corresponding Slate buttons inside
  // WebRelayPlay.inl. Only the game owns connectivity, queue and peer state.
  let pressing = false;
  byId('touch').onclick = async event => {
    const button = event.target.closest('button');
    if (!button || pressing) return;
    const canvas = frame.contentDocument.querySelector('canvas');
    const win = frame.contentWindow;
    const rect = canvas.getBoundingClientRect();
    canvas.focus();
    const press = (type, buttons) => canvas.dispatchEvent(new win.MouseEvent(type, {
      view:win, bubbles:true, cancelable:true, buttons,
      clientX:rect.left + Number(button.dataset.x) * rect.width / 1024,
      clientY:rect.top + Number(button.dataset.y || 440) * rect.height / 640
    }));
    pressing = true;
    press('mousemove', 0);
    press('mousedown', 1);
    await wait(80);
    press('mouseup', 0);
    pressing = false;
  };
}

async function request(kind, path, options = {}) {
  const id = web.connect(kind, path, options);
  if (!id) throw Error();
  try {
    for (;;) {
      const event = web.poll(id);
      if (!event) { await wait(12); continue; }
      if (event.type === 'error' || event.type === 'closed') throw Error();
      const data = event.data.length ? JSON.parse(decoder.decode(event.data)) : null;
      return {data, status:event.status, attempts:web.snapshot(id).attempts};
    }
  } finally { web.close(id); }
}

// Negotiate both ends in this tab, then verify every byte in both directions.
async function ping() {
  const packet = Uint8Array.of(42, 0, 255, 7);
  const a = web.connect('rtc'), b = web.connect('rtc');
  try {
    if (!a || !b || !web.signal(a, 'start')) throw Error();
    const deadline = performance.now() + 12000;
    while (performance.now() < deadline) {
      for (const id of [a, b]) {
        const event = web.poll(id);
        if (!event) continue;
        const {type, data} = event;
        if (type === 'offer' || type === 'answer') {
          if (!web.signal(id === a ? b : a, type, decoder.decode(data))) throw Error();
        } else if (type === 'open') {
          if (id === a && !web.send(a, packet)) throw Error();
        } else if (type === 'message') {
          if (data.length !== packet.length || !packet.every((n, i) => n === data[i])) throw Error();
          if (id === a) return;
          if (!web.send(b, data)) throw Error();
        } else throw Error();
      }
      await wait(10);
    }
    throw Error();
  } finally { web.close(a); web.close(b); }
}

const cases = {
  save: ['Can you save offline?', 'Your player earns a point just as the connection drops. Can you get the score to the server without losing it?',
         'HTTP PUT', 'Disconnect the game. Your device stays online.', 'Disconnect'],
  retry: ['Recover a failed request', 'Load a player profile. The demo service will reject the first request with HTTP 503, meaning it’s temporarily unavailable.',
          'HTTP GET', 'See if VaRest can recover without a second tap.', 'Load profile'],
  slow: ['What does lag cost?', 'Load the same player profile twice. The second request gets an extra 800 ms of delay in this tab.',
         'HTTP GET', 'Compare both times to see how long the player waits.', 'Compare times'],
  peer: ['Talk to another player', 'Send four bytes between two WebRTC peers in this tab. The second player sends the packet back.',
         'WebRTC', 'Check that every byte makes the round trip unchanged.', 'Ping player']
};
const buttons = [...document.querySelectorAll('nav button')];
const done = new Set();
const action = byId('act');
const queue = {scope:'relay-quick'};
const endpoint = './relay-save';
let current = 'save', score = 0, offline = false, pending = '', complete = false;
let activeRun = '';
addEventListener('varest:before-update', event => {
  if (offline || pending || byId('launch').inert || byId('screen').querySelector('iframe')) event.preventDefault();
});
const profile = (run, retry, slow) => './pilot.json?retry=' + retry + '&slow=' + slow + '&run=' + run;
const token = () => Array.from(crypto.getRandomValues(new Uint8Array(16)),
  n => n.toString(16).padStart(2, '0')).join('');

function route(flow, state, client, result) {
  byId('map').dataset.flow = flow;
  show('state', state);
  show('client', client);
  show('result', result);
}
function promptPlayer(message, label) {
  show('feedback', message);
  show('label', label);
}
function busy(value) {
  action.disabled = value;
  byId('launch').inert = value;
  for (const button of buttons) button.disabled = value;
}
function select(name) {
  current = name;
  complete = false;
  const [goal, guide, protocol, message, label] = cases[name];
  for (const button of buttons) button.setAttribute('aria-pressed', button.dataset.demo === name);
  show('goal', goal);
  show('guide', guide);
  show('protocol', protocol);
  show('target', name === 'peer' ? 'Player 2' : name === 'save' ? 'Demo API' : 'Profile API');
  byId('remote').setAttribute('href', name === 'peer' ? '#person' : '#server');
  promptPlayer(message, label);
  if (name === 'save') {
    if (pending) {
      route('hold', '1 queued', 'Score ' + score, 'Score ' + (score - 1));
      promptPlayer('One point is safe on this device. Reconnect to send the queued save.', 'Reconnect');
    } else if (offline) {
      route('lost', 'Offline', 'Score ' + score, 'Score ' + score);
      promptPlayer('The game is offline. Earn a point and let VaRest store it locally.', 'Save +1');
    } else {
      route('ready', 'Online', 'Score ' + score, 'Score ' + score);
    }
  } else route('ready', 'Ready', name === 'peer' ? 'Player 1' : 'Profile', 'Waiting');
}
function success(message) {
  done.add(current);
  complete = true;
  for (const button of buttons) button.classList.toggle('done', done.has(button.dataset.demo));
  show('progress', done.size + ' / 4 complete');
  promptPlayer(message, done.size === 4 ? 'Play again' : 'Next experiment');
}

async function save() {
  if (!offline) {
    offline = true;
    select('save');
  } else if (!pending) {
    const next = score + 1;
    const key = 'point-' + next + '-' + token();
    await request('enqueue', endpoint, {...queue, key, body:JSON.stringify({score:next})});
    pending = key;
    score = next;
    select('save');
  } else {
    await service();
    route('send', 'Sending', 'Score ' + score, 'Waiting');
    const reply = await request('deliver', endpoint, {...queue, key:pending});
    if (reply.status !== 200 || reply.data.score !== score) throw Error();
    pending = '';
    offline = false;
    route('ready', 'PUT 200', 'Score ' + score, 'Score ' + reply.data.score);
    success('Score synced. The demo API confirmed the save, so VaRest removed it from the queue.');
  }
}
async function loadProfile(retry, slow) {
  activeRun = token();
  const start = performance.now();
  const reply = await request('get', profile(activeRun, retry, slow), {retries:retry, retryDelay:1100});
  if (reply.status !== 200 || !reply.data.online) throw Error();
  return {...reply, ms:Math.round(performance.now() - start)};
}
navigator.serviceWorker?.addEventListener('message', ({data}) => {
  if (activeRun && data?.relay503 === activeRun) {
    route('lost', '503', 'Attempt 1', 'Unavailable');
    promptPlayer('The service rejected the first request. VaRest will retry automatically.', 'Retrying…');
  }
});
async function experiment() {
  if (complete) {
    if (done.size === 4) {
      done.clear();
      buttons.forEach(button => button.classList.remove('done'));
      show('progress', '0 / 4 complete');
    }
    select(Object.keys(cases).find(name => !done.has(name)));
  } else if (current === 'save') {
    await save();
  } else if (current === 'peer') {
    route('send', 'Connecting', 'Player 1', 'Player 2');
    promptPlayer('Negotiating a direct data channel in this tab.', 'Connecting…');
    await ping();
    route('ready', 'Echo OK', '4 B back', '4 B sent');
    success('All four bytes matched. The players exchanged data directly without the HTTP service.');
  } else {
    await service();
    route('send', 'Loading', 'Request 1', 'Waiting');
    promptPlayer('Fetching the profile from this site.', 'Loading…');
    if (current === 'retry') {
      const reply = await loadProfile(1, 0);
      if (reply.attempts !== 2) throw Error();
      route('ready', '503 → 200', '2 attempts', reply.data.displayName);
      success('Profile loaded on the second attempt. The player only had to ask once.');
    } else {
      const first = await loadProfile(0, 0);
      route('send', '+800 ms', first.ms + ' ms', 'Waiting');
      promptPlayer('First response in ' + first.ms + ' ms. Adding 800 ms to the next load.', 'Measuring…');
      const second = await loadProfile(0, 1);
      route('ready', 'HTTP 200', 'A / ' + first.ms + ' ms', 'B / ' + second.ms + ' ms');
      success('Normal load took ' + first.ms + ' ms. With the delay it took ' + second.ms + ' ms, including network time.');
    }
  }
}

async function quickPlay() {
  byId('quick').hidden = false;
  select('save');
  buttons.forEach(button => button.onclick = () => select(button.dataset.demo));
  action.onclick = async () => {
    busy(true);
    try { await experiment(); }
    catch {
      const help = current === 'peer' ? 'This browser could not connect both WebRTC peers. Check WebRTC permissions.'
        : current === 'save' ? 'Allow site storage and service workers to save and reconnect.'
        : 'Could not load the profile. Check your connection and allow service workers.';
      promptPlayer(help, 'Try again');
      route('lost', 'Stopped', pending ? '1 queued' : 'Paused', 'No reply');
    } finally {
      activeRun = '';
      busy(false);
      dispatchEvent(new Event('varest:idle'));
    }
  };
  // Only restore the demo's own scoped queue. Never replay a save on page load.
  try {
    const {data} = await request('pending', endpoint, queue);
    const key = data.find(id => /^point-[1-9]\d{0,8}-[a-f0-9]{32}$/.test(id));
    if (key) {
      score = Number(key.split('-')[1]);
      pending = key;
      offline = true;
      if (current === 'save') select('save');
    }
  } catch { /* The other experiments still work without IndexedDB. */ }
  action.disabled = false;
}

if (engine) launchUnreal().catch(() => {
  show('boot', 'Allow first-party storage and service workers to load Unreal Engine, or use Quick play above.');
});
else quickPlay();
