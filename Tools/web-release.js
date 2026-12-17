// Inlined before the entry scripts and styles so even a missing entry can recover.
(() => {
  if (!/^https?:$/.test(location.protocol)) return;
  const release = document.currentScript.dataset.release;
  const key = 'varest.refresh.' + new URL('.', location.href).pathname;
  let pending = '', checking = false, navigating = false, last = -Infinity;
  const clean = new URL(location.href);
  if (clean.searchParams.has('_vr')) {
    clean.searchParams.delete('_vr');
    history.replaceState(history.state, '', clean);
  }

  function refresh() {
    if (!pending || navigating || document.hidden || !navigator.onLine) return;
    if (!dispatchEvent(new Event('varest:before-update', {cancelable: true}))) return;
    // Bound reloads even if the CDN alternates two inconsistent releases.
    try {
      const [previous, at] = (sessionStorage.getItem(key) || '').split(':');
      if (previous === pending || Date.now() - Number(at) < 30000) {
        pending = '';
        return;
      }
      sessionStorage.setItem(key, pending + ':' + Date.now());
    } catch { pending = ''; return; }
    const url = new URL(location.href);
    url.searchParams.set('_vr', pending + '-' + Date.now());
    navigating = true;
    location.replace(url);
  }

  async function check() {
    if (document.hidden || !navigator.onLine || navigating || checking) return;
    if (pending) return refresh();
    if (performance.now() - last < 30000) return;
    last = performance.now();
    checking = true;
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 5000);
    try {
      const response = await fetch('./version.json?t=' + Date.now(), {
        cache: 'no-store', credentials: 'omit', referrerPolicy: 'no-referrer', signal: controller.signal
      });
      if (!response.ok) return;
      const {release: latest} = await response.json();
      if (typeof latest === 'string' && /^[a-f0-9]{20}$/.test(latest) && latest !== release) {
        pending = latest;
        refresh();
      }
    } catch { /* Offline, a timeout or a broken manifest must leave this page intact. */ }
    finally { clearTimeout(timer); checking = false; }
  }

  addEventListener('error', event => {
    const entry = event.target;
    if (!entry?.matches?.('script[src],link[rel="stylesheet"]')) return;
    const url = new URL(entry.src || entry.href);
    if (url.origin !== location.origin || !url.searchParams.has('v')) return;
    pending = 'retry-' + release;
    refresh();
  }, true);
  addEventListener('varest:idle', refresh);
  for (const event of ['DOMContentLoaded', 'pageshow', 'focus', 'online']) addEventListener(event, check);
  document.addEventListener('visibilitychange', check);
  setInterval(check, 300000);
})();
