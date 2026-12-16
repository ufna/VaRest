// Copyright 2014-2026 Vladimir Alyamkin. MIT.
'use strict';
const assert = require('node:assert/strict');
globalThis.location = {href: 'https://localhost/'};
let socket;
globalThis.WebSocket = class {
  constructor() { socket = this; }
  close() { this.closed = true; }
};
require('../../Source/VaRestBrowser/Web/varest-browser.js');
const client = globalThis.VaRestWeb;
const connect = options => client.connect('ws', 'wss://localhost', options);
for (const options of [null, [], 42, {timeout: -5}, {timeout: Infinity},
  {get timeout() { throw new Error('inaccessible option'); }}]) {
  assert.equal(connect(options), 0);
}
assert.equal(socket, undefined);
const id = connect({});
assert.equal(id, 1);
socket.onopen();
for (let i = 0; i < 128; ++i) socket.onmessage({data: 'message'});
assert.equal(socket.closed, true);
assert.equal(client.poll(id).type, 'error');
assert.equal(client.poll(id), undefined);
assert.equal(client.send(id, new Uint8Array([0])), false);
const next = connect();
socket.onopen();
assert.equal(client.poll(next).type, 'open');
client.close(next);
assert.equal(client.poll(next), undefined);
