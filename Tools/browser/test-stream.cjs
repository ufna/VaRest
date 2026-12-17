// Copyright 2014-2026 Vladimir Alyamkin. MIT.
'use strict';
const assert = require('node:assert/strict');
const {setTimeout: delay} = require('node:timers/promises');
globalThis.location = {href: 'https://localhost/'};
require('../../Source/VaRestBrowser/Web/varest-browser.js');
const client = globalThis.VaRestWeb;

async function waitFor(check) {
  for (let i = 0; i < 1000; i++) {
    if (check()) return;
    await delay(1);
  }
  assert.fail('Timed out waiting for the browser adapter');
}

async function run() {
  let source;
  const start = (status = 200, idle = 2000) => {
    globalThis.fetch = async (_, {signal}) => new Response(new ReadableStream({
      start(controller) {
        source = controller;
        signal.addEventListener('abort', () => controller.error(Error('canceled')));
      }
    }), {status, headers: {'Content-Type': 'text/event-stream; charset=utf-8'}});
    return client.beginAttempt('https://localhost/orders', 'POST', [], new Uint8Array(), 1024, 5000, idle, true);
  };
  const id = start();
  const entry = client.attempt(id);
  const bytes = new Uint8Array(65539).fill(42);
  source.enqueue(bytes);
  await waitFor(() => entry.part);
  assert.equal(entry.state, 0);
  assert.equal(entry.sse, true);
  assert.equal(entry.status, 200);
  assert.deepEqual(client.takePart(id), bytes.subarray(0, 65536));
  await waitFor(() => entry.part);
  source.close();
  await delay(10);
  assert.equal(entry.state, 0, 'wait for the consumer even after EOF');
  assert.deepEqual(client.takePart(id), bytes.subarray(65536));
  await waitFor(() => entry.state);
  assert.equal(entry.state, 200);
  assert.equal(entry.data.length, 0);
  client.cancelAttempt(id);

  for (const timeout of [false, true]) {
    const next = start(200, timeout ? 50 : 2000);
    const attempt = client.attempt(next);
    source.enqueue(new Uint8Array([0]));
    await waitFor(() => attempt.part);
    if (!timeout) client.cancelAttempt(next);
    await waitFor(() => attempt.state);
    assert.equal(attempt.state, timeout ? -2 : -1);
    assert.equal(attempt.part, null);
    client.cancelAttempt(next);
    assert.equal(client.attempt(next), undefined);
  }

  const bad = start(401);
  const error = client.attempt(bad);
  source.enqueue(new Uint8Array([1, 2]));
  source.close();
  await waitFor(() => error.state);
  assert.equal(error.state, 401);
  assert.equal(client.takePart(bad), undefined);
  assert.deepEqual(error.data, new Uint8Array([1, 2]));
  client.cancelAttempt(bad);
}

run().catch(error => { console.error(error); process.exitCode = 1; });
