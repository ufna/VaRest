// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
// Two seats per unlisted room. No chat, persistent state or game authority.
import http from 'node:http';
import { WebSocketServer, WebSocket } from 'ws';

const origin = process.env.DUO_ORIGIN || 'https://varest.ufna.dev';
const rooms = new Map(), byIP = new Map();
const ws = new WebSocketServer({noServer:true, maxPayload:65540, perMessageDeflate:false});
const httpd = http.createServer({maxHeaderSize:8192, headersTimeout:5000}, (req, res) => {
  res.writeHead(req.url === '/health' ? 204 : 404).end();
});

httpd.on('upgrade', (req, socket, head) => {
  const ip = req.headers['x-real-ip'] || socket.remoteAddress; // nginx overwrites X-Real-IP
  if (req.url !== '/_va/duo' || req.headers.origin !== origin || ws.clients.size >= 128 ||
      (byIP.get(ip) || 0) >= 12) {
    socket.end('HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n');
    return;
  }
  ws.handleUpgrade(req, socket, head, client => {
    byIP.set(ip, (byIP.get(ip) || 0) + 1);
    client.once('close', () => {
      const n = byIP.get(ip) - 1;
      if (n) byIP.set(ip, n);
      else byIP.delete(ip);
    });
    attach(client);
  });
});

function sync(room) {
  room.epoch = (room.epoch + 1) >>> 0;
  room.switchAt = Date.now();
  room.players.forEach((p, index) => {
    p.signaled = p.loaded = false;
    p.send(JSON.stringify({epoch:room.epoch, rtc:room.rtc, host:index === 0, paired:room.players.length === 2}));
  });
}

function attach(player) {
  let room, key, messages = 0, bytes = 0, start = Date.now();
  player.alive = true;
  player.seated = false;
  player.born = start;
  player.on('pong', () => { player.alive = true; });
  player.on('error', () => player.terminate());
  player.once('close', () => {
    if (!room) return;
    room.players = room.players.filter(p => p !== player);
    if (!room.players.length) rooms.delete(key);
    else {
      // A replacement peer needs a fresh choice and fresh WebRTC consent.
      room.rtc = false;
      sync(room);
    }
  });
  player.on('message', (data, binary) => {
    if (player.readyState !== WebSocket.OPEN) return;
    const now = Date.now();
    if (now - start >= 1000) { start = now; messages = bytes = 0; }
    bytes += data.length;
    if (++messages > 180 || bytes > 192 * 1024) return player.close(1008, 'limit');
    if (!binary) {
      if (data.length > 150) return player.close(1008);
      let cmd;
      try { cmd = JSON.parse(data); } catch { return player.close(1008); }
      if (cmd?.loaded === true && room?.ue) {
        if (cmd.epoch !== room.epoch || room.players.length !== 2 || player.loaded) return;
        player.loaded = true;
        if (room.players.every(p => p.loaded)) {
          for (const p of room.players) p.send(JSON.stringify({start:room.epoch}));
        }
        return;
      }
      if (!cmd || typeof cmd.rtc !== 'boolean') return player.close(1008);
      if (room) {
        // While alone the host can choose the route without restarting a peer.
        // Once paired, rate-limit changes that restart both games.
        if (cmd.epoch === room.epoch && cmd.rtc !== room.rtc &&
            (room.players.length === 1 || now - room.switchAt >= 500)) {
          room.rtc = cmd.rtc;
          sync(room);
        }
        return;
      }
      if (typeof cmd.join !== 'string' || !/^[a-f0-9]{32}$/.test(cmd.join) || typeof cmd.ue !== 'boolean')
        return player.close(1008);
      key = cmd.join;
      const match = rooms.get(key);
      if (match && (match.players.length >= 2 || match.ue !== cmd.ue)) {
        player.send(JSON.stringify({error:match.ue !== cmd.ue ? 'mode' : 'full'}));
        return player.close(1000);
      }
      room = match || {players:[], epoch:0, rtc:false, ue:cmd.ue};
      rooms.set(key, room);
      room.players.push(player);
      player.seated = true;
      return sync(room);
    }
    if (!room || data.length < 5) return player.close(1008);
    if (room.epoch !== data.readUInt32BE() || room.players.length !== 2) return;
    if (room.ue && !room.players.every(p => p.loaded)) return;
    if (room.rtc) {
      // One SDP description per side per attempt. Application packets never take this route.
      if (player.signaled || data.toString('ascii', 4, 7) !== 'v=0') return player.close(1008);
      player.signaled = true;
    } else if (data.length > (room.ue ? 1028 : 20)) return player.close(1008);
    const other = room.players.find(p => p !== player);
    if (other.readyState !== WebSocket.OPEN) return;
    if (other.bufferedAmount > 128 * 1024) return other.close(1013, 'slow');
    other.send(data, {binary:true});
  });
}

setInterval(() => {
  for (const p of ws.clients) {
    if ((!p.seated && Date.now() - p.born > 8000) || !p.alive || Date.now() - p.born > 3600000) p.terminate();
    else { p.alive = false; p.ping(); }
  }
}, 25000).unref();

httpd.listen(Number(process.env.DUO_PORT || 18789), '127.0.0.1', () => {
  console.log('Room service ready', httpd.address().port);
});
