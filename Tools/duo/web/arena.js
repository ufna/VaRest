// The same controls, scoreboard and renderer drive both network implementations.
'use strict';
const arena = (() => {
  const canvas = document.querySelector('#field canvas'), c = canvas.getContext('2d');
  const sky = document.createElement('canvas'), bg = sky.getContext('2d');
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const gold = '#ffda29', aqua = '#61fcf3', ink = '#121326', tau = Math.PI * 2;
  const keys = new Set(), stars = [], sparks = [];
  let w, h, unit, tick = 0, board = 0, resetAt = 0, host = true, live = false;
  const me = {x:.23, y:.55}, other = {x:.77, y:.55}, aim = {...me};
  const bounds = (n, a, b) => Math.min(b, Math.max(a,n));
  function point(p, x, y) {
    p.x = bounds(x,.09,.91);
    p.y = bounds(y,.23,.84);
  }
  function steer(e) {
    const rect = canvas.getBoundingClientRect();
    point(aim, (e.clientX-rect.left)/rect.width, (e.clientY-rect.top)/rect.height);
  }
  canvas.onpointermove = e => { if (e.buttons) steer(e); };
  canvas.onpointerdown = e => { canvas.setPointerCapture(e.pointerId); steer(e); };
  addEventListener('keydown', e => {
    if (e.altKey || e.ctrlKey || e.metaKey || !/^(Arrow(Left|Right|Up|Down)|Key[WASD])$/.test(e.code)) return;
    e.preventDefault();
    keys.add(e.code);
  });
  addEventListener('keyup', e => keys.delete(e.code));
  addEventListener('blur', () => keys.clear());

  function ellipse(ctx,x,y,r,s,color,border,width=1,angle=0) {
    ctx.beginPath();
    ctx.ellipse(x,y,r,s,angle,0,tau);
    if (color) { ctx.fillStyle = color; ctx.fill(); }
    if (border) { ctx.strokeStyle = border; ctx.lineWidth = width; ctx.stroke(); }
  }
  function glow(ctx,x,y,r,color) {
    const g = ctx.createRadialGradient(x,y,0,x,y,r);
    g.addColorStop(0,color); g.addColorStop(1,color.slice(0,7)+'00');
    ctx.fillStyle = g; ctx.fillRect(x-r,y-r,2*r,2*r);
  }
  function path(ctx,d,fill,stroke,width=1) {
    const p = new Path2D(d);
    if (fill) { ctx.fillStyle=fill; ctx.fill(p); }
    if (stroke) { ctx.lineWidth=width; ctx.strokeStyle=stroke; ctx.stroke(p); }
  }
  const shine = 'M0 -1Q.1 -.1 1 0Q.1 .1 0 1Q-.1 .1 -1 0Q-.1 -.1 0 -1';
  function planet(x,y,r,tilt,light,dark) {
    bg.save(); bg.translate(x,y); bg.rotate(tilt); bg.scale(r,r);
    glow(bg,0,0,1.9,light+'42');
    for (const n of [1.52,1.72,1.96]) ellipse(bg,0,0,n,n*.21,null,light+'76',n===1.72?.11:.019);
    const g = bg.createRadialGradient(-.62,-.83,0,.03,.13,1.28);
    g.addColorStop(0,light); g.addColorStop(.62,dark); g.addColorStop(1,'#10173a');
    ellipse(bg,0,0,1,1,g,light+'88',.009);
    bg.save(); bg.clip();
    for (const y of [-.89,-.75,-.61,-.58,-.26,-.1,.38,.45,.57]) {
      ellipse(bg,0,y-.4,1.6,.47,null,light+'27',y===-.26?.1:.019);
    }
    bg.restore();
    for (const n of [1.53,1.72,1.96]) {
      bg.beginPath(); bg.ellipse(0,0,n,n*.21,0,0,Math.PI);
      bg.strokeStyle = light+'9c'; bg.lineWidth = n===1.72?.11:.018; bg.stroke();
    }
    bg.restore();
  }
  function resize() {
    w=canvas.clientWidth; h=canvas.clientHeight;
    if (!w || !h) return;
    unit = bounds(Math.min(w/690,h/430),.59,1.35);
    const d = Math.min(devicePixelRatio,2);
    canvas.width=sky.width=Math.round(w*d); canvas.height=sky.height=Math.round(h*d);
    c.scale(d,d); bg.scale(d,d);
    bg.fillStyle='#0a1230'; bg.fillRect(0,0,w,h);
    glow(bg,w*.26,h*.39,w*.56,'#302062');
    glow(bg,w*.87,h*.5,w*.57,'#103a62');
    glow(bg,w*.52,h*.99,w*.55,'#25225d');
    let seed=910;
    const random=()=> (seed=seed*16807%2147483647)/2147483647;
    stars.length=0;
    for (let i=0;i<640;i++) {
      const x=random()*w, y=random()*h;
      if (i<26) stars.push({x,y,r:2+random()*5});
      bg.globalAlpha=.16+random()*.72;
      ellipse(bg,x,y,random()*1.25,random()*1.2,i%3?'#afcafa':'#fff');
    }
    bg.globalAlpha=1;
    for (const n of [.43,.57,.72]) {
      bg.setLineDash(n===.57 ? [5,7] : []);
      ellipse(bg,w*.51,h*.54,w*n,h*n*.65,null,'#8dcfff30',1,-.38);
    }
    bg.setLineDash([]);
    planet(.864*w,.106*h,unit*84,-.35,'#65d6ff','#233561');
    planet(.049*w,.97*h,unit*105,.28,'#b388ff','#423277');
    glow(bg,w*.17,h*.21,24*unit,'#a8b7ff5f');
    ellipse(bg,w*.17,h*.21,8*unit,8*unit,'#938cfc');
    ellipse(bg,w*.17+unit*2,h*.21+unit*2,7*unit,7*unit,'#45388a');
  }
  new ResizeObserver(resize).observe(canvas);
  resize();

  function pilot(p, first, local, t) {
    const tint=first?gold:aqua, shell=first?'#ffab3a':'#44bfce';
    c.save(); c.translate(p.x*w,p.y*h+(reduced?0:Math.sin(t*3+(first?0:2))*3));
    c.scale(first?unit:-unit,unit);
    c.lineJoin='round'; c.lineCap='round';
    glow(c,0,5,85,tint+'49');
    for(let i=0;i<14;i++){
      const n=(t*26+i*9)%105;
      ellipse(c,-33-n,14+Math.sin(i*1.6)*8,4-n/28,1.5,tint+ (n>68?'55':'ba'));
    }
    ellipse(c,0,18,30,14,ink,tint,2);
    ellipse(c,0,30,15,3,tint);
    ellipse(c,0,12,43,12,shell,ink,3);
    ellipse(c,0,9,39,9,tint);
    ellipse(c,0,-5,31,31,'#245276','#d1fbff',2.4);
    path(c,'M-24 8Q-28 -1 -21 -10L-21 -26Q-20 -30 -9 -19Q0 -22 9 -19Q22 -30 22 -24L22 -10Q28 -2 23 8Q2 20 -24 8Z',first?'#ffa952':'#f3f5ff',ink,2.4);
    for(const side of [-1,1]){
      c.save();c.scale(side,1);
      path(c,'M14 -17L19 -22L19 -13Z','#f77780');
      path(c,'M4 -18L6 -11L9 -18',first?'#d26529':'#8fa6c3');
      path(c,'M21 0l8 -3M21 4l8 1',null,ink,1.6);
      c.restore();
    }
    ellipse(c,3,6,14,7,'#fff6d8');
    for(const x of [-7,13]){
      ellipse(c,x,-3,4,5,ink);
      ellipse(c,x+1,-5,1.4,1.4,'#fff');
      ellipse(c,x*1.5,3,3,1.8,'#ff838a');
    }
    path(c,'M1 1h5L3.5 4Z M3.5 4Q1 8 -2 5M3.5 4Q6 8 9 5',ink,ink,1.5);
    path(c,'M-27 -12Q-24 -22 -12 -30',null,'#ffffffaa',3);
    ellipse(c,0,17,42,7,tint,ink,2.5);
    for(const x of [-29,-15,0,15,29]) ellipse(c,x,17,3.8,3.3,'#fff',ink,1.5);
    if(local) path(c,'M-8 -55H8L0 -46Z',tint,ink,1.7);
    c.restore();
  }

  const targets=[[.5,.51],[.72,.31],[.34,.73],[.21,.36],[.81,.69],[.45,.29],[.59,.77],[.22,.58],[.62,.45],[.4,.6]];
  const target=()=>targets[(board>>>8)%targets.length];
  const winner=()=> (board&15)>=5 ? 1 : (board&240)>=80 ? 2 : 0;
  function setBoard(next) {
    if(next===board || next<0 || next>65535 || (next&15)>5 || (next&240)>80) return;
    if(live && !reduced) {
      const [x,y]=target();
      for(let i=0;i<22;i++) sparks.push({x:x*w,y:y*h,vx:Math.cos(i)*140,vy:Math.sin(i)*140,age:0});
      if(sparks.length>88) sparks.splice(0,sparks.length-88);
    }
    board=next;
    resetAt=winner()?performance.now()+2400:0;
    document.getElementById('s1').textContent=board&15;
    document.getElementById('s2').textContent=(board>>4)&15;
    status();
  }
  function status() {
    const win=winner();
    document.getElementById('round').textContent=!live?'Free flight':win?(win===(host?1:2)?'You win!':'Peer wins!'):'First to 5';
  }
  function simulate(now) {
    if(!live || !host) return;
    const next=(((board>>>8)+1)%256)<<8;
    if(resetAt) {
      if(now>=resetAt) setBoard(next);
      return;
    }
    const [x,y]=target();
    const distance=p=>Math.hypot((p.x-x)*1.5,p.y-y);
    const a=distance(me), b=distance(other);
    if(Math.min(a,b)<.078) setBoard(next+ (board&255) + (a<=b?1:16));
  }
  function draw(now) {
    const dt=bounds((now-tick)/1000,0,.06), t=reduced?0:now/1000;
    tick=now;
    const down=(a,b)=>Number(keys.has(a)||keys.has(b));
    if(keys.size) point(aim,me.x+dt*(down('ArrowRight','KeyD')-down('ArrowLeft','KeyA')),
        me.y+dt*1.45*(down('ArrowDown','KeyS')-down('ArrowUp','KeyW')));
    const ratio=Math.min(1,dt*1.55/Math.max(.001,Math.hypot(1.5*(aim.x-me.x),aim.y-me.y)));
    me.x+=(aim.x-me.x)*ratio; me.y+=(aim.y-me.y)*ratio;
    simulate(now);
    c.drawImage(sky,0,0,w,h);
    for(const s of stars) {
      c.save(); c.translate(s.x,s.y);c.scale(s.r,s.r);c.globalAlpha=.54+.38*Math.cos(t*2+s.x);
      path(c,shine,'#e1faff'); c.restore();
    }
    if(!winner()){
      const [x,y]=target();
      c.save(); c.translate(x*w,y*h); c.scale(unit,unit);
      glow(c,0,0,83,'#ffb521b3');
      ellipse(c,0,0,34,34,null,'#ffc8446c',1);
      c.save(); c.rotate(t*1.2); c.setLineDash([12,38]);
      ellipse(c,0,0,32,32,null,gold,2.2); c.restore();
      const r=24+Math.sin(t*4)*2;
      c.scale(r,r); path(c,shine,'#fffce1',gold,.13);
      c.restore();
    }
    for(let i=sparks.length-1;i>=0;i--){
      const s=sparks[i]; s.age+=dt;
      if(s.age>.55) {sparks.splice(i,1);continue;}
      s.x+=dt*s.vx; s.y+=dt*s.vy;
      ellipse(c,s.x,s.y,4-s.age*7,4-s.age*7,gold);
    }
    if(live) pilot(other,!host,false,t);
    pilot(me,host,true,t);
    requestAnimationFrame(draw);
  }
  requestAnimationFrame(draw);
  return {
    get board(){return board;},
    packed:()=> (Math.round(me.x*32767)<<15)|Math.round(me.y*32767),
    reset(first,paired){
      live=false;
      if(host!==first || !paired) {
        Object.assign(me,{x:first?.23:.77,y:.55}); Object.assign(aim,me);
        setBoard(0);
      }
      host=first;
      document.getElementById('p1').textContent=host?'You':'Peer';
      document.getElementById('p2').textContent=host?(paired?'Peer':'Player 2'):'You';
      status();
    },
    receive(p,score){
      if(p<0 || p>=1<<30) return;
      point(other,(p>>15)/32767,(p&32767)/32767);
      if(!live){live=true;status();}
      if(!host) setBoard(score);
      simulate(performance.now());
    }
  };
})();
