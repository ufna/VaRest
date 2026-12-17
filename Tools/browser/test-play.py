"""Play WebRelay in a fresh Chromium profile against a plain static host."""
import argparse
import os
import sys
from pathlib import Path
from urllib.parse import urlsplit
from playwright.sync_api import sync_playwright


def observe(page):
    errors, requests, delivered = [], [], []
    page.on('pageerror', lambda e: errors.append(str(e)))
    page.on('console', lambda m: errors.append(m.text[:256]) if 'WEBGPU ERROR' in m.text else None)
    page.on('response', lambda r: requests.append((r.url, r.status, r.request.method)) if
            '/pilot.json?' in r.url or r.url.endswith('/relay-save') else None)
    page.on('request', lambda r: errors.append('Unexpected loopback fixture') if
            ':18773/' in r.url or ':18774/' in r.url else None)
    page.expose_function('receivedBytes', lambda data: delivered.append(data))
    page.add_init_script("""
        if (typeof RTCPeerConnection !== 'undefined') {
          const proto = RTCPeerConnection.prototype, create = proto.createDataChannel;
          proto.createDataChannel = function(...args) {
            const channel = create.apply(this, args);
            channel.addEventListener('message', e => receivedBytes(Array.from(new Uint8Array(e.data))));
            return channel;
          };
        }
    """)
    return errors, requests, delivered


def quick(browser, url, output):
    page = browser.new_page(viewport={'width': 360, 'height': 740}, has_touch=True, is_mobile=True)
    errors, requests, delivered = observe(page)
    traffic = []
    page.context.on('request', lambda request: traffic.append(request.url))
    # The compact mode has to work with neither a GPU nor an Unreal download.
    page.add_init_script("Object.defineProperty(navigator, 'gpu', {value:undefined})")
    page.goto(url)
    button = page.locator('#act')
    label = page.locator('#label')

    def tap(expected):
        assert label.inner_text() == expected, label.inner_text()
        button.tap()
        page.wait_for_function('!document.querySelector("#act").disabled')

    def fits():
        assert page.evaluate('document.documentElement.scrollWidth <= innerWidth')
        assert button.bounding_box()['height'] >= 44

    page.wait_for_function('!document.querySelector("#act").disabled')
    sizes = [(320, 640), (780, 360), (768, 1024), (1280, 800), (360, 740)]
    for width, height in sizes:
        page.set_viewport_size(dict(width=width, height=height))
        fits()
        if width in (360, 1280):
            page.screenshot(path=output / f'quick-{width}.png', full_page=True)
    assert button.bounding_box()['y'] + button.bounding_box()['height'] <= 740
    tap('Disconnect')
    tap('Save +1')
    page.reload()
    page.wait_for_function('!document.querySelector("#act").disabled')
    assert page.locator('#state').inner_text() == '1 queued' and not requests
    assert page.locator('#client').inner_text() == 'Score 1' and page.locator('#result').inner_text() == 'Score 0'
    page.screenshot(path=output / 'quick-queued.png')
    tap('Reconnect')
    assert page.locator('#result').inner_text() == 'Score 1'
    tap('Next experiment')
    button.tap()
    page.wait_for_function('document.querySelector("#state").textContent === "503"', timeout=5000)
    page.wait_for_function('!document.querySelector("#act").disabled')
    assert page.locator('#state').inner_text() == '503 → 200'
    tap('Next experiment')
    tap('Compare times')
    assert int(page.locator('#result').inner_text().split()[2]) >= 800
    tap('Next experiment')
    tap('Ping player')
    assert page.locator('#progress').inner_text() == '4 / 4 complete'
    page.screenshot(path=output / 'quick-peer.png')
    assert [r[1:] for r in requests] == [(200,'PUT'), (503,'GET'), (200,'GET'), (200,'GET'), (200,'GET')], requests
    assert requests[1][0] == requests[2][0] and 'slow=1' in requests[-1][0]
    assert delivered == [[42, 0, 255, 7]] * 2, delivered
    assert not errors, errors[:2]
    assert not any('/WebRelay/' in r or '/Engine/' in r or '/game.html' in r for r in traffic), traffic
    page.reload()
    page.wait_for_function('!document.querySelector("#act").disabled')
    assert label.inner_text() == 'Disconnect', 'Delivered score still queued'
    page.locator('#launch').click()
    page.get_by_text('Unreal Engine needs WebGPU', exact=False).wait_for()
    page.locator('#back').click()
    button.wait_for()
    page.close()
    print('QUICK PASS: five sizes, no WebGPU or game assets, reload, queue drain, retry, latency, WebRTC')


def check_render(page, canvas):
    # A running game can still present a black or blank WebGPU surface. Sample
    # the gold background at the left of the first Slate button after compositing.
    box = canvas.bounding_box()
    patch = page.screenshot(clip={'x':box['x'] + box['width'] * .04, 'y':box['y'] + box['height'] * .68,
                                  'width':5, 'height':5}, scale='css')
    color = page.evaluate("""async bytes => {
        const image = await createImageBitmap(new Blob([new Uint8Array(bytes)], {type:'image/png'}));
        const ctx = new OffscreenCanvas(1, 1).getContext('2d');
        ctx.drawImage(image, 0, 0, 1, 1);
        return Array.from(ctx.getImageData(0, 0, 1, 1).data);
    }""", list(patch))
    assert color[0] > 210 and color[1] > 170 and color[2] < 100, ('Missing Slate button', color)


