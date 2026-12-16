// The device profile. A classic script that index.html loads before the other page scripts and before the game's script. It sets
// window.ueProfile, which wasm-loader.js applies when it builds the engine's Module, and which the link's pthread pool expression
// reads (WasmTargetRules.cs PthreadPoolSize: the profile's pool first, else the link's own rule):
//   name    'ios' on iPhone and iPad (an iPad in desktop mode sends a Mac user agent with touch points), 'android' on Android
//           phones and tablets, 'desktop' elsewhere; ?profile=ios|android|desktop forces one (to try a profile on a desktop).
//           An iPhone or iPad always keeps 'ios': another profile there would drop the iOS safeguards (the single-threaded
//           engine, the small pthread pool) and could take more memory than the tab may use, so ?profile= is refused (logged)
// A profile's settings come from <meta name="ue-profile-<name>" content="memory=1536/1024 pool=32 fps=30">, empty by default, so
// nothing changes (the link's memory and pool, frames at the display's rate):
//   memory  a fixed wasm memory in MB (initial = maximum, so it never grows: some browsers' shared memory growth is unreliable
//           with threads); a list (1536/1280/1024) tries each size in turn when the browser will not reserve one (a 32-bit
//           browser's address space), and the link's own memory when it reserves none. A size must lie in the link's range
//           (-WasmInitialMemoryMB to -WasmMaximumMemoryMB) and the glue must take it (wasmMemory in INCOMING_MODULE_JS_API,
//           WasmToolChain.cs): the loader sets it only on a game script that does not refuse it. Without memory= the ios profile
//           still makes the link's own memory page-side (applyLinkMemory, UE-413253), so a refusal retries with a lower maximum
//           and only a refusal of every size stops the page, on the out-of-memory card; other profiles leave it to the glue
//   pool    the pthread pool's size, in place of the link's expression
//   audio   audio=thread: one audio thread for the single-threaded engine (iOS, below)
//   fps     a frame cap: the lower of it and the display's rate becomes a ceiling on the game's frame rate (-WebFrameRateLimit=: the
//           engine's page bridge holds t.MaxFPS at or below it, so later settings updates cannot lift it; a lower limit stays)
// and <meta name="ue-args-<name>"> has the profile's engine arguments (a device profile with -dp=, a starting resolution).
// audioThread: on iOS, where the engine runs without threads, one pthread of its own renders and plays the sound
// (-WebAudioThread, AudioMixerWebAudio.cpp), so it plays on through long frames; the link's iOS pool grows by one for it.
// ?audiothread=1|0 first, then <meta name="ue-audio-thread" content="1|0"> (UAT: bSingleThreadedAudioThread), then, only with no
// such tag, the profile's audio=thread. The tag or the profile asks for it in vain on an iPhone or iPad whose WebKit is 26 or
// earlier unless <meta name="ue-audio-thread-ios26" content="1"> (UAT: bUseAudioThreadOnIOS26AndBelow; ?audiothread=1 still turns it
// on there, as it decides first): there that Worker's own instance of the
// module took a template-size Development build's tab past the browser's memory cap during engine start (WebKit 27 does not pay
// for it). WebKit 27 has WebAssembly.Suspending and 26 does not, so a page without it counts as 26, as does one where the test
// fails. The rule uses the device's own iOS check (an iPhone or iPad user agent, or a Mac one with touch: iPadOS's desktop-class
// Safari), so a forced ?profile=ios on a desktop always takes the WebKit 27 path. UAT writes both tags on every stage, so a 1 or 0
// written into a page lasts only on a page edited after staging. audioWhy names what decided (the values: Docs/PageContract.md,
// ue-audio-thread); wasm-compat.js threading() reports it on iOS.
// Not with ?threads=force (a threaded engine has its own audio threads; ?threads=1 does not start one on iOS, wasm-compat.js)
// applyMemory(Module) gives the loader's Module the fixed memory, applyLinkMemory(Module, linkMemory(scriptText)) the link's
// memory with its retries; describe() is the PAGE PROFILE line
(() => {
  const query = new URLSearchParams(location.search);
  const ua = navigator.userAgent || '';
  const appleTouch = /iPhone|iPad|iPod/.test(ua) || (/Macintosh/.test(ua) && navigator.maxTouchPoints > 1);
  const android = !appleTouch && (/Android/.test(ua) || !!(navigator.userAgentData && navigator.userAgentData.platform === 'Android'));
  const asked = query.get('profile');
  const forced = asked === 'ios' || asked === 'android' || asked === 'desktop' ? (appleTouch && asked !== 'ios' ? null : asked) : null;
  // Refusals are logged now, for the page's own log (the error card's download), and named again in describe(), which the
  // loader prints once the page's log reaches a UAT or Launch On session
  const askRefused = appleTouch && asked && asked !== 'ios'
    ? ` (?profile=${asked} refused: an iPhone or iPad keeps the ios profile, single-threaded engine and small pthread pool)` : '';
  if (askRefused) console.log('PAGE PROFILE' + askRefused);
  const name = forced || (appleTouch ? 'ios' : android ? 'android' : 'desktop');
  const meta = document.querySelector('meta[name=ue-profile-' + name + ']');
  const text = meta && meta.content && !meta.content.includes('%') ? meta.content : '';
  const settings = new Map(text.split(/\s+/).filter(Boolean).map((pair) => pair.split('=')).filter((p) => p.length === 2).map(([k, v]) => [k.toLowerCase(), v]));
  const whole = (v) => { const n = Number(v); return Number.isInteger(n) && n > 0 ? n : null; };
  // the pool's size: a whole number from 1 to 128, the test the link's expression applies (WasmTargetRules.cs PthreadPoolSize)
  let poolRefused = null;
  const pool = (v) => {
    const n = whole(v);
    if (v !== undefined && !(n && n <= 128)) {
      poolRefused = v;
      console.log('PAGE PROFILE (pool=' + v + ' refused: not a whole number from 1 to 128)');
    }
    return n && n <= 128 ? n : null;
  };
  // MB to 64 KiB pages; applyMemory caps a size at 4 GiB for a build whose Memory64 was lowered (the most 32-bit addresses map),
  // a 64-bit memory takes larger sizes up to what the browser reserves
  const memoryPages = (settings.get('memory') || '').split('/').map(whole).filter(Boolean).map((mb) => mb * 16);
  const audioAsked = query.get('audiothread');
  const audioMeta = document.querySelector('meta[name=ue-audio-thread]');
  const audioMetaValue = audioMeta ? audioMeta.content.trim() : '';
  const ios26Meta = document.querySelector('meta[name=ue-audio-thread-ios26]');
  const ios26Allowed = !!ios26Meta && ios26Meta.content.trim() === '1';
  // WebKit 26 or earlier on an iPhone or iPad (above)
  const webkitBefore27 = appleTouch && (() => { try { return typeof WebAssembly.Suspending !== 'function'; } catch (e) { return true; } })();
  // what asked for the thread (the project's tag, else the device profile's audio=thread), then the WebKit 26 rule over it
  const audioAskedBy = audioMetaValue === '1' ? 'meta' : audioMetaValue === '0' ? '' : settings.get('audio') === 'thread' ? 'profile' : '';
  const audioRule = audioMetaValue === '0' ? 'meta' : !audioAskedBy ? 'none'
    : !webkitBefore27 ? (appleTouch && audioAskedBy === 'meta' ? 'ios27' : audioAskedBy) : ios26Allowed ? 'ios26-setting' : 'ios26';
  // ?audiothread= first
  const [audioWanted, audioWhy] = audioAsked === '1' || audioAsked === '0' ? [audioAsked === '1', 'query']
    : [!!audioAskedBy && (!webkitBefore27 || ios26Allowed), audioRule];
  const profile = {
    name,
    forced: !!forced,
    memoryPages,
    poolSize: pool(settings.get('pool')),
    fps: whole(settings.get('fps')),
    // (?threads=1 is refused on an iOS page kept single-threaded, wasm-compat.js threading(), so only ?threads=force rules it out)
    audioThread: name === 'ios' && query.get('threads') !== 'force' && audioWanted,
    audioWhy,
    reserved: 0,   // the pages applyMemory reserved (0: the link's own memory)
  };
  profile.configured = memoryPages.length > 0 || !!profile.poolSize || !!profile.fps || poolRefused !== null || !!askRefused || profile.audioThread;
  profile.describe = () => `PAGE PROFILE ${name}${profile.forced ? ' (forced)' : ''} memory=${profile.reserved ? (profile.reserved / 16) + ' MB fixed'
    : profile.linkAsk && profile.linkAsk.refused.length ? `${profile.linkAsk.initialMB}/${profile.linkAsk.maximumMB} MB (link maximum ${profile.linkAsk.linkMaximumMB} MB refused)` : 'link default'}`
    + ` pool=${profile.poolSize || 'link default'}${poolRefused !== null ? ` (pool=${poolRefused} refused: not a whole number from 1 to 128)` : ''}`
    + ` fps=${profile.fps || 'display rate'}${askRefused}${profile.audioThread ? ' audio=thread' : ''}`;
  // Module.wasmMemory, shared (the build has threads), 64-bit addressed unless the build's Memory64 was lowered at link
  profile.applyMemory = (Module, options) => {
    if (!memoryPages.length) return false;
    const index64 = !(options && options.lowered);
    for (const asked of memoryPages) {
      const pages = index64 ? asked : Math.min(65536, asked);
      try {
        Module.wasmMemory = new WebAssembly.Memory(index64
          ? { initial: BigInt(pages), maximum: BigInt(pages), shared: true, address: 'i64' }
          : { initial: pages, maximum: pages, shared: true });
        profile.reserved = pages;
        // Recorded with the memory, for the engine's heap ceiling (WasmPlatformMemory.cpp uses it only while this memory is the
        // one the module runs in). A property of the page's own: an ASSERTIONS glue makes Module.wasmMemory a getter that aborts
        Module.ueFixedMemory = { memory: Module.wasmMemory, pages };
        return true;
      } catch (e) {
        console.log('PAGE PROFILE memory ' + (pages / 16) + ' MB refused: ' + e);
      }
    }
    return false;
  };
  // The link's own memory, read from the game script the page holds (UE-413253): emscripten's initMemory makes
  // new WebAssembly.Memory({ initial, maximum, shared }) from the link's INITIAL_MEMORY and MAXIMUM_MEMORY, as a literal page count,
  // or as INITIAL_MEMORY / 65536 with var INITIAL_MEMORY = <bytes> (an unoptimized glue), BigInt(...) around either for a 64-bit
  // memory. { initial, maximum } in 64 KiB pages and index64, or null when the glue reads otherwise (the glue then makes its own)
  profile.linkMemory = (scriptText) => {
    if (typeof scriptText !== 'string') return null;
    const at = scriptText.indexOf('new WebAssembly.Memory(');
    if (at < 0) return null;
    const end = scriptText.indexOf('})', at);
    if (end < 0 || end - at > 2000) return null;
    const body = scriptText.slice(at, end).replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
    const value = (key) => {
      const m = body.match(new RegExp('["\']?' + key + '["\']?\\s*:\\s*([^,}]+)'));
      if (!m) return null;
      let v = m[1].trim().replace(/^BigInt\((.*)\)$/, '$1').replace(/^(\d+)n$/, '$1').trim();
      const div = v.match(/^([A-Za-z_$][\w$]*|\d+)\s*\/\s*65536$/);
      if (div) {
        const name = div[1];
        const bytes = /^\d+$/.test(name) ? Number(name) : (() => {
          const d = scriptText.slice(Math.max(0, at - 4000), at).match(new RegExp('\\b' + name.replace(/\$/g, '\\$') + '\\s*=\\s*(\\d+)\\s*;'));
          return d ? Number(d[1]) : NaN;
        })();
        return bytes % 65536 === 0 ? bytes / 65536 : null;
      }
      return /^\d+$/.test(v) ? Number(v) : null;
    };
    const initial = value('initial'), maximum = value('maximum');
    const shared = /["']?shared["']?\s*:\s*(?:true|!0)/.test(body);
    const index64 = /["']?address["']?\s*:\s*["']i64["']/.test(body);
    if (!initial || !maximum || maximum < initial || !shared || (!index64 && maximum > 65536)) return null;
    return { initial, maximum, index64 };
  };
  // The link's memory made by the page, on an iPhone or iPad (the ios profile without a fixed memory=), so a refusal can be
  // retried with less (UE-413253: Safari refused the link's 512 MB growable to 4 GB with "RangeError: Out of memory" before the
  // game started, and the glue, which asks once, stopped the page). First the link's own memory, the same descriptor the glue
  // would ask for, so a load the browser lets through is unchanged; then, refused, the same initial size (the module's import
  // takes no less) growable to a lower maximum: 2048, 1536, 1024 and 768 MB, each below the link's maximum and above its initial
  // size (a lower maximum is a smaller reservation of address space; the game's heap grows into it as it needs). Lyra's heap
  // tops out at about 500 MB on the mobile tier, so 768 is the floor: below it the game would only run out of memory later.
  // The memory goes on Module.wasmMemory (the glue reads it: wasmMemory in INCOMING_MODULE_JS_API) and on Module.uePageMemory
  // with its sizes, for the engine's heap ceiling (UE-414227: emscripten_get_heap_max() is the link's maximum, which a lower one
  // makes unreachable; the glue's growth is refused above the memory's own maximum and the allocation then fails as an out of
  // memory). Returns the memory, or null when every size was refused (lastRefusal holds the browser's error)
  // (a lower maximum is what a refusing browser can give; the glue's heap growth then stops near it rather than at it: it asks
  // for up to a fifth more than it needs, capped by the link's maximum, not this one, so the last fifth of the memory can go
  // unused. A growth that fills the page's memory exactly is UE-414227)
  profile.linkLadder = (link) => {
    const sizes = [link.maximum];
    for (const mb of [2048, 1536, 1024, 768]) if (mb * 16 < link.maximum && mb * 16 > link.initial) sizes.push(mb * 16);
    return sizes;
  };
  profile.lastRefusal = null;
  profile.linkAsk = null;
  profile.applyLinkMemory = (Module, link) => {
    const big = (n) => link.index64 ? BigInt(n) : n;
    const refused = [];
    for (const maximum of profile.linkLadder(link)) {
      try {
        const memory = new WebAssembly.Memory(link.index64
          ? { initial: big(link.initial), maximum: big(maximum), shared: true, address: 'i64' }
          : { initial: link.initial, maximum, shared: true });
        Module.wasmMemory = memory;
        Module.uePageMemory = { memory, initialPages: link.initial, maximumPages: maximum, linkMaximumPages: link.maximum };
        profile.linkAsk = { initialMB: link.initial / 16, maximumMB: maximum / 16, linkMaximumMB: link.maximum / 16, refused };
        if (refused.length) {
          profile.configured = true;
          console.log(`PAGE PROFILE memory ${link.initial / 16} MB growable to ${maximum / 16} MB (refused: ${refused.map((r) => r + ' MB').join(', ')})`);
        }
        return memory;
      } catch (e) {
        profile.lastRefusal = e;
        refused.push(maximum / 16);
        console.log(`PAGE PROFILE memory ${link.initial / 16} MB growable to ${maximum / 16} MB refused: ${e}`);
      }
    }
    return null;
  };
  window.ueProfile = profile;
})();
