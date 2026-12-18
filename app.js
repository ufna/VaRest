'use strict';
const menu = document.querySelector('.menu');
const nav = document.getElementById('links');
function toggleMenu(open) {
  nav.classList.toggle('open', open);
  menu.setAttribute('aria-expanded', String(open));
}
menu.onclick = () => toggleMenu(!nav.classList.contains('open'));
document.addEventListener('click', event => {
  if (!menu.contains(event.target)) toggleMenu(false);
});
document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && nav.classList.contains('open')) {
    toggleMenu(false);
    menu.focus();
  }
});
const anchors = [...nav.querySelectorAll('a')].map(a => [a,document.querySelector(a.hash)]);
function highlightSection() {
  const pos = window.innerHeight * .42;
  for (const [link, section] of anchors) {
    const rect = section.getBoundingClientRect();
    const active = rect.top <= pos && rect.bottom > pos;
    if (active && !link.hasAttribute('aria-current')) link.setAttribute('aria-current','location');
    if (!active && link.hasAttribute('aria-current')) link.removeAttribute('aria-current');
  }
}
window.addEventListener('scroll', highlightSection, {passive:true});
window.addEventListener('resize', highlightSection);
highlightSection();

const reduced = matchMedia('(prefers-reduced-motion: reduce)');
const graph = document.querySelector('.scene > svg');
// The recorder illustrates framing and loss locally. Only the native demo opens sockets.
const recorder = document.querySelector('.packets');
const loss = recorder.querySelector('#packet-loss');
const transports = recorder.querySelectorAll('[data-packet]');
const samples = recorder.querySelectorAll('.packet-path b');
function showPackets(protocol, drop) {
  const tcp = protocol === 'tcp';
  recorder.dataset.transport = protocol;
  transports.forEach(button => button.setAttribute('aria-pressed', String(button.dataset.packet === protocol)));
  loss.setAttribute('aria-pressed', String(drop));
  loss.textContent = drop ? 'Reset loss' : 'Drop sample 02';
  samples[1].className = drop ? (tcp ? 'resent' : 'missing') : '';
  samples[1].querySelector('small').textContent = drop ? (tcp ? 'Resent' : 'Lost') : '76 m/s';
  recorder.querySelector('.packet-result').textContent = tcp
    ? drop ? 'TCP recovers the missing bytes. The recorder waits for 02 before it can read 03. All three samples arrive in order.'
           : 'TCP delivers all three samples in order. A length prefix tells the recorder where each sample ends.'
    : drop ? 'UDP delivers 01 and 03. The recorder can use 03 immediately. The gap stays unless the game requests another copy.'
           : 'Each UDP datagram holds one sample. All three reach the recorder in this run. UDP can lose or reorder them.';
  recorder.querySelector('#packet-trace span').textContent = tcp ? 'TCP in Inspector' : 'UDP in Inspector';
  recorder.querySelector('.packet-stat strong').textContent = tcp
    ? '32 TCP clients / 96 reconnects' : '4 UDP senders / 230,550 echoes';
  if (!reduced.matches && samples[0].animate) {
    samples.forEach((sample, index) => {
      sample.getAnimations().forEach(animation => animation.cancel());
      const delay = drop && tcp && index > 0 ? 570 : 0;
      sample.animate([{opacity:.15, transform:'translateX(-10px)'}, {opacity:1, transform:'none'}],
        {duration:280, delay:index * 160 + delay, fill:'backwards'});
    });
  }
}
transports.forEach(button => {
  button.onclick = () => showPackets(button.dataset.packet, loss.getAttribute('aria-pressed') === 'true');
});
loss.onclick = () => showPackets(recorder.dataset.transport || 'tcp', loss.getAttribute('aria-pressed') !== 'true');

