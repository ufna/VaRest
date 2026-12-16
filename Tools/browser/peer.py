"""Loopback-only test harness for a compiled Tools/browser/Smoke.cpp."""
import asyncio
import base64
import datetime
import ipaddress
from pathlib import Path
import sys
import threading

from aioquic.asyncio import QuicConnectionProtocol, serve
from aioquic.h3.connection import H3_ALPN, H3Connection
from aioquic.h3.events import DatagramReceived, HeadersReceived, WebTransportStreamDataReceived
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ProtocolNegotiated
from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'testserver'))
import server
sys.path.insert(0, str(TOOLS.parent / 'Demo'))
import relay


class Echo(QuicConnectionProtocol):
    http = None
    session = None

    @staticmethod
    def allowed_origin(value):
        return value == b'http://127.0.0.1:18773'

    def quic_event_received(self, event):
        if isinstance(event, ProtocolNegotiated):
            self.http = H3Connection(self._quic, enable_webtransport=True, enable_datagrams=True)
        if not self.http:
            return
        for e in self.http.handle_event(event):
            if isinstance(e, HeadersReceived):
                h = dict(e.headers)
                allowed = (h.get(b':method') == b'CONNECT' and h.get(b':protocol') == b'webtransport'
                           and h.get(b':path') == b'/echo' and self.allowed_origin(h.get(b'origin', b'')))
                if allowed:
                    self.session = e.stream_id
                    self.http.send_headers(e.stream_id, [(b':status', b'200'),
                                                         (b'sec-webtransport-http3-draft', b'draft02')])
                else:
                    self.http.send_headers(e.stream_id, [(b':status', b'403')], end_stream=True)
            elif isinstance(e, DatagramReceived) and e.stream_id == self.session:
                self.http.send_datagram(e.stream_id, e.data)
            elif isinstance(e, WebTransportStreamDataReceived) and e.session_id == self.session:
                self._quic.send_stream_data(e.stream_id, e.data, end_stream=e.stream_ended)
        self.transmit()


def transport():
    config = QuicConfiguration(is_client=False, alpn_protocols=H3_ALPN, max_datagram_frame_size=65536)
    config.private_key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, 'localhost')])
    now = datetime.datetime.now(datetime.timezone.utc)
    config.certificate = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
                          .public_key(config.private_key.public_key()).serial_number(x509.random_serial_number())
                          .not_valid_before(now - datetime.timedelta(minutes=1))
                          .not_valid_after(now + datetime.timedelta(days=1))
                          .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address('127.0.0.1'))]), False)
                          .sign(config.private_key, hashes.SHA256()))
    pin = base64.b64encode(config.certificate.fingerprint(hashes.SHA256())).decode()
    return config, pin


async def run(build):
    config, pin = transport()
    page = rf"""<!doctype html><meta charset=utf-8><title>VaRest probe</title>
    <style>body{{background:#101323;color:#68f2cf;font:18px/1.6 monospace;padding:6vw}}
    h1{{font:700 32px sans-serif;color:white}}pre{{color:#aec0da}}</style>
    <h1>VaRest 2 / Browser transports</h1>
    <p id="result">Connecting to the local service…</p><pre id="log"></pre>
    <button onclick="location.reload()">Run again</button>
    <script>
    globalThis.testPin="{pin}";
    var Module={{
      print(line){{console.log(line);document.getElementById('log').textContent+=line+'\n';}},
      onExit(code){{
        document.title=code?'FAIL '+code:'PASS';
        document.getElementById('result').textContent=code?'Check failed / code '+code:'All transport and Relay checks passed';
      }}
    }};
    </script><script src="/probe.js"></script>"""
    routes = {
        '/': (page.encode(), 'text/html'), '/ping': (b'pong', 'text/plain'),
        '/probe.js': ((build / 'probe.js').read_bytes(), 'text/javascript'),
        '/probe.wasm': ((build / 'probe.wasm').read_bytes(), 'application/wasm'),
    }
    for path, (data, mime) in routes.items():
        server.register_route(('GET',), path.replace('.', r'\.'),
                              lambda h, m, d=data, t=mime: h.send_bytes(200, d, t, [
                                  ('Cross-Origin-Opener-Policy', 'same-origin'),
                                  ('Cross-Origin-Embedder-Policy', 'require-corp'), ('Cache-Control', 'no-store')]))
    await run_peers(config, Echo, 'http://127.0.0.1:18773/')


async def run_peers(config, protocol, ready):
    quic = await serve('127.0.0.1', 18774, configuration=config, create_protocol=protocol)
    with relay.make_service(port=18773) as http:
        threading.Thread(target=http.serve_forever, daemon=True).start()
        print(ready, flush=True)
        try:
            await asyncio.Event().wait()
        finally:
            http.shutdown()
            quic.close()


if __name__ == '__main__':
    asyncio.run(run(Path(sys.argv[1])))
