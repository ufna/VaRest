// The room owns membership and transport changes. The first player owns the score.
'use strict';
(() => {
  const web = globalThis.VaRestWeb, decode = new TextDecoder();
  const el = id => document.getElementById(id);
  const show = (id, value) => { el(id).textContent = value; };
  const unreal = new URLSearchParams(location.search).get('engine') === 'ue';
  const endpoint = location.hostname === '127.0.0.1' ? 'ws://127.0.0.1:18789/_va/duo' : 'wss://ufna.dev/_va/duo';
  const key = /^[a-f0-9]{32}$/.test(location.hash.slice(1)) ? location.hash.slice(1) :
    Array.from(crypto.getRandomValues(new Uint8Array(16)), x => x.toString(16).padStart(2,'0')).join('');
  const invite=location.origin+location.pathname+(unreal?'?engine=ue':'')+'#'+key;
  history.replaceState(null,'',invite);
  el('room-link').value=invite;
  el('room-link').onclick=()=>el('room-link').select();
  el('new').href = invite;
  if(unreal) {
    el('source').href='https://github.com/ufna/VaRest/tree/develop/Tools/browser/WebRelay/Source/WebRelay';
    el('source').firstChild.textContent='C++ source ';
    // Background tabs can suspend the render loop while the engine is starting.
    el('new').lastChild.textContent='Open second window';
    el('new').addEventListener('click', event=>{
      if(event.metaKey || event.ctrlKey || event.shiftKey) return;
      event.preventDefault();
      window.open(invite,'_blank','popup,noopener,noreferrer,width=790,height=840');
    });
  }
  el(unreal?'unreal':'quick').setAttribute('aria-current','page');
  show('explain',unreal ?
    'Unreal Engine 5.9 draws the game in Slate on WebGPU. The guest predicts movement locally while a VaRest NetDriver sends the target to the host. The listen server confirms positions and awards points. Switching transports restarts both engines and keeps the score.' :
    'Quick play runs the VaRest browser adapter directly. Each update packs two coordinates, the score and two clocks into 16 bytes. Choose Unreal 5.9 to start a new room with engine replication.');
  let copied;
  el('copy').onclick = async () => {
    try {
      await navigator.clipboard.writeText(invite);
      el('copy').querySelector('span').textContent='Copied!';
      clearTimeout(copied);
      copied=setTimeout(()=> { el('copy').querySelector('span').textContent='Copy link'; },1800);
    } catch { window.prompt('Copy this private invite',invite); }
  };
  function message(text) {
    show('toast',text);
    el('toast').hidden=!text;
  }

  function newRoom() {
    history.replaceState(null,'',location.pathname+location.search);
    location.reload();
  }
  el('leave').onclick=newRoom;

  let socket=0, peer=0, engine, direct=false, lastSend=0, lastReceive=0, started=0;
  let bootTimeout, resizeEngine, arena, lastProgress=0;
  let received=0, sent=0, sampled=0, ack=0, echo=0, inTotal=0, outTotal=0;
  const historyMs=[];
  function plot() {
    const chart=el('chart'), ctx=chart.getContext('2d');
    chart.width=380; chart.height=104;
    const max=Math.max(50,...historyMs)*1.15;
    ctx.strokeStyle='#26344c'; ctx.lineWidth=2;
    for(let i=1;i<=3;i++) {
      ctx.beginPath(); ctx.moveTo(0,i*26); ctx.lineTo(380,i*26); ctx.stroke();
    }
    ctx.beginPath();
    historyMs.forEach((v,i)=>ctx.lineTo(380-(historyMs.length-1-i)*10,99-v*94/max));
    ctx.strokeStyle='#61f9ec'; ctx.lineJoin='round'; ctx.lineWidth=4; ctx.stroke();
  }
  function rate(id,n,ms) {
    const speed=n*1000/ms;
    show(id,speed<1000?Math.round(speed):(speed/1000).toFixed(1));
    show(id+'u',speed<1000?'B/s':'kB/s');
  }
  function updateLink(stamp,reply) {
    const now=performance.now();
    if(!stamp || stamp<=echo) return false;
    if(!lastReceive) {
      el('retry').hidden=true;
      document.body.classList.add('active');
      if(unreal) show('runtime',room.host?'Listen server':'Game client');
      show('live','Connected');
      message('');
    }
    lastReceive=now;
    echo=stamp;
    if(reply>ack && reply<=now) {
      ack=reply;
      const ms=Math.round(now-reply);
      show('ping',ms);
      historyMs.push(ms);
      if(historyMs.length>39) historyMs.shift();
      plot();
    }
    return true;
  }

  // This bridge is private to the current same-origin engine instance. Late calls
  // from the previous world cannot reach a new session after a transport switch.
  const room={
    paired:false, host:true, rtc:false, epoch:0, inbox:[],
    savedRound:0,
    ready(renderer){
      if(renderer!=='slate') {
        // A service worker from an earlier release may still have the old game.
        queueMicrotask(()=>stop('Reload to update the Unreal build.'));
        return false;
      }
      // ADuoFlight::Activate calls this from the Shipping build after Unreal
      // has painted its own viewport. Wait for the engine loader to uncover it.
      if(engine.contentDocument?.getElementById('cover')?.getClientRects().length) return false;
      if(!room.booted) {
        room.booted=true;
        clearTimeout(bootTimeout);
        el('boot').hidden=true;
        show('runtime','Slate / WebGPU');
        el('build').hidden=false;
        if(!room.paired) waitingNote();
      }
      if(!room.paired || (room.rtc && !allowed)) return false;
      if(!room.loaded) {
        message('Your engine is ready. Waiting for the other player…');
        room.loaded=web.sendText(socket,JSON.stringify({loaded:true,epoch:room.epoch}));
      }
      return room.started;
    },
    failed(){ stalled(); },
    write(data) {
      if(!room.paired || !socket || !data.length || data.length>65536) return false;
      const bytes=new Uint8Array(4+data.length);
      new DataView(bytes.buffer).setUint32(0,room.epoch);
      bytes.set(data,4);
      return web.send(socket,bytes);
    },
    frame(checkpoint,reply,rx,tx,stamp,first,second) {
      received+=Math.max(0,rx-inTotal); sent+=Math.max(0,tx-outTotal);
      inTotal=rx; outTotal=tx;
      if(updateLink(stamp,reply) && room.savedRound!==checkpoint) {
        room.savedRound=checkpoint;
        // The visible scoreboard is drawn by Slate. Mirror it for screen readers.
        el('score').textContent='Gold '+first+', cyan '+second;
      }
      return Math.floor(performance.now());
    }
  };
  window.duoFlight=child=>engine && engine.contentWindow===child ? room : null;
  // Keep the room intact through admission, play and transport switches.
  addEventListener('varest:before-update', event=>{
    if(room.paired) event.preventDefault();
  });
  function loadingProgress() {
    // Mirror the engine loader, including the first-tap gate on iOS. Its
    // download counter reports unpacked bytes, unlike the site's transfer size.
    const doc=engine.contentDocument;
    const label=doc?.getElementById('progress-text')?.textContent;
    const percent=doc?.getElementById('progressbar')?.getAttribute('aria-valuenow');
    if(doc?.getElementById('error')?.getClientRects().length) {
      stop(doc.getElementById('error-title').textContent+' Try Quick play.');
      return;
    }
    if(label) show('phase',/\bMB\b/.test(label)?'Loading game files…':label);
    if(percent) el('progress').value=Number(percent);
  }
  function startEngine() {
    if(engine) return;
    message('');
    show('phase','Loading the Unreal game…');
    el('progress').removeAttribute('value');
    el('boot').hidden=false;
    bootTimeout=setTimeout(()=>stop('Unreal could not start. Reload or choose Quick play.'),90000);
    engine=document.createElement('iframe');
    engine.title='Signal Chase in Unreal Engine 5.9. Click, drag or use the arrow keys to steer.';
    const field=el('field');
    // Keep live WebGPU targets stable and aligned to eight pixels. The
    // complete 3:2 arena uses one scale for both axes, including touch input.
    const frame=engine;
    frame.width=field.clientWidth<540 ? 1056 : 1536;
    frame.height=frame.width*2/3;
    const fit=width=>{frame.style.transform='scale('+width/frame.width+')';};
    fit(field.getBoundingClientRect().width);
    resizeEngine=new ResizeObserver(([entry])=>fit(entry.contentRect.width));
    resizeEngine.observe(field);
    engine.allow='cross-origin-isolated; fullscreen; autoplay';
    engine.src='../game.html?v=6cbc90924b6f1745645a';
    field.prepend(engine);
  }
  function reset(keepEngine=false) {
    if(peer) web.close(peer);
    peer=0; direct=false;
    if(!keepEngine) {
      clearTimeout(bootTimeout);
      resizeEngine?.disconnect();
      engine?.remove(); engine=null;
      room.booted=false;
      el('build').hidden=el('boot').hidden=true;
    }
    room.inbox.length=0;
    room.loaded=room.started=false;
    lastReceive=lastSend=echo=ack=inTotal=outTotal=received=sent=0;
    started=sampled=performance.now();
    historyMs.length=0; plot();
    document.body.classList.remove('active');
    for(const id of ['tx','rx','ping']) show(id,'—');
    show('txu','B/s'); show('rxu','B/s');
    if(!room.paired && unreal) {
      room.savedRound=0;
      show('score','Gold 0, cyan 0');
    }
    arena?.reset(room.host,room.paired);
    el('consent').hidden=true;
  }
  function stop(reason) {
    if(socket) web.close(socket);
    socket=0;
    room.paired=false; room.host=true;
    reset();
    el('match').hidden=el('invite').hidden=true;
    show('live','Offline'); show('seats','Disconnected');
    show('note',reason);
    el('retry').hidden=false;
    lockSwitch(true);
    message(reason);
  }
  function stalled() {
    started=0;
    for(const id of ['tx','rx','ping']) show(id,'—');
    historyMs.length=0; plot();
    arena?.reset(room.host,true);
    show('live','No signal');
    if(room.booted) show('runtime','Slate / WebGPU');
    document.body.classList.remove('active');
    lastReceive=0;
    message(room.rtc?'No direct route. Try WebSocket.':'No updates from peer. Reconnect to try again.');
    el('retry').hidden=false;
  }
  el('retry').onclick=()=>location.reload();
  function change(rtc) {
    if(!socket || room.rtc===rtc) return;
    if(rtc) allowed=true;
    web.sendText(socket,JSON.stringify({rtc,epoch:room.epoch}));
  }
  el('fallback').onclick=el('ws').onclick=()=>change(false);
  el('rtc').onclick=()=>{ if(!el('consent').hidden) accept(); else change(true); };
  // An invite alone may not opt a stranger into a direct connection.
  let allowed=false;
  // The other tab on the same device can share a click without storing room keys.
  const tabs=globalThis.BroadcastChannel && new BroadcastChannel('duo.'+key);
  if(tabs) tabs.onmessage=({data})=>{
    if(data==='check' && allowed) tabs.postMessage('allow');
    if(data==='allow' && !el('consent').hidden) accept();
  };

  function accept() {
    allowed=true;
    el('consent').hidden=true;
    begin();
  }
  el('accept').onclick=accept;
  function waitingNote() {
    show('note',room.rtc ?
      'Share the link with someone you trust. WebRTC connects directly and can reveal your IP address.' :
      'Send the room link to another device. WebSocket routes game packets through the server.');
  }
  function lockSwitch(locked) {
    el('fallback').disabled=el('ws').disabled=el('rtc').disabled=locked;
  }
  function sync(state) {
    // The waiting world has no NetDriver yet. Both route selection and
    // admission can reuse it without disturbing free flight.
    const keepEngine=unreal && !room.paired;
    Object.assign(room,state);
    reset(keepEngine);
    const {host,paired,rtc}=room;
    el('invite').hidden=paired;
    el('match').hidden=!paired;
    if(!rtc) allowed=false;
    el('ws').setAttribute('aria-pressed',String(!rtc));
    el('rtc').setAttribute('aria-pressed',String(rtc));
    el('route').classList.toggle('direct',rtc);
    el('retry').hidden=true;
    lockSwitch(paired);
    show('seats',paired ? '2 / 2 players' : '1 / 2 players');
    show('live',paired?'Linking':'Waiting');
    if(!paired) {
      dispatchEvent(new Event('varest:idle'));
      waitingNote();
      if(unreal) startEngine();
      message('');
      return;
    }
    if(rtc && !allowed) {
      started=0;
      message('');
      show('note','Your peer chose WebRTC. You can also use WebSocket to play through the server.');
      el('consent').hidden=false;
      tabs?.postMessage('check');
      return;
    }
    if(!rtc) show('note',unreal ?
      (host?'Your Unreal server replicates both ships and the score over WebSocket.':
        'Your Unreal client sends movement targets to the host over WebSocket.') :
      'Both players send game packets through the WebSocket server.');
    begin();
  }
  function begin() {
    started=performance.now();
    if(unreal) {
      if(room.rtc) show('note',room.host ?
        'Your Unreal server replicates ships and scores directly over WebRTC.' :
        'Your Unreal client sends movement targets directly to the host over WebRTC.');
      startEngine();
    } else if(room.rtc) {
      message('Waiting for a direct connection…');
      show('note','Game packets travel directly between players over a WebRTC DataChannel.');
      peer=web.connect('rtc','',{datagrams:true});
      if(!room.host) web.signal(peer,'start');
      else if(room.inbox.length) web.signal(peer,'offer',decode.decode(room.inbox.shift()));
    } else message('Waiting for the first update…');
  }

  function receive(data) {
    if(data.length!==16) return;
    const view=new DataView(data.buffer,data.byteOffset,data.byteLength);
    received+=16;
    const position=view.getUint32(0);
    if(position<1<<30 && updateLink(view.getUint32(8),view.getUint32(12)))
      arena.receive(position,view.getUint32(4));
  }
  function onRoom(event) {
    if(event.type==='open') {
      web.sendText(socket,JSON.stringify({join:key,rtc:false,ue:unreal}));
    } else if(event.type==='text') {
      const state=JSON.parse(decode.decode(event.data));
      if(state.start) {
        if(state.start===room.epoch && room.loaded) {
          room.started=true;
          started=performance.now();
          message('Connecting Unreal players…');
        }
      } else if(state.error) {
        stop(state.error==='full'?'Room full. Start a new room.':'Use the same engine as your friend.');
        el('retry').onclick=newRoom;
        show('retry','New room');
      } else sync(state);
    } else if(event.type==='message') {
      const bytes=event.data;
      if(!room.paired || bytes.length<5 || new DataView(bytes.buffer,bytes.byteOffset).getUint32(0)!==room.epoch) return;
      const payload=bytes.subarray(4);
      if(unreal || (room.rtc && !peer)) {
        if(room.inbox.length<128) room.inbox.push(payload);
        else stop('Packet queue full. Reconnect to try again.');
      } else if(room.rtc) web.signal(peer,room.host?'offer':'answer',decode.decode(payload));
      else receive(payload);
    } else stop('Room disconnected. Reconnect to try again.');
  }
  function pump() {
    if(!socket) return;
    let e;
    while(socket && (e=web.poll(socket))) onRoom(e);
    if(engine && !room.booted && performance.now()-lastProgress>200) {
      lastProgress=performance.now();
      loadingProgress();
    }
    if(!socket || !room.paired) return;
    const now=performance.now();
    if(el('ws').disabled && now-sampled>=510) lockSwitch(false);
    if(!el('consent').hidden) return;
    while(peer && (e=web.poll(peer))) {
      if(e.type==='offer'||e.type==='answer') room.write(e.data);
      else if(e.type==='message') receive(e.data);
      else if(e.type==='open') direct=true;
      else { direct=false; stalled(); }
    }
    if(!unreal && (!room.rtc || direct) && now-lastSend>=49) {
      const view=new DataView(new ArrayBuffer(16));
      [arena.packed(),arena.board,Math.floor(now),echo].forEach((value,i)=>view.setUint32(4*i,value));
      const data=new Uint8Array(view.buffer);
      if(room.rtc ? web.send(peer,data) : room.write(data)) sent+=16;
      lastSend=now;
    }
    if(now-sampled>=1000) {
      if(lastReceive) { rate('tx',sent,now-sampled); rate('rx',received,now-sampled); }
      sent=received=0;
      sampled=now;
    }
    if((lastReceive && now-lastReceive>6000) || (started && !lastReceive && now-started>(unreal?90000:16000))) stalled();
  }

  async function connect() {
    if(unreal) {
      const score=document.createElement('output');
      score.id='score';
      score.textContent='Gold 0, cyan 0';
      el('field').append(score);
      const adapter=await navigator.gpu?.requestAdapter().catch(()=>null);
      if(!adapter || !['bc','astc'].some(format=>adapter.features.has('texture-compression-'+format))) {
        stop('Unreal needs WebGPU with BC or ASTC textures. Choose Quick play.');
        return;
      }
      await navigator.serviceWorker.register('../sw.js?isolate=1',{updateViaCache:'none'});
      await navigator.serviceWorker.ready;
      if(!crossOriginIsolated) {
        if(sessionStorage.getItem('duo.reload')) throw Error();
        sessionStorage.setItem('duo.reload','1');
        location.reload();
        return;
      }
      sessionStorage.removeItem('duo.reload');
    } else {
      el('field').prepend(el('quick-field').content);
      arena=(await import('./arena.js?v=03c16553581abdb858b3')).default;
    }
    socket=web.connect('ws',endpoint);
    if(!socket) throw Error();
    setInterval(pump,10);
  }
  lockSwitch(true);
  addEventListener('pagehide',()=>{ tabs?.close(); if(socket) web.close(socket); if(peer) web.close(peer); });
  addEventListener('pageshow',event=>{ if(event.persisted) location.reload(); });
  connect().catch(()=>stop('Could not start. Reload or choose Quick play.'));
})();