// Replay the outcomes from Relay lessons 13–16 locally, without a backend.
const trace = document.querySelector('#graphql .trace');
const replay = trace.querySelector('#replay');
replay.onclick = () => {
  trace.getAnimations({subtree:true}).forEach(animation => animation.cancel());
  trace.querySelectorAll('.operation').forEach((row, i) => {
    const delay = i * 1200;
    row.animate([{backgroundColor:'#75edff20'}, {backgroundColor:'transparent'}], {delay, duration:1100});
    row.querySelector('div').animate([{opacity:0}, {opacity:1}], {delay, duration:280, fill:'backwards'});
    row.querySelectorAll('b').forEach((value, j) => {
      value.animate([{opacity:0}, {opacity:1}], {delay:delay + 250 + j * 420, duration:220, fill:'backwards'});
    });
  });
};
function syncMotion() {
  replay.hidden = reduced.matches || !trace.animate || !trace.getAnimations;
  if (reduced.matches) trace.getAnimations?.({subtree:true}).forEach(animation => animation.cancel());
  if (document.hidden || reduced.matches) graph.pauseAnimations();
  else graph.unpauseAnimations();
}
reduced.addEventListener('change', syncMotion);
document.addEventListener('visibilitychange', syncMotion);
syncMotion();

// Local illustration of a PsData patch. The linked Relay lab runs the adapter in Unreal.
const hudLevel = document.getElementById('hud-level');
const modelState = document.getElementById('model-state');
const modelDiff = document.getElementById('model-diff');
const modelEvent = document.getElementById('model-event');
const applyLevel = document.getElementById('model-apply');
const levelEvent = modelEvent.textContent;
let level = Number(hudLevel.textContent);
function sendLevel(value) {
  const valid = Number.isInteger(value);
  modelState.classList.toggle('rejected', !valid);
  modelState.textContent = valid ? 'Applied' : 'Rejected';
  if (!valid) {
    modelDiff.textContent = '“' + value + '”';
    modelEvent.textContent = 'Use a whole number. Still level ' + level + '.';
    return;
  }
  modelDiff.textContent = level + ' → ' + value;
  modelEvent.textContent = levelEvent;
  level = value;
  hudLevel.textContent = level;
  applyLevel.textContent = 'Send level ' + (level + 1);
  if (!reduced.matches) {
    hudLevel.animate?.([{transform:'scale(1.25)', color:'#fff'}, {transform:'scale(1)'}], {duration:320, easing:'ease-out'});
  }
}
applyLevel.onclick = () => sendLevel(level + 1);
document.getElementById('model-reject').onclick = () => sendLevel('high');
document.querySelector('.model-controls').hidden = false;

// The two readings in each pair are Unreal and VaRest, in that order.
const benchmark = document.querySelector('.bench');
function showBenchmark() {
  const size = benchmark.querySelector('input:checked').dataset;
  document.getElementById('bench-count').textContent = Number(size.items).toLocaleString('en-US') + ' items';
  function draw(id, pair, unit, summary) {
    const values = pair.split(' ');
    const metric = document.getElementById(id);
    metric.querySelector('strong').textContent = summary(...values.map(Number));
    metric.querySelectorAll('div').forEach((row, index) => {
      row.querySelector('b').textContent = values[index] + ' ' + unit;
      row.querySelector('i').style.setProperty('--share', values[index] / values[0]);
    });
  }
  draw('bench-time', size.ms, 'ms', (ue, vr) => (ue / vr).toFixed(2) + '× faster');
  draw('bench-memory', size.mib, 'MiB', (ue, vr) => (ue - vr).toFixed(1) + ' MiB less');
}
benchmark.addEventListener('change', showBenchmark);
showBenchmark();
benchmark.hidden = false;

