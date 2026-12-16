"""Relay-only ICE and repeated binary echo using the actual VaRest page adapter.

Run against a disposable coturn listener bound to loopback. Keep the password
in VAREST_TURN_PASSWORD, never in the CLI arguments, SDP logs or traces.
"""
import argparse
import os
from pathlib import Path
import time
from playwright.sync_api import sync_playwright

ADAPTER = Path(__file__).resolve().parents[2] / 'Source/VaRestBrowser/Web/varest-browser.js'


def connect(page, port):
    page.route('http://127.0.0.1/', lambda route: route.fulfill(content_type='text/html', body='<title>VaRest</title>'))
    page.goto('http://127.0.0.1/')
    page.add_script_tag(path=str(ADAPTER))
    return page.evaluate("""options => VaRestWeb.connect('rtc', '', options)""",
                         {'iceTransportPolicy': 'relay', 'iceServers': [{
                             'urls': f'turn:127.0.0.1:{port}?transport=udp',
                             'username': 'varest', 'credential': os.environ['VAREST_TURN_PASSWORD']}]})


def run(browser, port, packets):
    # Independent contexts. SDP crosses the same application boundary as signaling.
    pages = [browser.new_page(), browser.new_page()]
    try:
        ids = [connect(p, port) for p in pages]
        assert all(ids) and pages[0].evaluate('id => VaRestWeb.signal(id,"start")', ids[0])
        sent = received = 0
        ready = set()
        deadline = time.monotonic() + 30 + packets / 30
        while time.monotonic() < deadline:
            for i, p in enumerate(pages):
                event = p.evaluate("""id => {
                    const e = VaRestWeb.poll(id);
                    if (!e) return null;
                    if (e.type === 'message') return [e.type, new DataView(e.data.buffer, e.data.byteOffset).getUint32(0)];
                    return [e.type, new TextDecoder().decode(e.data)];
                }""", ids[i])
                if not event:
                    continue
                kind, data = event
                if kind in ('offer', 'answer'):
                    candidates = [s for s in data.splitlines() if s.startswith('a=candidate:')]
                    if not candidates or not all(' typ relay ' in s for s in candidates):
                        raise RuntimeError('Expected only TURN candidates')
                    ok = pages[1-i].evaluate('([id,k,s]) => VaRestWeb.signal(id,k,s)', [ids[1-i], kind, data])
                    assert ok
                elif kind == 'open':
                    ready.add(i)
                elif kind == 'message':
                    if i:
                        assert p.evaluate('([id,n]) => VaRestWeb.send(id,Uint8Array.of(n>>>24,n>>>16,n>>>8,n))', [ids[i], data])
                    else:
                        assert received == data, 'Packet missing, duplicated or out of order'
                        received += 1
                        if received == packets:
                            return
                else:
                    raise RuntimeError('Channel terminated during test: ' + kind)
            if len(ready) == 2 and sent < packets and sent-received < 8:
                ok = pages[0].evaluate("""([id,n]) => {
                    const data = new Uint8Array(1024);
                    new DataView(data.buffer).setUint32(0,n);
                    return VaRestWeb.send(id,data);
                }""", [ids[0], sent])
                assert ok
                sent += 1
            if len(ready) < 2:
                time.sleep(.025)
        raise TimeoutError('No relay echo')
    finally:
        for page in pages:
            page.context.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', type=int, default=18776)
    parser.add_argument('--cycles', type=int, default=3)
    parser.add_argument('--packets', type=int, default=256)
    args = parser.parse_args()
    if args.cycles <= 0 or args.packets <= 0 or not 1 <= args.port <= 65535:
        parser.error('Invalid run size or port')
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=os.environ.get('PROBE_CHROME'))
        for iteration in range(args.cycles):
            run(browser, args.port, args.packets)
            print('TURN PASS', iteration+1, args.packets, flush=True)
        browser.close()
