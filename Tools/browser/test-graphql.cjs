// Run against the local GraphQL.js service. This checks the page bridge used by the Wasm transports.
'use strict';
const assert = require('node:assert/strict');
const {once} = require('node:events');
const path = require('node:path');
const {chromium} = require(require.resolve('playwright-core', {paths:[path.join(__dirname, '../testserver/graphql')]}));

(async () => {
  process.env.PORT = '0';
  const {server} = await import('../testserver/graphql/server.mjs');
  let browser;
  try {
    if (!server.listening) await once(server, 'listening');
    browser = await chromium.launch({executablePath: process.env.CHROME, headless: true});
    const page = await browser.newPage();
    await page.goto('http://127.0.0.1:' + server.address().port + '/');
    await page.addScriptTag({path: path.resolve(__dirname, '../../Source/VaRestBrowser/Web/varest-browser.js')});
    const result = await page.evaluate(async () => {
      const client = globalThis.VaRestWeb;
      const decoder = new TextDecoder(), encoder = new TextEncoder();
      const url = location.origin + '/graphql';
      async function waitFor(get) {
        for (let i = 0; i < 500; ++i) {
          const value = get();
          if (value) return value;
          await new Promise(resolve => setTimeout(resolve, 10));
        }
        throw Error('Timed out waiting for a browser transport event');
      }
      async function post(data, stream = false, extra = []) {
        const headers = [['Content-Type', 'application/json'],
          ['Accept', stream ? 'text/event-stream' : 'application/graphql-response+json, application/json;q=0.9'], ...extra];
        const id = client.beginAttempt(url, 'POST', headers, encoder.encode(JSON.stringify(data)), 65536, 5000, 3000, stream);
        const entry = client.attempt(id);
        try {
          let text = '';
          await waitFor(() => {
            if (entry.part) text += decoder.decode(client.takePart(id), {stream:true});
            return entry.state;
          });
          return {status:entry.state, text:text + decoder.decode(entry.data)};
        } finally { client.cancelAttempt(id); }
      }
      const partial = await post({query:'query Pilot($id: ID!) { pilot(id: $id) { displayName inventory } }',
                                  variables:{id:'猫'}, operationName:'Pilot'});
      const mutation = {query:'mutation Award { award(points: 2) }'};
      const key = [['Idempotency-Key', crypto.randomUUID()]];
      const first = await post(mutation, false, key);
      const second = await post(mutation, false, key);
      const payload = {query:'subscription Score { score(from: 2) }'};
      const sse = await post(payload, true);
      const ws = client.connect('ws', url.replace('http:', 'ws:'), {protocols:['graphql-transport-ws']});
      const next = () => waitFor(() => client.poll(ws));
      const send = frame => { if (!client.sendText(ws, JSON.stringify(frame))) throw Error('Send refused'); };
      try {
        const open = await next();
        send({type:'connection_init',payload:{fixture:'relay'}});
        const ack = JSON.parse(decoder.decode((await next()).data));
        send({type:'subscribe',id:'1',payload});
        const events = [];
        for (let i = 0; i < 4; ++i) events.push(JSON.parse(decoder.decode((await next()).data)));
        return {partial, first, second, sse, events, ack, protocol:decoder.decode(open.data)};
      } finally { client.close(ws); }
    });
    const parsed = JSON.parse(result.partial.text);
    assert.equal(result.partial.status, 200);
    assert.equal(parsed.data.pilot.displayName, '猫');
    assert.deepEqual(parsed.errors[0].path, ['pilot', 'inventory']);
    assert.equal(result.first.status, 200);
    assert.equal(JSON.parse(result.first.text).data.award, 2);
    assert.deepEqual(result.second, result.first);
    assert.equal(result.protocol, 'graphql-transport-ws');
    assert.equal(result.ack.type, 'connection_ack');
    assert.deepEqual(result.events.map(x => x.type), ['next', 'next', 'next', 'complete']);
    assert.deepEqual(result.events.slice(0,3).map(x => x.payload.data.score), [2,3,4]);
    assert.equal(result.sse.status, 200);
    assert.deepEqual([...result.sse.text.matchAll(/"score":(\d+)/g)].map(x => Number(x[1])), [2,3,4]);
    assert.match(result.sse.text, /event: complete/);
    console.log('PASS Chromium VaRestWeb GraphQL partial query, keyed mutation, SSE and graphql-transport-ws');
  } finally {
    server.close();
    await browser?.close();
  }
})().catch(err => { console.error(err); process.exitCode = 1; });