const promptText = document.getElementById('prompt');
const copy = document.getElementById('copy');
const copyText = copy.querySelector('span');
const result = document.getElementById('result');
const views = {
  retry: {
    file:'retry.jpg?v=23a372091ee7b233e1f3', alt:'Retry policy verified in Unreal Editor',
    prompt:promptText.textContent, result:result.textContent
  },
  queue: {
    file:'queue.jpg?v=139ecd34526786f064e7', alt:'Offline presence update saved to the local outbox in Unreal',
    prompt:'When a player loses their connection, use VaRest to save their presence update on disk. Show it as pending until the server confirms delivery.',
    result:'Relay shows one pending write in the outbox. Reconnecting replays the update and waits for confirmation.'
  },
  reconnect: {
    file:'reconnect.jpg?v=f2cc03514a9b57b576e2', alt:'Relay confirms text and binary echoes after a WebSocket reconnect',
    prompt:'Use VaRest to reconnect the lobby WebSocket if the server restarts. Verify that both text and binary messages still arrive.',
    result:'The first connection drops. Relay reconnects, exchanges a text message and verifies three binary bytes.'
  },
  peer: {
    file:'peer.jpg?v=9214d700af162e46a6d8', alt:'Relay verifies that a WebRTC data channel echoed four binary bytes',
    prompt:'Connect two local players with a VaRest WebRTC data channel. Send a four-byte ping and confirm that the other player echoes it unchanged.',
    result:'Relay exchanges the offer and answer locally. Four bytes travel over the peer connection and back before the game closes both peers.'
  },
  timing:{file:'inspector.png?v=74e148eef129dd0eb94f',alt:'Unreal Editor with VaRest Network Inspector showing the timing of two HTTP attempts'},
  ack:{file:'socketio.png?v=b62aac4a07f396666dd9',alt:'A Socket.IO join request and its linked acknowledgement with measured latency inside Unreal Editor'},
  channel:{file:'channel.png?v=bfcec5e898a0ef8aaed2',alt:'WebRTC peers in Unreal Editor with the selected ICE path, round-trip time and binary message counts'},
  frames:{file:'frames.png?v=c9835321e262ceeabab1',alt:'WebSocket connection attempts and inbound and outbound frames inside Unreal Editor'},
  http:{file:'settings/http.png?v=cc77aa0067768cd8bb33',alt:'VaRest HTTP request limits and storage paths in Project Settings'},
  socketio:{file:'settings/socketio.png?v=b6f6c1876bd884c7303f',alt:'VaRest Socket.IO connection and acknowledgement settings'},
  websocket:{file:'settings/websocket.png?v=6aaa6e7884b09fcb5e26',alt:'VaRest WebSocket connection, sending and heartbeat settings'},
  webrtc:{file:'settings/webrtc.png?v=d200a4f755e073c3229b',alt:'VaRest WebRTC STUN servers, message size and queue limits in Unreal Project Settings'},
  capture:{file:'settings/inspector.png?v=e3b8a92850e3625deef7',alt:'VaRest Inspector capture and storage limits in Project Settings'}
};
document.querySelectorAll('[data-gallery]').forEach(group => {
  const buttons = group.querySelectorAll('[data-view]');
  const img = group.querySelector('.capture img');
  buttons.forEach(button => button.onclick = () => {
    const view = views[button.dataset.view];
    buttons.forEach(b => b.setAttribute('aria-pressed',String(b === button)));
    img.src = view.file;
    img.alt = view.alt;
    if (view.prompt) {
      promptText.textContent = view.prompt;
      result.textContent = view.result;
      copyText.textContent = 'Copy prompt';
    }
  });
});

let restore;
copy.onclick = async () => {
  clearTimeout(restore);
  const text = promptText.textContent;
  try {
    await navigator.clipboard.writeText(text);
    if (promptText.textContent === text) copyText.textContent = 'Copied';
  } catch {
    getSelection().selectAllChildren(promptText);
    copyText.textContent = 'Selected';
  }
  restore = setTimeout(() => { copyText.textContent = 'Copy prompt'; }, 1800);
};

