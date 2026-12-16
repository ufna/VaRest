# Browser transport check

Use Emscripten 6.0.10 from the UE 5.9 Wasm SDK and a Chromium build with WebTransport. Install the local peer with `python3 -m pip install -r Tools/browser/requirements.txt` in a virtual environment. From the repository root in an activated emsdk shell, run the following in a subshell.

```sh
(
  set -eu
  build=$(mktemp -d)
  trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$build"' EXIT
  em++ -O1 -m64 -pthread -sPTHREAD_POOL_SIZE=1 -sPROXY_TO_PTHREAD \
    -sEXIT_RUNTIME=1 -sASSERTIONS -ISource/VaRestBrowser/Public \
    --pre-js="$PWD/Source/VaRestBrowser/Web/socketio.js" \
    --pre-js="$PWD/Source/VaRestBrowser/Web/varest-browser.js" -sALLOW_MEMORY_GROWTH=1 \
    Tools/browser/Smoke.cpp -o "$build/probe.js"
  python3 -I -B Tools/browser/peer.py "$build"
)
```

Open [the loopback probe](http://127.0.0.1:18773/) and inspect the console. The page title becomes PASS when all checks finish. Failure codes 1–2 indicate Fetch, 3 WebSocket, 4 WebRTC, 5 a WebTransport datagram and 6 a bidirectional stream, 7 heap growth, 8 the Relay HTTP policy, 9 the offline queue and 10 a Socket.IO acknowledgement. The fixture binds loopback TCP 18773 and UDP 18774. It generates an ephemeral certificate in memory and pins its hash for the two HTTP/3 tests. Keep normal browser certificate checks enabled. Stop the fixture with Ctrl+C.

The WebRTC test uses two local browser peers. The Unreal Automation case runs two native peers separately. The two checks do not establish native-to-browser interoperability.

With Playwright and its Chromium installed, run `node Tools/browser/check-page.cjs` while the peer is listening. It checks a full page reload, account isolation, rejected delivery, credential handling, redirects and the payload limit. Add `--socketio` with the current reference peer on NODE_PATH to verify nested binary attachments and both acknowledgement directions against the official server. The lightweight admission and overflow checks in `node Tools/browser/test-adapter.cjs` require only Node.

The module embeds the official [Socket.IO 4.8.4 browser distribution](https://socket.io/docs/v4/client-installation/). The MIT license ships alongside it. `python3 -IB Tools/browser/vendor-socketio.py` reproduces the scoped bundle from its pinned npm SHA-512. This is a maintainer operation. Games require neither npm nor a CDN.
