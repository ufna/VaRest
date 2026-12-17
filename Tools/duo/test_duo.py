"""Exercise a real room from two Chromium tabs with both VaRest transports."""
import argparse
import os
import sys
from pathlib import Path
from playwright.sync_api import sync_playwright


def connected(page, transport):
    page.wait_for_function("""mode =>
        document.getElementById(mode).getAttribute('aria-pressed') === 'true'
        && document.body.classList.contains('active')
        && Number(document.querySelector('#ping').textContent)>0
        && Number(document.querySelector('#rx').textContent)>0
        && Number(document.querySelector('#tx').textContent)>0""", arg=transport, timeout=100000)
    assert page.evaluate('document.documentElement.scrollWidth <= innerWidth')
    if page.locator('#unreal').get_attribute('aria-current') == 'page':
        assert page.locator('#build').is_visible()
        assert page.locator('#runtime').inner_text().lower() in ('listen server', 'game client')
        assert page.locator('#boot').is_hidden()
    else:
        assert page.locator('#build').is_hidden() and page.locator('#boot').is_hidden()


def catch(page, x, y):
    box = page.locator('#field canvas').bounding_box()
    coords = dict(x=box['width']*x, y=box['height']*y)
    page.bring_to_front()
    if page.evaluate('navigator.maxTouchPoints'):
        page.locator('#field canvas').tap(position=coords)
    else:
        page.locator('#field canvas').click(position=coords)


def score(pages, left, right):
    for page in pages:
        page.wait_for_function("""scores =>
            ['s1','s2'].every((id,i)=>Number(document.getElementById(id).textContent)===scores[i])""",
            arg=[left, right], timeout=15000)


def match(browser, url, ue, folder):
    name = 'unreal' if ue else 'quick'
    ctx = browser.new_context(viewport={'width': 1320, 'height': 850})
    errors, frames = [], []
    ctx.on('weberror', lambda event: errors.append(str(event.error)[:150]))

    def watch(page):
        def wire(socket):
            socket.on('framesent', lambda data: frames.append(len(data)) if isinstance(data, bytes) else None)
        page.on('websocket', wire)

    ctx.on('page', watch)
    a = ctx.new_page()
    if not ue:
        ctx.add_init_script("Object.defineProperty(navigator,'gpu',{value:undefined})")
    a.goto(url + ('?engine=ue' if ue else ''))
    a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
    if ue:
        a.locator('#boot').wait_for()
        assert a.locator('#build').is_hidden()
        a.screenshot(path=folder / 'unreal-start.png')
        a.locator('#build').wait_for(timeout=95000)
        assert a.locator('#runtime').text_content() == 'Build running'
        assert a.locator('#build svg').evaluate('svg => svg.getBBox().width > 0')
        assert a.locator('#ping').inner_text() == '—' and not frames
        waiting_world = a.frames[1]
        a.screenshot(path=folder / 'unreal-waiting.png')
    else:
        assert len(a.frames) == 1 and a.locator('#build').is_hidden()
    with ctx.expect_page() as popup:
        a.locator('#new').click()
    b = popup.value
    pair = [a,b]
    try:
        for p in pair:
            connected(p, 'ws')
            assert len(p.frames) == (2 if ue else 1)
            if ue:
                assert p.frames[1].evaluate("crossOriginIsolated && !!document.querySelector('canvas')")
        if ue:
            assert a.frames[1] == waiting_world
            assert [p.locator('#runtime').text_content() for p in pair] == ['Listen server','Game client']
        assert frames and (max(frames)>20 if ue else set(frames)=={20})
        catch(a,.50,.51)
        score(pair,1,0)
        frames.clear()
        b.bring_to_front()
        b.locator('#rtc').click()
        for p in pair:
            connected(p, 'rtc')
        score(pair,1,0)
        catch(b,.72,.31)
        score(pair,1,1)
        # One SDP offer and one answer. A point scored after signaling must
        # arrive without any further binary frames on the room WebSocket.
        before=len(frames)
        assert before>=2 and all(n>100 for n in frames[-2:]), frames[-5:]
        catch(a,.34,.73)
        score(pair,2,1)
        assert len(frames)==before
        a.bring_to_front()
        a.mouse.move(4,4)
        a.screenshot(path=folder / (name+'-direct.png'))
        a.locator('#ws').click()
        for p in pair:
            connected(p,'ws')
        score(pair,2,1)
        catch(b,.21,.36)
        score(pair,2,2)
        assert len(frames)>before
        for p in pair:
            print(name, 'ping, sent, received', p.locator('#ping,#tx,#rx').all_text_contents())
        if not ue:
            for i, (x,y) in enumerate([(.81,.69),(.45,.29),(.59,.77)]):
                catch(a,x,y)
                score(pair,3+i,2)
            for p in pair:
                p.wait_for_function("document.querySelector('#round').textContent==='First to 5'")
            score(pair,0,0)
        b.close()
        a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
        assert a.locator('#ping').inner_text()=='—'
        if ue:
            a.locator('#build').wait_for(timeout=95000)
            assert a.locator('#runtime').text_content() == 'Build running'
        else:
            assert len(a.frames)==1
        assert not errors, errors
    except Exception:
        for i,p in enumerate(pair):
            if not p.is_closed():
                print(name,i,p.locator('#live,#toast,#note,#s1,#s2').all_text_contents(),errors)
                p.screenshot(path=folder / (name+str(i)+'-failure.png'), timeout=5000)
        raise
    finally:
        ctx.close()


def phone(browser, url, folder):
    a=browser.new_page(viewport={'width': 390, 'height': 844}, has_touch=True, is_mobile=True, device_scale_factor=2)
    a.goto(url)
    a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
    b=browser.new_page()
    b.goto(a.url)
    connected(a,'ws')
    catch(a,.5,.51)
    score([a,b],1,0)
    b.bring_to_front()
    b.locator('#rtc').click()
    a.locator('#accept').wait_for()
    a.locator('#accept').click()
    for p in [a,b]:
        connected(p,'rtc')
    for width,height in [(320,670),(390,844),(844,390)]:
        a.set_viewport_size(dict(width=width,height=height))
        assert a.evaluate('document.documentElement.scrollWidth <= innerWidth')
        a.screenshot(path=folder / f'touch-{width}.png',full_page=True)
    b.close()
    a.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('url', help='URL ending in /play/duo/')
    parser.add_argument('output', type=Path)
    parser.add_argument('--quick-only', action='store_true')
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    with sync_playwright() as pw:
        display = ['--ozone-platform=x11'] if sys.platform == 'linux' and os.environ.get('DISPLAY') else []
        browser = pw.chromium.launch(executable_path=os.getenv('PROBE_CHROME'), headless=args.quick_only,
            args=display + ['--enable-features=Vulkan','--use-angle=vulkan','--disable-dev-shm-usage',
                  '--disable-background-timer-throttling','--disable-renderer-backgrounding',
                  '--disable-backgrounding-occluded-windows'])
        try:
            match(browser,args.url,False,args.output)
            phone(browser,args.url,args.output)
            if not args.quick_only:
                match(browser,args.url,True,args.output)
            print('Signal Chase passed')
        finally:
            browser.close()