const viewer = document.getElementById('viewer');
function previewCapture(source) {
  const full = viewer.querySelector('img');
  full.src = source.src;
  full.alt = source.alt;
  viewer.showModal();
}
document.querySelectorAll('[data-image]').forEach(button => {
  button.onclick = () => previewCapture(button.querySelector('img'));
});
document.getElementById('packet-trace').onclick = () => previewCapture(
  recorder.dataset.transport === 'udp'
    ? {src:'udp.jpg?v=e5969333daa6ae161b78', alt:'Relay lesson 19 in Unreal. Inspector shows one six-byte UDP announcement received on a local socket.'}
    : {src:'tcp.jpg?v=8244a9780cbded476777', alt:'Relay lesson 20 in Unreal. Inspector lists 30 incoming TCP messages of three bytes each using Length32 framing.'}
);
viewer.querySelector('button').onclick = () => viewer.close();
viewer.addEventListener('click', event => {
  if (event.target === viewer) viewer.close();
});

// Keep all analytics off in previews, offline copies and opted-out browsers.
if (location.origin === 'https://varest.ufna.dev' &&
    navigator.doNotTrack !== '1' && !navigator.globalPrivacyControl) {
  // The first-party counter sends only the event name.
  function count(eventName) {
    fetch('https://ufna.dev/_va/varest/' + eventName, {
      method: 'GET', cache: 'no-store', credentials: 'omit', keepalive: true,
      referrerPolicy: 'origin', redirect: 'error'
    }).catch(() => {});
  }
  function track(name, fields = {}) {
    window.gtag('event', name, fields);
    window.ym(metricaId, 'reachGoal', name, fields);
  }
  count('view');
  document.addEventListener('click', event => {
    const target = event.target.closest('button, a');
    if (!target) return;
    if (target.closest('#inspector, #packet-trace')) count('inspector');
    else if (target.closest('#relay, #duo')) count('relay');
    else if (target.hasAttribute('data-release-link')) count('releases');
    else if (target.href === 'https://github.com/ufna/VaRest') count('github');

    // Keep the historical Relay aggregate above. Only an explicit play link
    // expresses launch intent, and gameplay itself stays free of analytics.
    if (target.closest('#inspector, #packet-trace')) track('inspector_open');
    else if (target.href === 'https://varest.ufna.dev/play/duo/?engine=ue') {
      track('demo_click', { demo: 'signal_chase', runtime: 'unreal' });
    } else if (target.href === 'https://varest.ufna.dev/play/duo/') {
      track('demo_click', { demo: 'signal_chase', runtime: 'browser' });
    } else if (target.href === 'https://varest.ufna.dev/play/') {
      track('demo_click', { demo: 'web_relay', runtime: 'browser' });
    } else if (target.hasAttribute('data-release-link')) {
      track('download_click', { item: target.closest('#relay') ? 'relay' : target.closest('#psdata') ? 'psdata' : 'plugin' });
    } else if (target.href === 'https://github.com/ufna/VaRest') track('github_click');
    else if (target.getAttribute('href') === '#install') track('setup_click');
  });

  const loadTag = src => {
    const script = document.createElement('script');
    script.async = true;
    script.src = src;
    document.head.append(script);
  };

  const measurementId = 'G-KF5HGJ9EPH';
  window.dataLayer = window.dataLayer || [];
  window.gtag = function () { window.dataLayer.push(arguments); };
  window.gtag('js', new Date());
  window.gtag('config', measurementId, { allow_google_signals: false, allow_ad_personalization_signals: false });
  loadTag('https://www.googletagmanager.com/gtag/js?id=' + measurementId);

  const metricaId = 115151026;
  window.ym = window.ym || function () { (window.ym.a ||= []).push(arguments); };
  window.ym.l = Date.now();
  window.ym(metricaId, 'init', {
    webvisor: false, clickmap: false, trackLinks: true, accurateTrackBounce: true
  });
  loadTag('https://mc.yandex.ru/metrika/tag.js?id=' + metricaId);
}
