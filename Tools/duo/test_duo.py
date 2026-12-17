"""Exercise a real room from two Chromium tabs with both VaRest transports."""
import argparse
import base64
import os
import sys
from pathlib import Path
from playwright.sync_api import sync_playwright


def check_shape(page):
    # The iframe and its native viewport must both fill the same 3:2 area.
    # The old two-axis scale filled the box but stretched the game inside it.
    page.wait_for_function("""() => {
        const bounds=document.querySelector('#field').getBoundingClientRect();
        const surface=document.querySelector('#field iframe, #field canvas');
        const view=surface.getBoundingClientRect();
        const pixels=surface.contentDocument?.querySelector('canvas') || surface;
        return Math.abs(bounds.width - bounds.height * 1.5) < 0.1
            && ['top','bottom','left','right'].every(edge=>Math.abs(bounds[edge]-view[edge])<0.1)
            && Math.abs(pixels.width / pixels.height - 1.5) < 0.01;
    }""", timeout=5000)
    assert page.evaluate('document.documentElement.scrollWidth <= innerWidth')


def choose(page, transport):
    page.locator('#'+transport).click()
    page.locator('#'+transport+'[aria-pressed=true]').wait_for()
    assert page.locator('#live').inner_text().lower() == 'waiting'


def connected(page, transport):
    page.wait_for_function("""mode =>
        document.getElementById(mode).getAttribute('aria-pressed') === 'true'
        && document.body.classList.contains('active')
        && Number(document.querySelector('#ping').textContent)>0
        && Number(document.querySelector('#rx').textContent)>0
        && Number(document.querySelector('#tx').textContent)>0""", arg=transport, timeout=100000)
    check_shape(page)
    if page.locator('#unreal').get_attribute('aria-current') == 'page':
        assert page.locator('#build').is_visible()
        assert page.locator('#runtime').inner_text().lower() in ('listen server', 'game client')
        assert page.locator('#boot').is_hidden()
    else:
        assert page.locator('#build').is_hidden() and page.locator('#boot').is_hidden()


def catch(page, x, y):
    page.bring_to_front()
    page.locator('#field').scroll_into_view_if_needed()
    field = page.locator('#field').bounding_box()
    px = field['x'] + field['width'] * x
    py = field['y'] + field['height'] * y
    if page.evaluate('navigator.maxTouchPoints'):
        page.touchscreen.tap(px,py)
    else:
        page.mouse.click(px,py,delay=70)


def score(pages, left, right):
    for page in pages:
        page.wait_for_function("""scores => {
          const output = document.getElementById('score');
          if (output) return output.textContent === 'Gold '+scores[0]+', cyan '+scores[1];
          return ['s1','s2'].every((id,i)=>Number(document.getElementById(id).textContent)===scores[i]);
        }""",arg=[left,right],timeout=15000)


def sample_slate(page, points, cyan=False):
    # Sample actual WebGPU pixels, independently of the stats bridge.
    shot = page.locator('#field').screenshot(scale='css')
    return page.evaluate("""async ([data,points,cyan])=>{
      const bytes=Uint8Array.from(atob(data), c=>c.charCodeAt(0));
      const image=await createImageBitmap(new Blob([bytes],{type:'image/png'}));
      const ctx=new OffscreenCanvas(450,300).getContext('2d',{willReadFrequently:true});
      ctx.drawImage(image,0,0,450,300);
      return points.map(([x,y])=>{
        const rgba=ctx.getImageData(x-26,y-26,52,52).data;
        let count=0;
        for(let i=0;i<rgba.length;i+=4) {
          if(cyan ? rgba[i]<135&&rgba[i+1]>195&&rgba[i+2]>180
                  : rgba[i]>205&&rgba[i+1]>125&&rgba[i+2]<130) count++;
        }
        return count;
      });
    }""",[base64.b64encode(shot).decode(),points,cyan])


def check_slate(page, ship=(104,165)):
    # The only arena in Unreal mode must be the visible WebGPU surface.
    frame = page.frames[1]
    assert not page.locator('#field canvas, #field .hud').count()
    canvas = frame.locator('canvas').first
    canvas.wait_for(state='visible')
    assert frame.evaluate("crossOriginIsolated && !!navigator.gpu")
    assert page.locator('#field iframe').evaluate("f=>getComputedStyle(f).opacity==='1'")
    check_shape(page)
    pixels = sample_slate(page,[ship,(225,153)])
    assert min(pixels)>10, ('Unreal missing gold ship or spark',pixels)