def run(browser, url, output, touch=False):
    if touch:
        page = browser.new_page(viewport={'width':360, 'height':740}, has_touch=True, is_mobile=True, device_scale_factor=2)
        # A phone-sized window alone still exposes the desktop GPU's BC support.
        # Hide only BC. The adapter must really support and decode ASTC.
        page.add_init_script("""
            if (typeof GPUSupportedFeatures !== 'undefined') {
              const has = GPUSupportedFeatures.prototype.has;
              GPUSupportedFeatures.prototype.has = function(name) {
                return !name.startsWith('texture-compression-bc') && has.call(this, name);
              };
            }
        """)
    else:
        page = browser.new_page(viewport={'width':1711, 'height':1210})
    errors, requests, delivered = observe(page)
    traffic = set()
    page.context.on('request', lambda request: traffic.add(urlsplit(request.url).path))
    page.goto(url + '?mode=unreal', wait_until='commit', timeout=90000)
    for i in range(150):
        page.wait_for_timeout(1000)
        if requests or errors or page.locator('#boot').filter(has_text='Quick play').count():
            break
    if not requests or requests[0][1:] != (200, 'GET') or not page.evaluate('crossOriginIsolated'):
        page.screenshot(path=output / 'failed.png')
        raise RuntimeError((page.locator('body').inner_text()[:100], errors[:2], requests))
    frame = page.frame_locator('iframe')
    assert frame.locator('meta[name="ue-orientation"]').get_attribute('content') == 'any'
    frame.locator('#cover').wait_for(state='hidden', timeout=60000)
    selection = frame.locator('canvas').evaluate('async () => (await window.ueCompat.textureSet()).name')
    assert selection == ('astc' if touch else 'bc'), selection
    packs = {path for path in traffic if path.endswith('.pak') and '/Paks/' in path}
    assert packs and all(('/Paks/ASTC/' in path) == touch for path in packs), packs
    assert page.locator('#brand').is_visible() and 'Unreal Engine' in page.locator('#edition').inner_text()
    if not touch:
        width = frame.locator('canvas').evaluate('canvas => canvas.width')
        assert width >= 1711, width
        assert width >= frame.locator('canvas').bounding_box()['width']
    page.wait_for_timeout(700)
    page.screenshot(path=output / 'start.png')
    check_render(page, frame.locator('canvas'))

    def click(x, y, delay, name):
        if touch:
            page.locator(f'#touch [data-x="{x}"]').tap()
        else:
            box = frame.locator('canvas').bounding_box()
            page.mouse.click(box['x'] + x * box['width']/1024, box['y'] + y * box['height']/640, delay=80)
        page.wait_for_timeout(delay)
        page.screenshot(path=output / (name + '.png'))

    click(135, 440, 400, 'offline')
    click(350, 440, 900, 'queued')
    assert len(requests) == 1, ('Unexpected traffic before reconnect', requests)
    click(135, 440, 1400, 'online')
    click(610, 440, 1700, 'retry')
    page.set_viewport_size({'width': 857, 'height': 521})
    page.wait_for_timeout(800)
    if touch:
        page.set_viewport_size({'width':360, 'height':740})
        page.wait_for_timeout(500)
    click(870, 440, 2900, 'peer')
    click(85, 510, 1600, 'latency')
    check_render(page, frame.locator('canvas'))
    if errors:
        raise RuntimeError(errors[:2])
    if [r[1:] for r in requests] != [(200,'GET'), (200,'PUT'), (503,'GET'), (200,'GET'), (200,'GET')]:
        raise RuntimeError(requests)
    assert requests[2][0] == requests[3][0] and 'slow=1' in requests[-1][0]
    assert delivered == [[42, 0, 255, 7]] * 2, delivered
    page.close()
    print('TOUCH' if touch else 'MOUSE', selection, 'PLAY PASS: isolated, queue, retry, resize, WebRTC echo, latency, no WebGPU errors')


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('url')
    args.add_argument('output', type=Path)
    args.add_argument('--quick-only', action='store_true', help='skip the two WebGPU downloads')
    opt = args.parse_args()
    opt.output.mkdir(parents=True, exist_ok=True)
    # Keep both the compositor and mouse in the test display under Xvfb.
    display = ['--ozone-platform=x11'] if sys.platform == 'linux' and os.environ.get('DISPLAY') else []
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=os.environ.get('PROBE_CHROME'), headless=False,
                                     args=display + ['--enable-features=Vulkan', '--use-angle=vulkan', '--disable-dev-shm-usage'])
        quick(browser, opt.url, opt.output)
        if not opt.quick_only:
            run(browser, opt.url, opt.output)
        browser.close()
        if not opt.quick_only:
            (opt.output / 'portrait').mkdir(exist_ok=True)
            # Use Chromium's software Vulkan adapter for the ASTC test on a BC-only PC.
            with pw.chromium.launch(executable_path=os.environ.get('PROBE_CHROME'), headless=False, args=display + [
                    '--enable-features=Vulkan', '--use-angle=swiftshader', '--use-vulkan=swiftshader',
                    '--enable-unsafe-webgpu', '--enable-unsafe-swiftshader', '--disable-dev-shm-usage']) as mobile:
                run(mobile, opt.url, opt.output / 'portrait', touch=True)
