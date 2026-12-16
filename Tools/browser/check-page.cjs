// Optional Playwright regression against the loopback probe. Run in a disposable browser context.
'use strict';
const assert = require('node:assert/strict');
const {chromium} = require('playwright');

async function checkOfficialSocketIO(page) {
  const {Server} = require('socket.io');
  const http = require('node:http').createServer();
  const io = new Server(http, {transports:['websocket'], serveClient:false});
  const bytes = Buffer.from([0, 1, 255, 0]);
  let sent = false, received = false;
  io.on('connection', socket => {
    socket.on('nested', (arg, ack) => {
      sent = Buffer.isBuffer(arg.data) && arg.data.equals(bytes);
      ack({data:bytes});
      socket.emit('reverse', bytes, data => {
        received = Buffer.isBuffer(data) && data.equals(bytes);
        socket.emit('complete', received);
      });
    });
  });
  await new Promise(resolve => http.listen(0, '127.0.0.1', resolve));
  try {
    const ok = await page.evaluate(async port => {
      const client = globalThis.VaRestWeb;
      const id = client.connect('sio', 'http://127.0.0.1:' + port);
      const payload = {$bytes:'AAH/AA=='};
      let ack = false;
      try {
        for (let i = 0; i < 500; ++i) {
          const event = client.poll(id);
          if (!event) { await new Promise(resolve => setTimeout(resolve, 10)); continue; }
          if (event.type === 'open') {
            if (!client.sendText(id, JSON.stringify({name:'nested', args:[{data:payload}], id:'test', ack:true}))) return false;
            continue;
          }
          if (event.type === 'error' || event.type === 'closed') return false;
          const body = JSON.parse(new TextDecoder().decode(event.data));
          if (event.type === 'ack') ack = body.replyTo === 'test' && body.args[0].data.$bytes === payload.$bytes;
          if (body.name === 'reverse') {
            const reply = JSON.stringify({replyTo:body.replyTo, args:body.args});
            if (!client.sendText(id, reply) || client.sendText(id, reply)) return false;
          }
          if (body.name === 'complete') return ack && body.args[0];
        }
        return false;
      } finally { client.close(id); }
    }, http.address().port);
    assert(ok && sent && received);
    console.log('PASS official Socket.IO nested binary and two-way acknowledgements');
  } finally { await new Promise(resolve => io.close(resolve)); }
}

(async () => {
  const browser = await chromium.launch({args:['--enable-quic']});
  try {
    const page = await browser.newPage();
    const errors = [];
    page.on('pageerror', e => errors.push(e.name));
    const load = async () => {
      await page.goto('http://127.0.0.1:18773/');
      await page.waitForFunction(() => /^(PASS|FAIL)/.test(document.title), null, {timeout:55000});
      assert.equal(await page.title(), 'PASS');
    };
    const call = (kind, url, options) => page.evaluate(async ([mode, target, settings]) => {
      const client = globalThis.VaRestWeb;
      const id = client.connect(mode, target, settings);
      if (!id) throw Error('Unexpected admission failure');
      try {
        for (let i = 0; i < 500; ++i) {
          const e = client.poll(id);
          if (e) return {type:e.type, status:e.status, data:new TextDecoder().decode(e.data)};
          await new Promise(resolve => setTimeout(resolve, 10));
        }
        throw Error('Missing terminal event');
      } finally { client.close(id); }
    }, [kind, url, options]);
    await load();
    const record = {scope:'web', key:'reload', body:'{"open":true}'};
    assert.equal((await call('enqueue', '/presence', record)).type, 'queued');
    assert.equal((await call('enqueue', '/presence', {...record, body:'{}'})).type, 'error');
    assert.equal((await call('enqueue', '/presence', {...record, headers:{Authorization:'secret'}})).type, 'error');
    assert.equal((await call('enqueue', '/presence?auth=secret', record)).type, 'error');
    await load();
    const read = {scope:'web', key:'reload'};
    assert.deepEqual(JSON.parse((await call('pending', '/presence', read)).data), ['reload']);
    assert.equal((await call('deliver', '/presence', {...read, scope:'other'})).type, 'error');
    assert.equal((await call('deliver', '/presence', read)).status, 200);
    assert.deepEqual(JSON.parse((await call('pending', '/presence', read)).data), []);
    assert.equal((await call('enqueue', '/presence', {...record, body:'{}'})).type, 'queued');
    assert.equal((await call('deliver', '/presence', read)).status, 422);
    assert.deepEqual(JSON.parse((await call('pending', '/presence', read)).data), ['reload']);
    assert.equal((await call('discard', '/presence', read)).type, 'discarded');
    for (const [url, options] of [['/large?bytes=65537', {}], ['/redirect', {}],
      ['/config', {headers:{Authorization:'secret'}, cacheMs:1}], ['http://example.invalid', {headers:{Authorization:'secret'}}],
      ['/presence', {method:'PUT', retries:2, body:'{}'}]]) {
      const event = await call('fetch', url, options);
      assert.equal(event.type, 'error');
      assert(!event.data.includes('secret'));
    }
    assert.equal((await call('get', '/presence', {method:'PUT', body:'{}'})).type, 'error');
    if (process.argv.includes('--socketio')) await checkOfficialSocketIO(page);
    assert.deepEqual(errors, []);
    console.log('PASS worker transports, reload, queue ownership, failed delivery, size, redirects and credential policy');
  } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