def predict_catch(host, guest):
    # Hold outgoing WebSocket packets. Older server positions still arrive.
    # The cyan ship must reach the spark before the host can award the point.
    guest.evaluate("""() => {
        const room=duoFlight(document.querySelector('#field iframe').contentWindow);
        const pending=[], write=room.write;
        room.write=bytes=>{ pending.push(bytes); return true; };
        window.releaseFlight=()=>{
            delete window.releaseFlight;
            room.write=write;
            return pending.length>0 && pending.every(bytes=>room.write(bytes));
        };
    }""")
    try:
        catch(guest,.21,.36)
        guest.wait_for_timeout(900)
        counts=sample_slate(guest,[(95,108),(347,165)],cyan=True)
        assert counts[0]>10 and counts[1]<10, ('guest waited for movement RPC',counts)
        for p in (host,guest):
            assert p.locator('#score').text_content()=='Gold 2, cyan 1'
    finally:
        released=guest.evaluate('releaseFlight()')
    assert released, 'Expected buffered Unreal packets'


def match(browser, url, ue, folder, guest_browser=None):
    name = 'unreal' if ue else 'quick'
    ctx = browser.new_context(viewport={'width': 1320, 'height': 900})
    guest = guest_browser.new_context(viewport={'width':790,'height':840}) if guest_browser else ctx
    errors, frames = [], []
    # Observe passively. Routing disables Chromium's HTTP cache during
    # the two simultaneous engine restarts on each transport change.
    def watch_request(request):
        if request.url.split('?')[0].endswith('/arena.js'):
            errors.append('Unexpected Quick play renderer request')

    def watch(page):
        def console(msg):
            if 'WEBGPU ERROR' in msg.text:
                errors.append(msg.text[:240])
            if msg.text.startswith('UE_RUN BOOT first_frame'):
                print(msg.text[:80])
        page.on('console',console)
        def wire(socket):
            socket.on('framesent', lambda data: frames.append(len(data)) if isinstance(data, bytes) else None)
        page.on('websocket', wire)

    for context in {ctx,guest}:
        if ue:
            context.on('request',watch_request)
        context.on('weberror', lambda event: errors.append(str(event.error)[:150]))
        context.on('page', watch)
    a = ctx.new_page()
    if not ue:
        ctx.add_init_script("Object.defineProperty(navigator,'gpu',{value:undefined})")
    a.goto(url + ('?engine=ue' if ue else ''))
    a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
    if ue:
        a.locator('#boot').wait_for()
        assert a.locator('#build').is_hidden()
        a.locator('#progress[value]').wait_for(state='attached',timeout=90000)
        a.screenshot(path=folder / 'unreal-start.png')
        a.locator('#build').wait_for(timeout=95000)
        assert a.locator('#runtime').text_content() == 'Slate / WebGPU'
        assert a.locator('#build svg').evaluate('svg => svg.getBBox().width > 0')
        assert a.locator('#ping').inner_text() == '—' and not frames
        waiting_world = a.frames[1]
        a.screenshot(path=folder / 'unreal-waiting.png')
        check_slate(a)
    else:
        assert len(a.frames) == 1 and a.locator('#build').is_hidden()
    # Copy before choosing the transport. The room must apply the latest
    # selection even if the invitation has already been sent to another device.
    ctx.grant_permissions(['clipboard-read','clipboard-write'])
    a.bring_to_front()
    a.locator('#copy').click()
    a.wait_for_function("document.querySelector('#copy span').textContent==='Copied!'")
    link = a.evaluate('navigator.clipboard.readText()')
    assert link == a.url == a.locator('#room-link').input_value()
    choose(a,'rtc')
    assert a.locator('#route.direct').count()
    if guest_browser:
        b = guest.new_page()
        b.goto(link)
        b.locator('#accept').wait_for()
        assert not frames and b.locator('#rtc').get_attribute('aria-pressed') == 'true'
        b.locator('#accept').click()
    else:
        choose(a,'ws')
        with ctx.expect_page() as popup:
            a.locator('#new').click()
        b = popup.value
    pair = [a,b]
    try:
        for p in pair:
            connected(p, 'rtc' if guest_browser else 'ws')
            assert len(p.frames) == (2 if ue else 1)
            if ue:
                assert p.frames[1].evaluate("crossOriginIsolated && !!document.querySelector('canvas')")
        if ue:
            assert a.frames[1] == waiting_world
            assert not errors, errors[:2]
            assert [p.locator('#runtime').text_content() for p in pair] == ['Listen server','Game client']
        assert frames and (max(frames)>20 if ue else set(frames)=={20})
        catch(a,.50,.51)
        score(pair,1,0)
        if guest_browser:
            b.locator('#ws').click()
            for p in pair:
                connected(p,'ws')
            score(pair,1,0)
        frames.clear()
        b.bring_to_front()
        b.locator('#rtc').click()
        if guest_browser:
            a.locator('#accept').click()
        for p in pair:
            connected(p, 'rtc')
        score(pair,1,0)
        b.set_viewport_size({'width':852,'height':840})
        check_shape(b)
        catch(b,.72,.31)
        score(pair,1,1)
        # One SDP offer and one answer. A point scored after signaling must
        # arrive without any further binary frames on the room WebSocket.
        before=len(frames)
        assert before>=2 and all(n>100 for n in frames[-2:]), frames[-5:]
        catch(a,.34,.73)
        score(pair,2,1)
        assert len(frames)==before
        b.screenshot(path=folder / (name+'-guest.png'))
        a.bring_to_front()
        a.mouse.move(4,4)
        if ue:
            # Keep the homepage preview reproducible from a real match.
            box = a.locator('.layout').bounding_box()
            a.screenshot(path=folder / 'duo.jpg',quality=93,clip={
                'x':round(box['x'])-30,'y':round(box['y'])-140,'width':1230,'height':756})
        a.screenshot(path=folder / (name+'-direct.png'))
        a.locator('#ws').click()
        for p in pair:
            connected(p,'ws')
        score(pair,2,1)
        if ue:
            predict_catch(a,b)
        else:
            catch(b,.21,.36)
        score(pair,2,2)
        assert len(frames)>before
        for p in pair:
            print(name, 'ping, sent, received', p.locator('#ping,#tx,#rx').all_text_contents())
        for i, (x,y) in enumerate([(.81,.69),(.45,.29),(.59,.77)]):
            catch(a,x,y)
            score(pair,3+i,2)
        score(pair,0,0)
        b.close()
        a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
        assert a.locator('#ping').inner_text()=='—'
        assert a.locator('#room-link').input_value()==link and a.locator('#ws').is_enabled()
        if ue:
            a.locator('#build').wait_for(timeout=95000)
            assert a.locator('#runtime').text_content() == 'Slate / WebGPU'
        else:
            assert len(a.frames)==1
        assert not errors, errors
    except Exception:
        for i,p in enumerate(pair):
            if not p.is_closed():
                print(name,i,p.locator('#live,#toast,#note,#s1,#s2,#score').all_text_contents(),errors)
                p.screenshot(path=folder / (name+str(i)+'-failure.png'), timeout=5000)
        raise
    finally:
        if guest_browser:
            guest.close()
        ctx.close()


