# Two-player room service

[The VaRest site](../../../site/README.md#production) serves the static game on hgdev-www. The page opens `wss://ufna.dev/_va/duo` for room membership, WebSocket forwarding and WebRTC signaling. Anyone holding the random 128-bit fragment can join a free seat. The page sends it in the first WebSocket message. The service keeps rooms in memory only. It writes no invitations, payloads, player addresses or SDP to logs. A restart ends active sessions.

## Deploy

Use Node 22 or newer and install the locked production dependency with `npm ci --omit=dev --ignore-scripts`. Run `npm test` before deployment. Install `rooms.js`, both package files and the resulting `node_modules/` in `/opt/varest-duo/` as root-owned, read-only application files. The service needs no writable directory or credentials.

Install [the unit](varest-duo.service) in `/etc/systemd/system/`, reload systemd and enable the service. Check `GET http://127.0.0.1:18789/health` for 204 after startup. The Node process listens only on loopback. Keep that port private.

The ufna.dev HTTPS virtual host includes `/etc/nginx/varest-duo.d/*.conf`. Install [the location](duo.nginx.conf) there as `duo.conf`, run `nginx -t` and reload nginx. Confirm a browser handshake from `https://varest.ufna.dev` returns 101. Check that a different Origin is rejected. For another host, update both the proxy and the service origin and point the game at its WSS endpoint.

To roll back the route, move the location outside the include glob, validate nginx and reload it before stopping the service. Keep the existing analytics route intact.

## Limits

The proxy overwrites the client IP header and removes cookies and authorization. Origin checks restrict browser access. They do not authenticate players. There are two seats per room, 128 connections globally, 12 per address and a one-hour session limit checked at heartbeat time. Traffic is capped at 180 messages and 192 KiB per second per connection. The server closes slow consumers.

The first player can select a transport before a guest joins. The service stores that choice on the room so a previously copied invitation always follows the latest selection. When either player leaves, the remaining player becomes the host and the room returns to WebSocket.

Each binary message starts with a big-endian 32-bit room epoch. Joining, leaving or changing transport advances it. The game ignores stale packets. WebSocket payloads are capped at 16 bytes for Quick play and 1024 for Unreal. WebRTC permits one SDP description per side per epoch, up to 64 KiB. Unreal peers must both report engine readiness for the same epoch before exchanging game or signaling data.
