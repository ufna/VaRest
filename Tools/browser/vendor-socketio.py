"""Reproduce the local, isolated browser client from the official npm distribution."""
import base64
import hashlib
import io
from pathlib import Path
import tarfile
import urllib.request

version = '4.8.4'
integrity = '7wjKAvVXYOJsbmUgkWbnhPD4bFpkqrUR0++XOjpGFmqDqsqV1CI93VTraeExLxpjxEqrWgFoSRZu1ihjLWfkAA=='
target = Path(__file__).resolve().parents[2] / 'Source/VaRestBrowser/Web'
with urllib.request.urlopen(f'https://registry.npmjs.org/socket.io-client/-/socket.io-client-{version}.tgz', timeout=30) as response:
    archive = response.read()
if hashlib.sha512(archive).digest() != base64.b64decode(integrity):
    raise SystemExit('Socket.IO distribution failed integrity check')
with tarfile.open(fileobj=io.BytesIO(archive)) as source:
    bundle = source.extractfile('package/dist/socket.io.min.js').read().decode().split('//# sourceMappingURL=')[0]
    license_text = source.extractfile('package/LICENSE').read().decode()
# Scope the UMD export to VaRest. Never override an application's global io().
(target / 'socketio.js').write_text("""// Reproduce with Tools/browser/vendor-socketio.py
if (typeof document !== 'undefined') {
(function(module, exports) {
""" + bundle.rstrip() + """
globalThis['VaRestSocketIO'] = module.exports;
})({}, {});
}
""")
(target / 'socketio.LICENSE').write_text(license_text.rstrip() + '\n')