def touch_slate(browser, url, folder):
    page=browser.new_page(viewport={'width':390,'height':844},has_touch=True,is_mobile=True,device_scale_factor=2)
    try:
        page.goto(url+'?engine=ue')
        page.locator('#build').wait_for(timeout=95000)
        check_slate(page)
        world=page.frames[1]
        for width,height in [(844,390),(320,670),(390,844)]:
            page.set_viewport_size(dict(width=width,height=height))
            check_shape(page)
            assert page.frames[1]==world
        catch(page,.72,.36)
        # Free flight has no peer or score to poll. Allow the ship to travel.
        page.wait_for_timeout(1200)
        check_slate(page,ship=(324,108))
        page.screenshot(path=folder/'touch-unreal.png',full_page=True)
    finally:
        page.close()


def phone(browser, url, folder):
    a=browser.new_page(viewport={'width': 390, 'height': 844}, has_touch=True, is_mobile=True, device_scale_factor=2)
    a.goto(url)
    a.wait_for_function("document.querySelector('#live').textContent==='Waiting'")
    choose(a,'rtc')
    b=browser.new_page()
    b.goto(a.locator('#room-link').input_value())
    b.locator('#fallback').click()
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
        check_shape(a)
        a.screenshot(path=folder / f'touch-{width}.png',full_page=True)
    b.close()
    a.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('url', help='URL ending in /play/duo/')
    parser.add_argument('output', type=Path)
    parser.add_argument('--quick-only', action='store_true')
    parser.add_argument('--swiftshader', action='store_true', help='Use Chromium software Vulkan for local GPU testing')
    parser.add_argument('--separate', action='store_true', help='Open the Unreal invite in a second browser process')
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    with sync_playwright() as pw:
        display = ['--ozone-platform=x11'] if sys.platform == 'linux' and os.environ.get('DISPLAY') else []
        gpu = (['--use-angle=swiftshader','--use-vulkan=swiftshader','--enable-unsafe-webgpu',
                '--enable-unsafe-swiftshader'] if args.swiftshader else ['--use-angle=vulkan'])
        def launch():
            return pw.chromium.launch(executable_path=os.getenv('PROBE_CHROME'), headless=args.quick_only,
                args=display + gpu + ['--enable-features=Vulkan','--disable-dev-shm-usage',
                      '--disable-background-timer-throttling','--disable-renderer-backgrounding',
                      '--disable-backgrounding-occluded-windows'])
        browser = launch()
        guest = None
        try:
            match(browser,args.url,False,args.output)
            phone(browser,args.url,args.output)
            if not args.quick_only:
                guest = launch() if args.separate else None
                match(browser,args.url,True,args.output,guest)
                touch_slate(browser,args.url,args.output)
            print('Signal Chase passed')
        finally:
            if guest:
                guest.close()
            browser.close()
