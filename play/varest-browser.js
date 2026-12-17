// Copyright 2014-2026 Vladimir Alyamkin. MIT.
// VaRestBrowser Wasm adapter and local transport probe. ES2020 page script.
(function (page) {
  'use strict';
  const sessions = new Map();
  const encode = new TextEncoder();
  const limit = 64 * 1024;
  let nextId = 1;

  async function readAll(stream, max, activity) {
    if (!stream) return new Uint8Array();
    const reader = stream.getReader();
    const chunks = [];
    let size = 0;
    try {
      for (;;) {
        const {value, done} = await reader.read();
        if (done) break;
        if (activity) activity();
        size += value.byteLength;
        if (size > max) {
          await reader.cancel();
          throw Error('Response too large');
        }
        chunks.push(value);
      }
    } finally { reader.releaseLock(); }
    const result = new Uint8Array(size);
    let offset = 0;
    for (const data of chunks) { result.set(data, offset); offset += data.length; }
    return result;
  }

  function gather(pc, signal) {
    if (pc.iceGatheringState === 'complete') return Promise.resolve();
    return new Promise((resolve, reject) => {
      const finish = () => {
        if (pc.iceGatheringState !== 'complete') return;
        pc.removeEventListener('icegatheringstatechange', finish);
        signal.removeEventListener('abort', abort);
        resolve();
      };
      const abort = () => {
        pc.removeEventListener('icegatheringstatechange', finish);
        reject(Error('Canceled'));
      };
      signal.addEventListener('abort', abort, {once:true});
      pc.addEventListener('icegatheringstatechange', finish);
      if (signal.aborted) abort();
      else finish();
    });
  }

  // Only public, credential-free GETs with an explicit server freshness budget enter this cache.
  const cache = new Map();
  const transient = new Set([408, 429, 500, 502, 503, 504]);
  const loopback = url => ['localhost', '127.0.0.1', '[::1]'].includes(url.hostname);
  const localKey = x => typeof x === 'string' && /^[a-zA-Z0-9_-]{1,96}$/.test(x);
  function number(value, fallback, max) {
    if (value === undefined) return fallback;
    if (!Number.isSafeInteger(value) || value < 0 || value > max) throw Error('Invalid request limit');
    return value;
  }
  function wait(ms, signal) {
    return new Promise((resolve, reject) => {
      const canceled = () => { clearTimeout(timer); reject(Error('Canceled')); };
      const timer = setTimeout(() => { signal.removeEventListener('abort', canceled); resolve(); }, ms);
      signal.addEventListener('abort', canceled, {once:true});
      if (signal.aborted) canceled();
    });
  }

  // The key names an immutable operation, including its original target. Only PUT JSON is persisted.
  // Never recover headers or the destination from storage. Both are supplied at delivery.
  async function queueAccess(action, key, body, signal) {
    const db = await new Promise((resolve, reject) => {
      const req = indexedDB.open('varest-offline-v1', 1);
      req.onupgradeneeded = () => req.result.createObjectStore('puts');
      let abandoned = false;
      req.onerror = req.onblocked = () => { abandoned = true; reject(Error('Queue unavailable')); };
      req.onsuccess = () => { if (abandoned || signal.aborted) { req.result.close(); reject(Error('Canceled')); } else resolve(req.result); };
    });
    try {
      return await new Promise((resolve, reject) => {
        if (signal.aborted) return reject(Error('Canceled'));
        const tx = db.transaction('puts', action === 'read' || action === 'list' ? 'readonly' : 'readwrite');
        const cancel = () => { try { tx.abort(); } catch { /* Already committed. */ } };
        signal.addEventListener('abort', cancel, {once:true});
        const store = tx.objectStore('puts');
        let value, error = 'Queue transaction failed';
        tx.oncomplete = () => { signal.removeEventListener('abort', cancel); resolve(value); };
        tx.onabort = () => { signal.removeEventListener('abort', cancel); reject(Error(error)); };
        if (action === 'list') {
          const keys = store.getAllKeys(IDBKeyRange.bound(key, key.concat([[]])), 128);
          keys.onsuccess = () => { value = keys.result.map(item => item[2]).filter(localKey); };
          return;
        }
        const get = store.get(key);
        get.onsuccess = () => {
          value = get.result;
          if (action === 'read') return;
          if (action === 'remove') {
            if (value === body) store.delete(key);
            return;
          }
          if (value === body) return;
          if (value !== undefined) { error = 'Operation key already used'; cancel(); return; }
          const count = store.count();
          count.onsuccess = () => {
            if (count.result >= 128) { error = 'Queue full'; cancel(); return; }
            store.add(body, key);
          };
        };
      });
    } finally { db.close(); }
  }

  async function request(kind, url, options, signal, push, stats) {
    if (!['http:', 'https:'].includes(url.protocol)) throw Error('Expected HTTP(S)');
    if (kind === 'get') {
      if (options.method && options.method !== 'GET') throw Error('Expected GET');
      kind = 'fetch';
    }
    const queued = kind !== 'fetch';
    const method = queued ? 'PUT' : String(options.method || 'GET').toUpperCase();
    const headers = new Headers(options.headers);
    const retries = number(options.retries, 0, 5);
    const delay = number(options.retryDelay, 250, 30000);
    const ttl = number(options.cacheMs, 0, 3600000);
    const safe = method === 'GET' || method === 'HEAD';
    if (url.protocol !== 'https:' && !loopback(url) && (!safe || queued || options.key !== undefined || Array.from(headers).length || url.search))
      throw Error('Credentials and writes require HTTPS');
    if (retries && !safe && !queued && !localKey(options.key)) throw Error('Retry needs an operation key');
    if (ttl && (method !== 'GET' || options.key !== undefined || Array.from(headers).length || url.search || url.origin !== page.location.origin))
      throw Error('Cache requires a public same-origin GET');
    let body = options.body, key;
    if (queued) {
      if (kind !== 'deliver' && Array.from(headers).length) throw Error('Headers are only allowed at delivery');
      if (!localKey(options.scope) || (kind !== 'pending' && !localKey(options.key)) || url.origin !== page.location.origin ||
          url.search || url.hash || url.href.length > 1024 || (options.method && options.method !== 'PUT'))
        throw Error('Queue needs a scope, key and same-origin PUT route');
      if (kind === 'pending') {
        const ids = await queueAccess('list', [options.scope, url.href], null, signal);
        push('pending', encode.encode(JSON.stringify(ids)));
        return;
      }
      key = [options.scope, url.href, options.key];
      if (kind !== 'enqueue') body = await queueAccess('read', key, null, signal);
      if (typeof body !== 'string' || encode.encode(body).length > limit) throw Error('Missing or oversized queued body');
      JSON.parse(body);
      if (kind === 'enqueue' || kind === 'discard') {
        await queueAccess(kind === 'enqueue' ? 'add' : 'remove', key, body, signal);
        push(kind === 'enqueue' ? 'queued' : 'discarded');
        return;
      }
      headers.set('Content-Type', 'application/json');
    }
    if (body !== undefined && (typeof body !== 'string' || encode.encode(body).length > limit || safe))
      throw Error('Invalid request body');
    if (options.key !== undefined) {
      if (!localKey(options.key)) throw Error('Invalid operation key');
      headers.set('Idempotency-Key', options.key);
    }
    if (ttl) {
      const hit = cache.get(url.href);
      if (hit && Date.now() < Math.min(hit.expires, hit.saved + ttl)) {
        stats.cached = true;
        push('response', hit.bytes.slice(), 200);
        return;
      }
      cache.delete(url.href);
    }

    for (let attempt = 0; ; ++attempt) {
      if (signal.aborted) throw Error('Canceled');
      stats.attempts++;
      let response, backoff = delay * 2 ** attempt;
      try {
        response = await fetch(url, {method, headers, body, signal, credentials:'omit', redirect:'error', cache:'no-store'});
      } catch {
        if (signal.aborted || attempt >= retries) throw Error('Request failed');
      }
      if (response && (attempt >= retries || !transient.has(response.status))) {
        const bytes = await readAll(response.body, limit);
        if (!safe && response.ok) cache.clear();
        if (queued && response.ok) await queueAccess('remove', key, body, signal);
        if (ttl && response.status === 200 && !response.headers.has('vary')) {
          const policy = response.headers.get('cache-control') || '';
          const age = Number(response.headers.get('age') || 0);
          const max = /(?:^|,)\s*max-age=(\d+)\s*(?:$|,)/i.exec(policy);
          if (max && /(?:^|,)\s*public\s*(?:$|,)/i.test(policy) && !/private|no-store|no-cache/i.test(policy)
              && age >= 0 && age < Number(max[1])) {
            const saved = Date.now();
            if (cache.size >= 32) cache.delete(cache.keys().next().value);
            cache.set(url.href, {saved, expires:saved + Math.min(ttl, (Number(max[1]) - age) * 1000), bytes:bytes.slice()});
          }
        }
        push('response', bytes, response.status);
        return;
      }
      if (response) {
        const value = response.headers.get('retry-after');
        if (value) {
          const ms = /^\d+$/.test(value) ? Number(value) * 1000 : Date.parse(value) - Date.now();
          if (!Number.isNaN(ms)) backoff = Math.max(backoff, ms);
        }
        if (response.body) await response.body.cancel();
      }
      if (backoff > 2147483647) throw Error('Retry exceeds the deadline');
      await wait(backoff, signal);
    }
  }

  // Socket.IO uses binary attachments on the wire. The Wasm event envelope reserves
  // a single-property {"$bytes":"..."} object for lossless nested byte arrays.
  function packBytes(key, value) {
    if (!(value instanceof ArrayBuffer) && !ArrayBuffer.isView(value)) return value;
    if (value.byteLength > limit) throw Error('Receive limit exceeded');
    const data = value instanceof ArrayBuffer ? new Uint8Array(value) :
      new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
    let text = '';
    for (let i = 0; i < data.length; i += 4096) text += String.fromCharCode(...data.subarray(i, i + 4096));
    return {$bytes:btoa(text)};
  }
  function unpackBytes(key, value) {
    if (!value || typeof value !== 'object' || typeof value.$bytes !== 'string' || Object.keys(value).length !== 1) return value;
    return Uint8Array.from(atob(value.$bytes), ch => ch.charCodeAt(0));
  }

  function connect(kind, target = '', options = {}) {
    if (sessions.size >= 128 || nextId > 2147483647 ||
        !['get', 'fetch', 'enqueue', 'pending', 'deliver', 'discard', 'ws', 'sio', 'rtc', 'stream', 'datagram'].includes(kind) ||
        typeof target !== 'string' || !options || typeof options !== 'object' || Array.isArray(options)) return 0;
    let delay;
    try { delay = options.timeout ?? 15000; } catch { return 0; }
    if (!Number.isSafeInteger(delay) || delay < 0 || delay > 2147483647) return 0;
    const id = nextId++;
    const abort = new AbortController();
    const queue = [];
    const stats = {kind, attempts:0, cached:false, received:0, sent:0, status:0};
    const session = {queue, stats, stop:() => {}, send:null, signal:null};
    let closed = false;
    const timeout = setTimeout(() => fail(Error('Connection timed out')), delay || 15000);
    sessions.set(id, session);
    function stop() {
      if (closed) return;
      closed = true;
      clearTimeout(timeout);
      abort.abort();
      session.send = session.signal = null;
      try { session.stop(); } catch { /* Still deliver the terminal event. */ }
    }
    function finish(type, message = '', status = 0) {
      if (closed) return;
      stop();
      if (queue.length >= Math.min(128, options.maxEvents || 128)) {
        queue.length = 0;
        type = 'error';
        message = 'Receive limit exceeded';
      }
      queue.push({type, data:encode.encode(String(message).slice(0, 4096)), status});
    }
    function fail(reason) {
      // DOM exceptions, URLs and parser errors can contain credentials or payload fragments.
      const fixed = ['Receive limit exceeded', 'Connection timed out', 'Queue full', 'Queue unavailable',
        'Credentials and writes require HTTPS', 'Retry needs an operation key', 'Operation key already used',
        'Response too large', 'Request failed', 'ICE or DTLS failed', 'Socket.IO acknowledgement failed'];
      finish('error', reason && fixed.includes(reason.message) ? reason.message : 'Transport error');
    }
    function push(type, data = new Uint8Array(), status = 0) {
      if (closed) return;
      if (queue.length >= Math.min(128, options.maxEvents || 128) || data.byteLength > limit) return fail(Error('Receive limit exceeded'));
      if (type === 'open') clearTimeout(timeout);
      stats.received += data.length;
      if (status) stats.status = status;
      queue.push({type, data, status});
    }
    session.close = stop;

    function attach(channel, max) {
      channel.binaryType = 'arraybuffer';
      channel.onopen = () => push('open', encode.encode(channel.protocol || ''));
      channel.onerror = () => fail(Error('Channel error'));
      channel.onclose = event => finish('closed', '', event?.code || 0);
      session.channel = channel;
      channel.onmessage = event => {
        if (typeof event.data === 'string') push('text', encode.encode(event.data));
        else push('message', new Uint8Array(event.data));
      };
      session.send = (data, text) => {
        if (channel.readyState !== 'open' && channel.readyState !== 1) return false;
        if (data.length > max || data.length + channel.bufferedAmount > Math.min(16777216, options.maxBuffered || 262144)) return false;
        channel.send(text ? new TextDecoder('utf-8', {fatal:true}).decode(data) : data);
        return true;
      };
    }

    async function start() {
      if (kind === 'rtc') {
        const pc = new RTCPeerConnection({iceServers: options.iceServers || [],
          iceTransportPolicy: options.iceTransportPolicy ?? 'all'});
        session.stop = () => pc.close();
        pc.onconnectionstatechange = () => {
          if (pc.connectionState === 'failed') fail(Error('ICE or DTLS failed'));
        };
        const channel = options.datagrams === true ? {ordered:false, maxRetransmits:0} : {ordered:true};
        attach(pc.createDataChannel('varest', {negotiated:true, id:0, ...channel}), 16384);
        let state = 'idle';
        session.signal = async (type, sdp) => {
          if (type === 'start' && state === 'idle') {
            state = 'gathering';
          } else if (type === 'offer' && state === 'idle') {
            state = 'answering';
            await pc.setRemoteDescription({type, sdp});
          } else if (type === 'answer' && state === 'waiting') {
            state = 'complete';
            return pc.setRemoteDescription({type, sdp});
          } else throw Error('Unexpected signaling state');
          await pc.setLocalDescription();
          await gather(pc, abort.signal);
          state = pc.localDescription.type === 'offer' ? 'waiting' : 'complete';
          push(pc.localDescription.type, encode.encode(pc.localDescription.sdp));
        };
        return;
      }
      const url = new URL(target, page.location.href);
      if (url.username || url.password || url.href.length > 8192) throw Error('Invalid URL');
      if (['get', 'fetch', 'enqueue', 'pending', 'deliver', 'discard'].includes(kind)) {
        await request(kind, url, options, abort.signal, push, stats);
        finish('closed');
      } else if (kind === 'sio') {
        if (!['ws:', 'wss:', 'http:', 'https:'].includes(url.protocol) ||
            (!loopback(url) && !['https:', 'wss:'].includes(url.protocol))) throw Error('Invalid Socket.IO URL');
        const ackMs = number(options.ackMs, 5000, 60000);
        const socket = page['VaRestSocketIO'](url.href, {forceNew:true, autoConnect:false, transports:['websocket'],
          reconnection:false, auth:options.auth, path:options.path || '/socket.io'});
        const replies = new Map();
        let replyId = 0, pending = 0;
        session.stop = () => {
          for (const reply of replies.values()) clearTimeout(reply.timer);
          replies.clear();
          socket.offAny();
          socket.removeAllListeners();
          socket.disconnect();
        };
        socket.on('connect', () => push('open'));
        socket.on('disconnect', () => finish('closed'));
        socket.on('connect_error', () => fail(Error('Socket.IO connect failed')));
        const notify = (type, name, args, replyTo) => {
          try { push(type, encode.encode(JSON.stringify({name, args, replyTo}, packBytes))); }
          catch { fail(Error('Invalid event')); }
        };
        socket.onAny((name, ...args) => {
          if (typeof args[args.length - 1] !== 'function') return notify('text', name, args);
          if (replies.size >= 32) return fail(Error('Receive limit exceeded'));
          const token = ++replyId;
          replies.set(token, {send:args.pop(), timer:setTimeout(() => replies.delete(token), ackMs)});
          notify('text', name, args, token);
        });
        session.send = bytes => {
          if (!socket.connected || !socket.io.engine.transport.writable) return false;
          const {name, args, ack, replyTo, id} = JSON.parse(new TextDecoder('utf-8', {fatal:true}).decode(bytes), unpackBytes);
          if (!Array.isArray(args) || args.length > 64) return false;
          if (replyTo !== undefined) {
            const reply = replies.get(replyTo);
            if (!reply) return false;
            clearTimeout(reply.timer);
            replies.delete(replyTo);
            reply.send(...args);
            return true;
          }
          if (typeof name !== 'string' || !name.length || name.length > 128 || (id !== undefined && !localKey(id))) return false;
          if (!ack) socket.emit(name, ...args);
          else {
            if (pending >= 32) return false;
            ++pending;
            socket.timeout(ackMs).emit(name, ...args, (error, ...reply) => {
              --pending;
              if (error) fail(Error('Socket.IO acknowledgement failed'));
              else notify('ack', name, reply, id);
            });
          }
          return true;
        };
        socket.connect();
      } else if (kind === 'ws') {
        if (!['ws:', 'wss:'].includes(url.protocol) || (url.protocol === 'ws:' && !loopback(url))) throw Error('Expected WS(S)');
        const socket = new WebSocket(url, options.protocols || []);
        session.stop = () => socket.close();
        attach(socket, limit);
      } else if (kind === 'datagram' || kind === 'stream') {
        if (!page.WebTransport) throw Error('WebTransport is unavailable');
        if (url.protocol !== 'https:') throw Error('WebTransport requires HTTPS');
        const params = {...options.transport};
        if (options.certificateHash) {
          const value = Uint8Array.from(atob(options.certificateHash), c => c.charCodeAt(0));
          params.serverCertificateHashes = [{algorithm:'sha-256', value}];
        }
        const transport = new WebTransport(url.href, params);
        session.stop = () => transport.close();
        transport.closed.then(() => finish('closed'), fail);
        await transport.ready;
        if (closed) return;
        if (kind === 'datagram') {
          const reader = transport.datagrams.readable.getReader();
          const writer = transport.datagrams.writable.getWriter();
          session.send = data => {
            if (data.length > transport.datagrams.maxDatagramSize || writer.desiredSize <= 0) return false;
            writer.write(data).catch(fail);
            return true;
          };
          push('open');
          while (!closed) {
            const {done, value} = await reader.read();
            if (done) break;
            push('message', value);
          }
          finish('closed');
        } else {
          // A reliable request is one bidirectional stream. FIN delimits its response.
          let busy = false;
          const exchange = async data => {
            const stream = await transport.createBidirectionalStream();
            const writer = stream.writable.getWriter();
            await writer.write(data);
            await writer.close();
            const reply = await readAll(stream.readable, limit);
            busy = false;
            push('message', reply);
          };
          session.send = data => {
            if (busy) return false;
            busy = true;
            exchange(data).catch(fail);
            return true;
          };
          push('open');
        }
      } else throw Error('Unknown transport');
    }
    session.fail = fail;
    start().catch(fail);
    return id;
  }

  // One attempt for the UE client. Its native stages own retries, cache, deadlines and replay.
  // Never retain heap views across an await (a pthread can grow memory).
  const attempts = new Map();
  // Keep one part outstanding. The Wasm poller copies it before acknowledging, so a stalled
  // frame cannot accumulate a second copy of the response or retain a view into the Wasm heap.
  async function streamAttempt(entry, response, activity) {
    entry.status = response.status;
    entry.sse = (response.headers.get('Content-Type') || '').split(';')[0].trim().toLowerCase() === 'text/event-stream';
    const reader = response.body?.getReader();
    if (reader) {
      try {
        for (;;) {
          const {value, done} = await reader.read();
          if (done) break;
          for (let offset = 0; offset < value.length; offset += limit) {
            entry.abort.signal.throwIfAborted();
            activity();
            entry.part = value.subarray(offset, offset + limit);
            await new Promise(resolve => { entry.resume = resolve; });
          }
        }
      } finally { reader.releaseLock(); }
    }
    return new Uint8Array();
  }

  function beginAttempt(target, verb, headers, body, cap, timeout, idle, stream = false) {
    if (attempts.size >= 128 || nextId > 2147483647) return 0;
    const url = new URL(target);
    if ((url.protocol !== 'https:' && !(url.protocol === 'http:' && loopback(url))) ||
        url.username || url.password) return 0;
    const id = nextId++;
    const abort = new AbortController();
    const entry = {state:0, abort, data:null, meta:null};
    if (stream) abort.signal.addEventListener('abort', () => {
      entry.part = null;
      entry.resume?.();
    }, {once:true});
    attempts.set(id, entry);
    let expired = false;
    const expire = () => { expired = true; abort.abort(); };
    const total = setTimeout(expire, timeout || 90000);
    let timer;
    function activity() {
      clearTimeout(timer);
      timer = setTimeout(expire, idle || 30000);
    }
    activity();
    (async () => {
      try {
        const response = await fetch(url.href, {method:verb, headers, body:body.length ? body : undefined,
          signal:abort.signal, redirect:'error', credentials:'omit', cache:'no-store', referrerPolicy:'no-referrer'});
        activity();
        const meta = encode.encode(JSON.stringify(Array.from(response.headers)));
        if (meta.length > 65536) throw Error('Response too large');
        const data = stream && response.ok
          ? await streamAttempt(entry, response, activity) : await readAll(response.body, cap, activity);
        if (abort.signal.aborted) throw Error('Canceled');
        entry.data = data;
        entry.meta = meta;
        entry.state = response.status;
      } catch (error) {
        entry.state = expired ? -2 : error.message === 'Response too large' ? -3 : -1;
        abort.abort();
      } finally {
        clearTimeout(total);
        clearTimeout(timer);
      }
    })();
    return id;
  }

  page.VaRestWeb = Object.freeze({
    beginAttempt,
    attempt(id) { return attempts.get(id); },
    takePart(id) {
      const entry = attempts.get(id);
      if (!entry?.part) return;
      const bytes = entry.part;
      entry.part = null;
      entry.resume();
      entry.resume = null;
      return bytes;
    },
    cancelAttempt(id) {
      const entry = attempts.get(id);
      attempts.delete(id);
      if (entry && !entry.state) entry.abort.abort();
    },
    connect,
    snapshot(id) {
      const session = sessions.get(id);
      return session ? {...session.stats, pendingEvents:session.queue.length} : null;
    },
    clearCache() { cache.clear(); },
    signal(id, type, sdp = '') {
      const s = sessions.get(id);
      if (!s || !s.signal || typeof sdp !== 'string' || sdp.length > limit) return false;
      s.signal(type, sdp).catch(s.fail);
      return true;
    },
    buffered(id) {
      return Math.min(2147483647, sessions.get(id)?.channel?.bufferedAmount || 0);
    },
    closeSocket(id, code, reason) {
      const session = sessions.get(id);
      if (session?.stats.kind !== 'ws' || !session.channel) return;
      const allowed = code === 1000 || (code >= 3000 && code <= 4999);
      try { session.channel.close(allowed ? code : 1000, new TextDecoder().decode(reason)); }
      catch { session.close(); }
    },
    frame(id, bytes, asText) {
      const session = sessions.get(id);
      if (session?.stats.kind !== 'ws' || !(bytes instanceof Uint8Array) || bytes.length > limit) return false;
      if (!bytes.length) return session.channel?.readyState === 1 && session.send(bytes, asText);
      return this.send(id, bytes, asText);
    },
    sendText(id, text) {
      const session = sessions.get(id);
      if (!session || !['sio', 'ws', 'rtc'].includes(session.stats.kind) || typeof text !== 'string' || text.length > limit) return false;
      return this.send(id, encode.encode(text), true);
    },
    send(id, bytes, asText = false) {
      const s = sessions.get(id);
      if (!s || !s.send || !(bytes instanceof Uint8Array) || !bytes.length || bytes.length > limit) return false;
      try { if (!s.send(bytes.slice(), asText)) return false; s.stats.sent += bytes.length; return true; } catch (e) { s.fail(e); return false; }
    },
    poll(id) {
      const s = sessions.get(id);
      const event = s && s.queue.shift();
      if (event && (event.type === 'closed' || event.type === 'error')) sessions.delete(id);
      return event;
    },
    close(id) {
      const s = sessions.get(id);
      if (s) { sessions.delete(id); s.close(); }
    }
  });
})(globalThis);
