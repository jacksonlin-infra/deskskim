// SPDX-License-Identifier: GPL-2.0-only
// The DeskSkim website. No libraries, no tracking. The only outside request asks GitHub for the latest release.
(() => {
'use strict';
const $ = (s, r = document) => r.querySelector(s);
const $$ = (s, r = document) => [...r.querySelectorAll(s)];
const calm = matchMedia('(prefers-reduced-motion: reduce)').matches;
const rnd = (a, b) => a + Math.random() * (b - a);
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const sleep = ms => new Promise(done => setTimeout(done, ms));
const INDIGO = '#4636f0', GREEN = '#0fbf86', MINT = '#6ff0bb', CORAL = '#ff7a6b';

/* Language -------------------------------------------------------------- */
const T = {
  en: {
    typing: { win: 'Send the notes to everyone', mac: 'On my way, 5 min', oma: 'git push origin main' },
    here: 'Pointer is here', connected: 'Connected', alone: 'No shared edge',
    joined: n => `The pointer can reach all ${n} screens.`, apart: s => `The pointer cannot reach ${s} yet.`, list: ' or ',
    moveCard: n => `${n}. Drag it, or move it with the arrow keys.`,
    notes: 'Notes', draft: 'Draft', paste: 'Paste', clipText: 'Meeting moved to 3:30 pm', clipText2: 'Room 4, second floor', picture: 'Landscape picture',
    clipStart: 'Click any item to copy it.', copied: 'Copied. Now paste it on either computer.', pasted: 'Pasted. It works the other way too.',
    fileStart: 'Drag an icon to the other screen, or click it.', report: 'report.pdf', photos: 'photos', logo: 'logo.png',
    sending: n => `Receiving ${n}`, saved: n => `Saved ${n}`, sent: 'Delivered. Try sending one back.', zipped: 'Delivered. Folders arrive as a .zip file.',
    shotStart: 'Drag a box over the picture on the MacBook.', shotAct: 'Capture for me', shotDoc: 'Trip plan', shotEmpty: 'Your capture will be pasted here.', shotDone: 'Captured on the MacBook, pasted on Windows.',
    micStart: 'Simulated. This page does not use your microphone.', micOn: 'The MacBook hears the microphone on the Windows PC.', micAct: 'Turn it on', micStop: 'Turn it off', micApp: 'Dictation', micLabel: 'Share microphone',
    micText: 'Please book the small room for Thursday, and send everyone the new agenda before lunch.',
    phoneStart: 'Scan the code with the phone to begin.', phoneAct: 'Scan it', phone: 'Phone', scanTitle: 'Scan with your phone', camera: 'Camera', phoneOn: 'Connected. Click a file to send it across.', phoneSent: 'Delivered. Try sending one back.', online: 'Connected', fromPhone: 'On this phone', photoFile: 'photo.jpg',
    soundStart: 'Simulated, no sound plays here. Move the pointer onto the MacBook.', soundOn: 'The MacBook now plays through the Windows controller.', soundOff: 'Back on Windows, the MacBook goes quiet.', soundStick: 'Sound Stick is on. The MacBook keeps playing wherever the pointer is.', stickOn: 'Turn on Sound Stick', stickOff: 'Turn off Sound Stick', song: 'Lake weekend', hears: 'Playing MacBook', quiet: 'Speakers', goWin: 'Move the pointer to the Windows PC', goMac: 'Move the pointer to the MacBook',
    lockStart: 'Press the keys to lock both computers.', locked: 'Both computers are locked, and the screens go dark.', wakeStart: 'You are back. Press the other keys.', lit: 'Both screens are on, and still locked.', wakeLabel: 'Turn on all screens, Ctrl Alt P', unlock: 'Run it again', lockLabel: 'Lock all devices, Ctrl Alt L', lockApp: 'Slides', lockWord: 'Locked',
    pair: 'Codes match, approve', again: 'Pair again', compare: 'Compare the code', paired: 'Connected',
    shots: {
      'main-device': ['Drag screens to match your desk. The purple mark shows which computer Sound Stick keeps playing.', 'DeskSkim Devices page with four screens on a dotted board and Sound Stick turned on'],
      'main-sharing': ['Drop files on a device, and find recent transfers below.', 'DeskSkim Files page with connected devices, a phone, and recent transfers'],
      'phone-code': ['Scan this code with a phone on the same network to swap files in its browser.', 'DeskSkim window with a QR code for connecting a phone'],
      'main-shortcut': ['Set the shortcuts for locking, capturing, and opening the file window.', 'DeskSkim Shortcuts page'],
      'main-setting': ['Permissions, microphone, switching, and automation are all in Settings.', 'DeskSkim Settings page'],
      'slaver-device': ['Controllers on the same network show up by themselves. Pick one and compare the code.', 'DeskSkim Connect page on a controlled Mac'],
    },
    version: v => `Version ${v}. Free and open source. Install the matching package on each computer.`,
  },
  zh: {
    typing: { win: '会议纪要发给大家', mac: '马上到，五分钟', oma: 'git push origin main' },
    here: '键鼠在这里', connected: '已连接', alone: '没有相邻的边',
    joined: n => `指针能到达全部 ${n} 块屏幕。`, apart: s => `指针还到不了 ${s}。`, list: '、',
    moveCard: n => `${n}。可以拖动，也可以用方向键移动。`,
    notes: '记事本', draft: '草稿', paste: '粘贴', clipText: '会议改到下午 3:30', clipText2: '二楼 4 号会议室', picture: '风景图片',
    clipStart: '点任意一项，把它复制下来。', copied: '已复制。到任意一台电脑上粘贴。', pasted: '已粘贴。反过来也可以。',
    fileStart: '把图标拖到另一块屏幕，或者直接点它。', report: '报告.pdf', photos: '照片', logo: 'logo.png',
    sending: n => `正在接收 ${n}`, saved: n => `已保存 ${n}`, sent: '已送达。试试再发回去。', zipped: '已送达。文件夹会压缩成 .zip。',
    shotStart: '在 MacBook 的图片上拖出一个方框。', shotAct: '替我截一张', shotDoc: '出行计划', shotEmpty: '截图会粘贴到这里。', shotDone: '在 MacBook 上截图，粘贴到了 Windows。',
    micStart: '这里是模拟效果，网页不会使用你的麦克风。', micOn: 'MacBook 正在使用 Windows 电脑的麦克风。', micAct: '打开麦克风', micStop: '关闭麦克风', micApp: '听写', micLabel: '共享麦克风',
    micText: '请帮我订周四的小会议室，午饭前把新的议程发给大家。',
    phoneStart: '先用手机扫一下电脑上的二维码。', phoneAct: '扫码', phone: '手机', scanTitle: '用手机扫码传文件', camera: '相机', phoneOn: '已连接。点任意一个文件，把它传过去。', phoneSent: '已送达。试试再发回去。', online: '已连接', fromPhone: '这台手机上的文件', photoFile: '照片.jpg',
    soundStart: '这里是模拟效果，不会发出声音。把鼠标移到 MacBook 上。', soundOn: 'MacBook 的声音正从 Windows 主控播放。', soundOff: '鼠标回到 Windows，MacBook 的声音就停了。', soundStick: 'Sound Stick 已打开。鼠标在哪，都一直播放 MacBook。', stickOn: '打开 Sound Stick', stickOff: '关闭 Sound Stick', song: '湖边的周末', hears: '正在播放 MacBook', quiet: '扬声器', goWin: '把鼠标移到 Windows 电脑', goMac: '把鼠标移到 MacBook',
    lockStart: '按下这组快捷键，两台电脑一起锁屏。', locked: '两台电脑都已锁屏，屏幕也熄了。', wakeStart: '你回来了，按另一组快捷键。', lit: '两块屏幕都亮了，仍然是锁定状态。', wakeLabel: '点亮全部屏幕，Ctrl Alt P', unlock: '再试一次', lockLabel: '锁定全部设备，Ctrl Alt L', lockApp: '幻灯片', lockWord: '已锁定',
    pair: '配对码一致，允许连接', again: '重新配对', compare: '请核对配对码', paired: '已连接',
    shots: {
      'main-device': ['拖动屏幕，摆成桌上的样子。紫色标记的那台打开了 Sound Stick，会一直播放。', 'DeskSkim 设备页，四块屏幕排在点阵画布上，其中一台打开了 Sound Stick'],
      'main-sharing': ['把文件拖到设备上发送，下方是最近的传输。', 'DeskSkim 文件页，在线设备、手机和最近的文件'],
      'phone-code': ['用同一个网络里的手机扫码，就能在浏览器里收发文件。', 'DeskSkim 的手机扫码窗口'],
      'main-shortcut': ['设置锁屏、截图和打开文件窗口的快捷键。', 'DeskSkim 快捷操作页'],
      'main-setting': ['权限、麦克风、切换和自动化都在设置里。', 'DeskSkim 设置页'],
      'slaver-device': ['同一个网络里的主控会自己列出来，选一台，核对配对码。', 'Mac 被控端的连接页'],
    },
    version: v => `当前版本 ${v}，免费开源。每台电脑装对应的安装包。`,
  },
};
const store = { get() { try { return localStorage.getItem('lang'); } catch { return null; } }, set(v) { try { localStorage.setItem('lang', v); } catch { /* private mode */ } } };
const wanted = new URLSearchParams(location.search).get('lang') || store.get() || navigator.language || 'en';
let lang = wanted.toLowerCase().startsWith('zh') ? 'zh' : 'en', t = T[lang], version = '';
const onLang = [];
const titles = { en: document.title, zh: 'DeskSkim：一套键鼠，控制桌上所有电脑' };
function setLang(next) {
  lang = next; t = T[lang];
  document.documentElement.lang = lang === 'zh' ? 'zh-CN' : 'en';
  document.title = titles[lang];
  // The translations are part of this page's own HTML, so innerHTML only ever receives text written here.
  for (const el of $$('[data-zh]')) { el.dataset.en ??= el.innerHTML; el.innerHTML = el.dataset[lang]; }
  const stage = $('#stage'); stage.dataset.en ??= stage.getAttribute('aria-label');
  stage.setAttribute('aria-label', lang === 'zh' ? stage.dataset.zhLabel : stage.dataset.en);
  const button = $('#lang'); button.textContent = lang === 'zh' ? 'English' : '中文'; button.lang = lang === 'zh' ? 'en' : 'zh-CN';
  for (const run of onLang) run();
}
$('#lang').onclick = () => { setLang(lang === 'zh' ? 'en' : 'zh'); store.set(lang); };

/* Particles ------------------------------------------------------------- */
class Fx {
  constructor(canvas) {
    this.c = canvas; this.g = canvas.getContext('2d'); this.p = [];
    this.ro = new ResizeObserver(() => this.size()); this.ro.observe(canvas); this.size();
  }
  size() {
    const d = Math.min(devicePixelRatio || 1, 2);
    this.w = this.c.clientWidth; this.h = this.c.clientHeight;
    this.c.width = this.w * d; this.c.height = this.h * d; this.g.setTransform(d, 0, 0, d, 0, 0);
  }
  add(p) {
    if (calm || this.p.length > 2600) return;
    this.p.push({ age: 0, wait: 0, size: 3, ...p });
    if (!this.on) { this.on = true; this.last = performance.now(); requestAnimationFrame(n => this.tick(n)); }
  }
  tick(now) {
    const dt = Math.min(now - this.last, 40), g = this.g; this.last = now;
    g.clearRect(0, 0, this.w, this.h);
    this.p = this.p.filter(p => {
      if (p.wait > 0) { p.wait -= dt; if (!p.hold) return true; }
      else p.age += dt;
      const k = p.age / p.life;
      if (k >= 1) return false;
      let x, y, a = 1, s = p.size;
      if (p.to) { // Travels along a curve and lands exactly on its target.
        const e = k * k * (3 - 2 * k), q = 1 - e;
        x = q * q * p.x + 2 * q * e * p.mx + e * e * p.to[0]; y = q * q * p.y + 2 * q * e * p.my + e * e * p.to[1];
        if (p.fade) a = Math.min(1, k * 6, (1 - k) * 6);
        if (p.s2) s += (p.s2 - s) * e;
      } else if (p.ring) {
        g.globalAlpha = (1 - k) * .8; g.strokeStyle = p.color; g.lineWidth = 3 * (1 - k) + .5;
        g.beginPath(); g.arc(p.x, p.y, 6 + p.ring * (1 - (1 - k) ** 3), 0, 7); g.stroke(); return true;
      } else {
        const drag = .985 ** (dt / 4); p.vx *= drag; p.vy = p.vy * drag + dt * .00025; p.x += p.vx * dt; p.y += p.vy * dt;
        x = p.x; y = p.y; a = 1 - k * k; s *= 1 - k * .5;
      }
      g.globalAlpha = a; g.fillStyle = p.color;
      if (p.square) g.fillRect(x - s / 2, y - s / 2, s, s); else { g.beginPath(); g.arc(x, y, s / 2, 0, 7); g.fill(); }
      return true;
    });
    g.globalAlpha = 1;
    if (this.p.length) requestAnimationFrame(n => this.tick(n)); else { this.on = false; g.clearRect(0, 0, this.w, this.h); }
  }
  burst(x, y, angle = 0, n = 46, spread = 1.1, colors = [INDIGO, GREEN, MINT, '#fff']) {
    this.add({ x, y, ring: 46, life: 620, color: GREEN });
    for (let i = 0; i < n; i++) {
      const a = angle + rnd(-spread, spread), v = rnd(.06, .5);
      this.add({ x, y, vx: Math.cos(a) * v, vy: Math.sin(a) * v, life: rnd(450, 1150), size: rnd(2.5, 7), color: colors[i % colors.length] });
    }
  }
  box(el) { const a = el.getBoundingClientRect(), b = this.c.getBoundingClientRect(); return { x: a.left - b.left, y: a.top - b.top, w: a.width, h: a.height }; }
  // Break a drawing into its own pixels and rebuild it somewhere else.
  async fly(dots, from, to) {
    if (calm) return;
    const lift = Math.min(150, 40 + Math.hypot(to.x - from.x, to.y - from.y) * .22);
    for (const d of dots) {
      const x = from.x + d.x * from.w, y = from.y + d.y * from.h, end = [to.x + d.x * to.w, to.y + d.y * to.h];
      this.add({ x, y, to: end, mx: (x + end[0]) / 2 + rnd(-70, 70), my: Math.min(y, end[1]) - lift + rnd(-60, 60), wait: d.x * 260 + rnd(0, 160), hold: true, life: rnd(620, 900), color: d.c, size: d.s * from.w, s2: d.s * to.w, square: true });
    }
    await sleep(1180);
  }
}
// Turn a canvas into coloured squares, with positions and sizes between 0 and 1.
function dotsOf(canvas, columns = 36) {
  const w = columns, h = Math.max(1, Math.round(columns * canvas.height / canvas.width)), c = Object.assign(document.createElement('canvas'), { width: w, height: h }), g = c.getContext('2d');
  g.drawImage(canvas, 0, 0, w, h);
  const d = g.getImageData(0, 0, w, h).data, out = [];
  for (let i = 0; i < w * h; i++) if (d[i * 4 + 3] > 70) out.push({ x: (i % w + .5) / w, y: (Math.floor(i / w) + .5) / h, s: 1.05 / w, c: `rgb(${d[i * 4]},${d[i * 4 + 1]},${d[i * 4 + 2]})` });
  return out;
}
function textDots(text, color = INDIGO) {
  const c = Object.assign(document.createElement('canvas'), { width: 420, height: 60 }), g = c.getContext('2d');
  g.fillStyle = color; g.font = '700 32px system-ui, sans-serif'; g.textBaseline = 'middle'; g.fillText(text, 16, 30, 390);
  return dotsOf(c, 92);
}
const seen = (el, run, margin = '0px') => { const io = new IntersectionObserver(list => run(list.at(-1).isIntersecting), { rootMargin: margin }); io.observe(el); };

/* Hero ------------------------------------------------------------------ */
{
  const hero = $('.hero'), stage = $('#stage'), cursor = $('#cursor'), mouse = $('#mouse'), kb = $('#kb'), fx = new Fx($('.hero .fx'));
  const back = $('.dots'), bg = back.getContext('2d');
  const pcs = $$('.pc').map(el => ({ id: el.dataset.pc, el, scr: $('.scr', el), out: $('.typed', el), text: '' }));
  const byId = id => pcs.find(p => p.id === id);
  const rows = ['1234567890-=', 'qwertyuiop[]', "asdfghjkl;'", 'zxcvbnm,./'];
  kb.innerHTML = rows.map((r, i) => `<div>${i > 1 ? '<i class="w"></i>' : ''}${[...r].map(k => `<i data-k="${k === '"' ? '' : k}"></i>`).join('')}${i > 1 ? '<i class="w"></i>' : ''}</div>`).join('') + '<div><i></i><i></i><i class="sp" data-k=" "></i><i></i><i></i></div>';

  let active = byId('win'), pos = { x: 0, y: 0 }, raw = { x: 0, y: 0 }, dots = [], ripples = [], W = 0, H = 0, deskTop = 0, visible = true, running = false;
  function measure() {
    const b = hero.getBoundingClientRect(), rel = pos.w ? { x: (pos.x - active.r.x) / active.r.w, y: (pos.y - active.r.y) / active.r.h } : { x: .62, y: .62 };
    W = b.width; H = b.height;
    for (const p of pcs) { const r = p.scr.getBoundingClientRect(); p.r = { x: r.left - b.left, y: r.top - b.top, w: r.width, h: r.height }; }
    const foot = $('.windows .neck').getBoundingClientRect(), narrow = !kb.offsetWidth;
    deskTop = narrow ? $('.omarchy .foot').getBoundingClientRect().bottom - b.top - 8 : foot.bottom - b.top - 18;
    hero.style.setProperty('--desk', H - deskTop + 'px');
    const d = Math.min(devicePixelRatio || 1, 2); back.width = W * d; back.height = H * d; bg.setTransform(d, 0, 0, d, 0, 0);
    dots = []; const gap = W < 700 ? 22 : 27, text = $$('.pitch h1, .pitch p').map(el => fx.box(el));
    const clear = (x, y) => text.every(r => x < r.x - 8 || x > r.x + r.w + 8 || y < r.y - 4 || y > r.y + r.h + 4);
    for (let y = gap / 2; y < deskTop; y += gap) for (let x = gap / 2; x < W; x += gap) if (clear(x, y)) dots.push({ x, y, dx: 0, dy: 0, vx: 0, vy: 0 });
    pos = { x: active.r.x + rel.x * active.r.w, y: active.r.y + rel.y * active.r.h, w: 1 }; raw = { x: pos.x, y: pos.y };
    place(); paint(0);
  }
  const inside = (p, x, y, pad = 7) => ({ x: clamp(x, p.r.x + pad, p.r.x + p.r.w - pad), y: clamp(y, p.r.y + pad, p.r.y + p.r.h - pad) });
  const away = (p, x, y) => { const q = inside(p, x, y, 0); return Math.hypot(q.x - x, q.y - y); };
  const nearest = (x, y) => pcs.reduce((a, p) => away(p, x, y) < away(a, x, y) ? p : a);
  function place() {
    cursor.style.transform = `translate(${pos.x}px,${pos.y}px)`;
    mouse.style.transform = `translate(${clamp((pos.x - W / 2) / W, -.5, .5) * 5}em,${clamp((pos.y - deskTop / 2) / H, -.3, .3) * 3}em)`;
  }
  function moveTo(x, y) {
    const next = nearest(x, y), was = pos;
    pos = { ...inside(next, x, y), w: 1 };
    if (next !== active) {
      active.el.classList.remove('on'); next.el.classList.add('on'); active = next;
      const a = Math.atan2(pos.y - was.y, pos.x - was.x);
      fx.burst(pos.x, pos.y, a); ripples.push({ x: pos.x, y: pos.y, age: 0 });
      for (let i = 0; i < 26; i++) fx.add({ x: was.x, y: was.y + rnd(-16, 16), to: [pos.x, pos.y + rnd(-6, 6)], mx: (was.x + pos.x) / 2, my: (was.y + pos.y) / 2 + rnd(-30, 30), life: rnd(160, 420), size: rnd(2, 5), color: i % 2 ? GREEN : INDIGO, fade: true });
    }
    place();
  }
  function home() {
    const p = byId('win'), from = { ...pos };
    raw = { x: p.r.x + p.r.w / 2, y: p.r.y + p.r.h * .55 };
    for (let i = 0; i < 40; i++) fx.add({ x: from.x, y: from.y, to: [raw.x, raw.y], mx: (from.x + raw.x) / 2 + rnd(-60, 60), my: Math.min(from.y, raw.y) - rnd(20, 130), life: rnd(250, 600), size: rnd(2, 6), color: i % 2 ? GREEN : INDIGO, fade: true });
    moveTo(raw.x, raw.y); fx.burst(raw.x, raw.y, 0, 50, 3.2); ripples.push({ ...raw, age: 0 });
  }
  function type(key) {
    if (key === 'Backspace') active.text = [...active.text].slice(0, -1).join('');
    else if (key === 'Enter') active.text = '';
    else active.text = [...active.text + key].slice(active.id === 'win' ? -24 : -20).join('');
    active.out.textContent = active.text;
    const low = key.toLowerCase(), all = $$('i', kb), el = all.find(i => i.dataset.k === low) || all[Math.floor(rnd(0, all.length))];
    el.classList.add('hit'); setTimeout(() => el.classList.remove('hit'), 130);
    if (kb.offsetWidth) { const b = fx.box(el); for (let i = 0; i < 5; i++) stream(b.x + b.w / 2, b.y, 4.5); }
  }
  // Input travels from the keyboard on the desk to whichever computer is active.
  function stream(x, y, size) {
    const r = active.r, to = [r.x + r.w * rnd(.3, .7), r.y + r.h - 4];
    fx.add({ x, y, to, mx: (x + to[0]) / 2 + rnd(-30, 30), my: Math.max(y, to[1]) - Math.abs(x - to[0]) * .12 - rnd(0, 36), life: rnd(700, 1200), size, color: Math.random() < .5 ? INDIGO : GREEN, fade: true });
  }

  // Plays by itself until someone takes the mouse.
  let user = 0, step = 0, clock = 0, start = null;
  const script = () => [
    { go: ['win', .36, .56], ms: 1100 }, { say: 'win' }, { wait: 700 },
    { go: ['oma', .66, .34], ms: 1500 }, { say: 'oma' }, { wait: 800 },
    { home: 1 }, { wait: 900 },
    { go: ['mac', .62, .48], ms: 1500 }, { say: 'mac' }, { wait: 1300 },
  ];
  function auto(dt) {
    const s = script()[step]; clock += dt; let done = false;
    if (s.go) {
      const r = byId(s.go[0]).r; start ??= { ...pos };
      const k = Math.min(1, clock / s.ms), e = k < .5 ? 2 * k * k : 1 - (2 - 2 * k) ** 2 / 2;
      moveTo(start.x + (r.x + r.w * s.go[1] - start.x) * e, start.y + (r.y + r.h * s.go[2] - start.y) * e - Math.sin(k * 3.14) * 14); done = k === 1;
    } else if (s.say) {
      const p = byId(s.say), full = [...t.typing[s.say]];
      if (start === null) { start = 0; p.text = ''; p.out.textContent = ''; }
      if (p !== active) done = true;
      else if (clock > 75) { clock = 0; if (start < full.length) type(full[start++]); else done = true; }
    } else if (s.home) { home(); done = true; } else done = clock >= s.wait;
    if (done) { step = (step + 1) % script().length; clock = 0; start = null; }
  }

  const free = () => performance.now() - user > 5000 && !stage.matches(':focus-within');
  let last = null, turns = [];
  stage.addEventListener('pointermove', e => {
    if (e.pointerType !== 'mouse') return;
    const b = hero.getBoundingClientRect(), x = e.clientX - b.left, y = e.clientY - b.top, now = performance.now();
    if (!last) raw = { x, y }; else raw = { x: raw.x + x - last.x, y: raw.y + y - last.y };
    const dx = last ? x - last.x : 0; user = now;
    last = { x, y };
    if (dx) { // A quick shake from side to side returns to the controller.
      const dir = Math.sign(dx), end = turns.at(-1);
      if (end && end.dir === dir) end.len += Math.abs(dx); else turns.push({ dir, len: Math.abs(dx), at: now });
      turns = turns.filter(v => now - v.at < 700);
      if (turns.filter(v => v.len > 24).length >= 5) { turns = []; home(); return; }
    }
    const near = away(nearest(raw.x, raw.y), raw.x, raw.y) < Math.max(36, W * .04);
    stage.classList.toggle('drive', near);
    if (near) moveTo(raw.x, raw.y);
  });
  stage.addEventListener('pointerleave', () => { last = null; turns = []; stage.classList.remove('drive'); });
  stage.addEventListener('click', e => {
    user = performance.now(); const b = hero.getBoundingClientRect(), hit = e.target.closest('.pc');
    if (e.pointerType !== 'mouse' && hit) { const x = e.clientX - b.left, y = e.clientY - b.top; raw = { x, y }; moveTo(x, y); }
    fx.burst(pos.x, pos.y, 0, 14, 3.2); ripples.push({ x: pos.x, y: pos.y, age: 0 });
  });
  stage.addEventListener('keydown', e => {
    if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing) return;
    const jump = { ArrowLeft: 'mac', ArrowRight: 'oma', ArrowUp: 'win', ArrowDown: 'win' }[e.key];
    if (jump) { const r = byId(jump).r; raw = { x: r.x + r.w / 2, y: r.y + r.h / 2 }; moveTo(raw.x, raw.y); }
    else if (e.key === 'Escape') stage.blur();
    else if (e.key.length === 1 || e.key === 'Backspace' || e.key === 'Enter') { if (user < stage.began || !stage.began) { stage.began = performance.now(); active.text = ''; } type(e.key); }
    else return;
    user = performance.now(); e.preventDefault();
  });
  stage.addEventListener('blur', () => { stage.began = 0; });

  function paint(dt) {
    bg.clearRect(0, 0, W, H);
    for (const r of ripples) r.age += dt; ripples = ripples.filter(r => r.age < 1500);
    const f = Math.min(dt, 34) / 16.7, lit = [];
    bg.fillStyle = '#86b6ea'; bg.beginPath();
    for (const d of dots) {
      if (dt) {
        const ax = d.x - pos.x, ay = d.y - pos.y, q = ax * ax + ay * ay;
        if (q < 22500) { const l = Math.sqrt(q) || 1, k = (1 - l / 150) * 1.1 * f; d.vx += ax / l * k; d.vy += ay / l * k; }
        for (const r of ripples) { const rx = d.x - r.x, ry = d.y - r.y, l = Math.hypot(rx, ry) || 1, off = Math.abs(l - r.age * .55); if (off < 46) { const k = (1 - off / 46) * (1 - r.age / 1500) * 1.7 * f; d.vx += rx / l * k; d.vy += ry / l * k; } }
        d.vx = (d.vx - d.dx * .05 * f) * .88 ** f; d.vy = (d.vy - d.dy * .05 * f) * .88 ** f; d.dx += d.vx * f; d.dy += d.vy * f;
      }
      const m = Math.abs(d.dx) + Math.abs(d.dy);
      if (m > 1.2) lit.push([d, m]); else bg.rect(d.x - 1.3, d.y - 1.3, 2.6, 2.6);
    }
    bg.fill();
    for (const [d, m] of lit) { const k = Math.min(1, m / 13); bg.fillStyle = k > .45 ? INDIGO : '#5f86f2'; bg.globalAlpha = .55 + k * .45; bg.beginPath(); bg.arc(d.x + d.dx, d.y + d.dy, 1.5 + k * 2.4, 0, 7); bg.fill(); }
    bg.globalAlpha = 1;
  }
  let then = 0, owed = 0;
  function loop(now) {
    if (!visible || document.hidden) { running = false; return; }
    const dt = Math.min(now - then, 50); then = now;
    if (free()) auto(dt);
    owed += dt;
    if (owed > 60) { owed = 0; const src = kb.offsetWidth ? kb : $('.windows .foot'), b = fx.box(src); stream(b.x + b.w * rnd(.15, .85), b.y + 4, rnd(2.5, 4.5)); }
    paint(dt); requestAnimationFrame(loop);
  }
  const go = () => { if (!calm && !running && visible && !document.hidden) { running = true; then = performance.now(); requestAnimationFrame(loop); } };
  const ro = new ResizeObserver(measure); ro.observe(hero); ro.observe(stage);
  measure(); seen(hero, v => { visible = v; go(); }); document.addEventListener('visibilitychange', go);
  const fill = () => { for (const p of pcs) { p.text = t.typing[p.id]; p.out.textContent = p.text; } step = 0; clock = 0; start = null; };
  onLang.push(fill);
  const nav = $('.nav'); addEventListener('scroll', () => nav.classList.toggle('stuck', scrollY > 20), { passive: true });
}

/* Screen layout --------------------------------------------------------- */
{
  const board = $('#board'), fx = new Fx($('.fx', board)), small = matchMedia('(max-width: 640px)');
  const names = { win: ['Work PC', 'Windows'], mac: ['MacBook', 'macOS'], mini: ['Mac mini', 'macOS'], oma: ['Omarchy', 'Linux'], ubu: ['Ubuntu', 'Linux'] };
  const spots = { wide: { win: [2, 1], mac: [1, 1], mini: [3, 1], oma: [2, 0], ubu: [4, 2] }, small: { win: [1, 1], mac: [0, 1], mini: [2, 1], oma: [1, 0], ubu: [0, 3] } };
  let cols, rowsN, at, here = 'win', before = null;
  const cards = {};
  for (const id in names) {
    const el = cards[id] = document.createElement('button'); el.type = 'button'; el.className = 'card';
    el.innerHTML = `<span><b>${names[id][0]}</b><small>${names[id][1]}</small><em></em></span>`; board.append(el);
    let grab = null;
    el.onpointerdown = e => { if (e.button) return; grab = { x: e.clientX, y: e.clientY, l: el.offsetLeft, t: el.offsetTop }; el.setPointerCapture(e.pointerId); };
    el.onpointermove = e => {
      if (!grab) return;
      if (!el.classList.contains('drag')) { if (Math.hypot(e.clientX - grab.x, e.clientY - grab.y) < 5) return; el.classList.add('drag'); }
      el.style.left = clamp(grab.l + e.clientX - grab.x, 0, board.clientWidth - el.offsetWidth) + 'px'; el.style.top = clamp(grab.t + e.clientY - grab.y, 0, board.clientHeight - el.offsetHeight) + 'px';
      const c = cell(el), s = $('.slot', board) || board.appendChild(Object.assign(document.createElement('div'), { className: 'slot' }));
      s.style.cssText = `left:calc(${c[0] * 100 / cols}% + 9px);top:calc(${c[1] * 100 / rowsN}% + 9px);width:calc(${100 / cols}% - 18px);height:calc(${100 / rowsN}% - 18px)`;
    };
    el.onpointerup = el.onpointercancel = () => { if (!grab) return; grab = null; if (el.classList.contains('drag')) put(id, cell(el)); el.classList.remove('drag'); el.style.left = el.style.top = ''; $('.slot', board)?.remove(); };
    el.onkeydown = e => { const d = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[e.key]; if (d) { e.preventDefault(); put(id, [clamp(at[id][0] + d[0], 0, cols - 1), clamp(at[id][1] + d[1], 0, rowsN - 1)]); } };
  }
  const pointer = $('#cursor').cloneNode(true); pointer.removeAttribute('id'); board.append(pointer);
  const cell = el => [clamp(Math.round(el.offsetLeft / board.clientWidth * cols), 0, cols - 1), clamp(Math.round(el.offsetTop / board.clientHeight * rowsN), 0, rowsN - 1)];
  function put(id, spot) { // Dropping on an occupied place swaps the two screens.
    const other = Object.keys(at).find(k => k !== id && at[k][0] === spot[0] && at[k][1] === spot[1]);
    if (other) at[other] = at[id];
    at[id] = spot; draw();
    const b = fx.box(board); if (near(id).length) fx.burst((spot[0] + .5) * b.w / cols, (spot[1] + .5) * b.h / rowsN, 0, 34, 3.2);
  }
  const near = id => Object.keys(at).filter(k => Math.abs(at[k][0] - at[id][0]) + Math.abs(at[k][1] - at[id][1]) === 1);
  function reach() { const got = new Set(['win']); for (const id of got) for (const n of near(id)) got.add(n); return got; }
  const centre = id => [(at[id][0] + .5) * board.clientWidth / cols, (at[id][1] + .55) * board.clientHeight / rowsN];
  function aim() { const [x, y] = centre(here); pointer.style.transform = `translate(${x + board.clientWidth / cols * .16}px,${y}px)`; }
  function draw() {
    const got = reach(); if (!got.has(here)) here = 'win';
    $$('.edge', board).forEach(e => e.remove());
    for (const id in cards) {
      const el = cards[id], on = got.has(id); el.style.setProperty('--x', at[id][0]); el.style.setProperty('--y', at[id][1]);
      el.classList.toggle('off', !on); el.classList.toggle('here', id === here); el.setAttribute('aria-label', t.moveCard(names[id][0]));
      $('em', el).textContent = id === here ? t.here : on ? t.connected : t.alone;
      if (on) for (const n of near(id)) {
        const [x, y] = at[id], [a, b] = at[n]; if (a < x || b < y) continue;
        const e = document.createElement('div'); e.className = 'edge';
        e.style.cssText = a > x ? `left:calc(${a * 100 / cols}% - 3px);top:calc(${y * 100 / rowsN}% + 24px);width:6px;height:calc(${100 / rowsN}% - 48px)` : `top:calc(${b * 100 / rowsN}% - 3px);left:calc(${x * 100 / cols}% + 24px);height:6px;width:calc(${100 / cols}% - 48px)`;
        board.append(e);
      }
    }
    const lost = Object.keys(at).filter(k => !got.has(k)).map(k => names[k][0]);
    const state = $('#boardState'), say = lost.length ? t.apart(lost.join(t.list)) : t.joined(Object.keys(at).length); if (state.textContent !== say) state.textContent = say;
    $('.layout .do').style.visibility = got.has('ubu') ? 'hidden' : '';
    aim();
  }
  function hop() {
    if (!shown || $('.drag', board)) return;
    const next = near(here), pick = next.filter(n => n !== before); if (!next.length) return;
    const to = (pick.length ? pick : next)[Math.floor(rnd(0, (pick.length || next.length)))], a = centre(here), b = centre(to), ang = Math.atan2(b[1] - a[1], b[0] - a[0]);
    before = here; here = to; aim();
    setTimeout(() => { fx.burst((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, ang, 30); draw(); }, calm ? 0 : 420);
  }
  let shown = false; seen(board, v => { shown = v; });
  if (!calm) setInterval(hop, 1900);
  const set = () => { const key = small.matches ? 'small' : 'wide'; [cols, rowsN] = small.matches ? [3, 4] : [5, 3]; at = structuredClone(spots[key]); here = 'win'; draw(); };
  small.addEventListener('change', set); new ResizeObserver(() => at && aim()).observe(board);
  set(); onLang.push(draw);
}

/* Film ------------------------------------------------------------------- */
{
  const film = $('#filmVideo'), marks = $$('#marks button');
  onLang.push(() => { const src = `site/film-${lang}.mp4`; film.setAttribute('aria-label', titles[lang]); if (film.getAttribute('src') === src) return; film.poster = `site/film-${lang}.jpg`; film.src = src; });
  const ends = [12, 18, 24, 36, 40];
  film.addEventListener('timeupdate', () => marks.forEach((b, i) => b.setAttribute('aria-current', film.currentTime >= +b.dataset.at && film.currentTime < ends[i])));
  marks.forEach(b => { b.onclick = () => { const go = () => { film.currentTime = +b.dataset.at; }; if (film.readyState) go(); else film.addEventListener('loadedmetadata', go, { once: true }); film.play().catch(() => {}); film.scrollIntoView({ block: 'nearest', behavior: calm ? 'auto' : 'smooth' }); }; });
}

/* Clipboard, files, phone, sound, capture, microphone, lock --------------- */
{
  const duo = $('#duo'), fx = new Fx($('.fx', duo)), say = $('#say'), act = $('#act'), tabs = $$('[role=tab]');
  const face = { win: $('[data-side=win] .face'), mac: $('[data-side=mac] .face') }, other = { win: 'mac', mac: 'win' };
  let current = 'clip', stop = () => {}, turn = 0;
  const tell = text => { say.textContent = text; };
  const wrap = (title, body, tool = '') => `<div class="app"><header><span>${title}</span>${tool}</header><div>${body}</div></div>`;
  const button = (label, run) => { act.hidden = !label; act.textContent = label || ''; act.onclick = run || null; };

  // The sample picture is drawn here, so its own pixels can fly between screens.
  const photo = Object.assign(document.createElement('canvas'), { width: 900, height: 640 });
  {
    const g = photo.getContext('2d'), fillTo = (color, pts) => { g.fillStyle = color; g.beginPath(); g.moveTo(0, 640); g.lineTo(0, pts[0]); const n = pts.length - 1; for (let i = 1; i <= n; i++) { const x0 = (i - 1) * 900 / n, x1 = i * 900 / n; g.bezierCurveTo((x0 + x1) / 2, pts[i - 1], (x0 + x1) / 2, pts[i], x1, pts[i]); } g.lineTo(900, 640); g.fill(); };
    const s = g.createLinearGradient(0, 0, 0, 420); s.addColorStop(0, '#5aa9f5'); s.addColorStop(1, '#ffe2bd'); g.fillStyle = s; g.fillRect(0, 0, 900, 640);
    g.fillStyle = '#fff6da'; g.beginPath(); g.arc(640, 190, 62, 0, 7); g.fill();
    g.fillStyle = '#ffffffc0'; for (const [x, y, r] of [[150, 130, 34], [195, 115, 46], [245, 132, 32], [790, 95, 24], [825, 84, 32], [862, 98, 22]]) { g.beginPath(); g.arc(x, y, r, 0, 7); g.fill(); }
    fillTo('#9fb4ea', [330, 230, 340, 210, 320, 250, 330]); fillTo('#6f86d6', [400, 330, 390, 300, 380, 340, 310]); fillTo('#3f9d8c', [430, 455, 410, 440, 415, 450, 400]);
    g.fillStyle = '#58b7e8'; g.beginPath(); g.ellipse(420, 540, 330, 62, 0, 0, 7); g.fill(); g.fillStyle = '#8fd5f3'; g.beginPath(); g.ellipse(470, 522, 190, 22, 0, 0, 7); g.fill();
    fillTo('#23705f', [560, 600, 630, 636, 625, 590, 540]);
    for (const [x, y, h] of [[60, 575, 150], [130, 600, 110], [800, 590, 170], [868, 570, 120], [735, 618, 90]]) { g.fillStyle = '#154f45'; for (let i = 0; i < 3; i++) { g.beginPath(); g.moveTo(x, y - h + i * h * .22); g.lineTo(x - h * (.15 + i * .06), y - h * .5 + i * h * .22); g.lineTo(x + h * (.15 + i * .06), y - h * .5 + i * h * .22); g.fill(); } g.fillRect(x - 5, y - h * .1, 10, h * .18); }
    g.fillStyle = '#f0553f'; g.beginPath(); g.moveTo(470, 500); g.lineTo(560, 500); g.lineTo(540, 524); g.lineTo(490, 524); g.fill(); g.fillStyle = '#fff'; g.beginPath(); g.moveTo(512, 400); g.lineTo(512, 494); g.lineTo(566, 494); g.fill(); g.fillStyle = '#ffd35c'; g.beginPath(); g.moveTo(505, 420); g.lineTo(505, 494); g.lineTo(470, 494); g.fill();
  }
  const photoUrl = photo.toDataURL('image/jpeg', .88);
  const strip = Object.assign(document.createElement('canvas'), { width: 900, height: 270 }); strip.getContext('2d').drawImage(photo, 0, 320, 900, 270, 0, 0, 900, 270);
  const stripUrl = strip.toDataURL('image/jpeg', .88);

  const icon = {
    pdf: '<svg viewBox="0 0 58 66"><path d="M8 2h28l14 14v44a4 4 0 01-4 4H8a4 4 0 01-4-4V6a4 4 0 014-4z" fill="#fff" stroke="#c5d3ee" stroke-width="2"/><path d="M36 2l14 14H36z" fill="#c5d3ee"/><rect x="4" y="36" width="46" height="18" fill="#ee4b3a"/><text x="27" y="50" font-size="13" font-weight="800" fill="#fff" text-anchor="middle" font-family="system-ui">PDF</text></svg>',
    dir: '<svg viewBox="0 0 58 66"><path d="M3 18a4 4 0 014-4h15l6 6h23a4 4 0 014 4v28a4 4 0 01-4 4H7a4 4 0 01-4-4z" fill="#e79a1c"/><path d="M3 28h52v24a4 4 0 01-4 4H7a4 4 0 01-4-4z" fill="#ffc94d"/></svg>',
    zip: '<svg viewBox="0 0 58 66"><path d="M3 18a4 4 0 014-4h15l6 6h23a4 4 0 014 4v28a4 4 0 01-4 4H7a4 4 0 01-4-4z" fill="#e79a1c"/><path d="M3 28h52v24a4 4 0 01-4 4H7a4 4 0 01-4-4z" fill="#ffc94d"/><path d="M27 22h5v4h-5zm5 5h5v4h-5zm-5 5h5v4h-5zm5 5h5v4h-5z" fill="#7a4a00"/><rect x="26" y="43" width="12" height="9" rx="2" fill="#7a4a00"/></svg>',
    img: '<svg viewBox="0 0 58 66"><rect x="4" y="10" width="50" height="44" rx="5" fill="#fff" stroke="#c5d3ee" stroke-width="2"/><rect x="9" y="15" width="40" height="34" rx="2" fill="#4636f0"/><circle cx="38" cy="25" r="5" fill="#bbffe0"/><path d="M9 49l14-18 10 12 5-5 11 11z" fill="#9d94ff"/></svg>',
  };
  const iconColors = { pdf: ['#ee4b3a', '#fff', '#c5d3ee'], dir: ['#ffc94d', '#e79a1c'], zip: ['#ffc94d', '#e79a1c', '#7a4a00'], img: [INDIGO, '#9d94ff', MINT] };
  const iconDots = kind => Array.from({ length: 240 }, () => ({ x: rnd(.08, .92), y: rnd(.1, .9), s: .085, c: iconColors[kind][Math.floor(rnd(0, iconColors[kind].length))] }));

  const demos = {
    clip() {
      const held = { win: ['text', 'photo'], mac: ['text2'] }; let clip = null, source = null, busy = false, fresh = null;
      const words = { text: t.clipText, text2: t.clipText2 };
      const draw = () => {
        for (const side of ['win', 'mac']) {
          face[side].innerHTML = wrap(side === 'win' ? t.notes : t.draft, held[side].map((v, i) => `<button type="button" class="item ${v === 'photo' ? 'pic' : ''} ${source && source.side === side && source.i === i ? 'sel' : ''} ${fresh && fresh.side === side && fresh.i === i ? 'wait' : ''}" data-i="${i}">${v === 'photo' ? `<img src="${stripUrl}" alt="${t.picture}">` : words[v]}</button>`).join(''), `<button type="button" class="paste ${clip && !busy ? 'ready' : ''}" ${clip ? '' : 'disabled'}>${t.paste}</button>`);
          $$('.item', face[side]).forEach(el => { el.onclick = () => { if (busy) return; const i = +el.dataset.i; clip = held[side][i]; source = { side, i }; draw(); const b = fx.box($$('.item', face[side])[i]); fx.burst(b.x + b.w / 2, b.y + b.h / 2, 0, 16, 3.2); tell(t.copied); $('.paste', face[other[side]]).focus({ preventScroll: true }); }; });
          $('.paste', face[side]).onclick = async () => {
            if (!clip || busy) return; busy = true; const mine = turn;
            const from = fx.box($$('.item', face[source.side])[source.i]);
            if (held[side].length > 2) { const drop = held[side].findIndex((_, i) => !(source.side === side && source.i === i)); held[side].splice(drop, 1); if (source.side === side && source.i > drop) source.i--; }
            held[side].push(clip); fresh = { side, i: held[side].length - 1 }; draw();
            const to = fx.box($$('.item', face[side]).at(-1));
            await fx.fly(clip === 'photo' ? dotsOf(strip, 40) : textDots(words[clip]), from, to); if (mine !== turn) return;
            busy = false; fresh = null; draw(); tell(t.pasted);
          };
        }
      };
      draw(); tell(t.clipStart); button();
    },

    file() {
      const have = { win: ['pdf', 'dir'], mac: ['img'] }; let busy = false;
      const name = { pdf: t.report, dir: t.photos, zip: t.photos + '.zip', img: t.logo };
      const draw = fresh => {
        for (const side of ['win', 'mac']) {
          face[side].innerHTML = `<div class="icons">${have[side].map(k => `<button type="button" class="ico ${fresh === side + k ? 'wait' : ''}" data-k="${k}">${icon[k]}<span>${name[k]}</span></button>`).join('')}</div>`;
          $$('.ico', face[side]).forEach(el => drag(el, side));
        }
      };
      async function send(kind, side, from) {
        if (busy) return; busy = true; const mine = turn, to = other[side], got = kind === 'dir' ? 'zip' : kind;
        have[to] = have[to].filter(k => k !== got).concat(got); draw(to + got);
        const toast = Object.assign(document.createElement('div'), { className: 'toast', innerHTML: '<span></span><i></i>' }); $('span', toast).textContent = t.sending(name[got]); face[to].append(toast);
        const began = performance.now(), bar = $('i', toast), grow = now => { const p = clamp((now - began) / 1150, 0, 1); bar.style.setProperty('--p', p); if (p < 1 && mine === turn) requestAnimationFrame(grow); }; requestAnimationFrame(grow);
        const goal = $(`[data-k="${got}"] svg`, face[to]);
        await fx.fly(iconDots(kind), from, fx.box(goal)); if (mine !== turn) return;
        goal.parentNode.classList.remove('wait'); const b = fx.box(goal); fx.burst(b.x + b.w / 2, b.y + b.h / 2, 0, 24, 3.2);
        $('span', toast).textContent = t.saved(name[got]); tell(kind === 'dir' ? t.zipped : t.sent); busy = false; await sleep(1800); toast.remove();
      }
      function drag(el, side) {
        let grab = null, moved = false;
        const over = e => { const r = face[other[side]].getBoundingClientRect(); return e.clientX > r.left && e.clientX < r.right && e.clientY > r.top && e.clientY < r.bottom; };
        el.onpointerdown = e => { if (busy || e.button) return; grab = { x: e.clientX, y: e.clientY }; moved = false; el.setPointerCapture(e.pointerId); };
        el.onpointermove = e => {
          if (!grab) return; const x = e.clientX - grab.x, y = e.clientY - grab.y;
          if (!moved && Math.hypot(x, y) < 6) return;
          if (!moved) { moved = true; ghost = el.cloneNode(true); const b = fx.box(el); ghost.className = 'ico drag'; ghost.style.cssText = `position:absolute;pointer-events:none;left:${b.x}px;top:${b.y}px;width:${b.w}px`; duo.append(ghost); el.style.opacity = .35; }
          ghost.style.transform = `translate(${x}px,${y}px)`; face[other[side]].classList.toggle('over', over(e));
          if (Math.random() < .5) { const b = fx.box($('svg', ghost)); fx.add({ x: b.x + b.w / 2, y: b.y + b.h / 2, vx: rnd(-.05, .05), vy: rnd(-.05, .05), life: 500, size: rnd(3, 6), color: iconColors[el.dataset.k][0] }); }
        };
        el.onpointerup = el.onpointercancel = e => {
          if (!grab) return; grab = null; face[other[side]].classList.remove('over'); el.style.opacity = '';
          if (!moved) return;
          const b = fx.box($('svg', ghost)), hit = e.type === 'pointerup' && over(e); ghost.remove(); ghost = null; if (hit) send(el.dataset.k, side, b);
        };
        el.onclick = () => { if (moved) { moved = false; return; } send(el.dataset.k, side, fx.box($('svg', el))); };
      }
      let ghost = null; stop = () => { ghost?.remove(); for (const s in face) face[s].classList.remove('over'); };
      draw(); tell(t.fileStart); button();
    },

    phone() {
      let busy = false; const have = { win: ['pdf'], mac: ['img'] }, name = { pdf: t.report, img: t.photoFile };
      const code = `<i class="qr" style="background-image:url(screenshot/phone-code${lang === 'zh' ? '' : '-en'}.png)"></i>`;
      face.win.innerHTML = wrap(t.scanTitle, `<div class="scan">${code}<code>192.168.1.20:24882</code></div>`);
      face.mac.innerHTML = `<button type="button" class="cam">${code}<span>${t.camera}</span></button>`;
      const list = (side, fresh) => `<div class="icons">${have[side].map(k => `<button type="button" class="ico ${fresh === side + k ? 'wait' : ''}" data-k="${k}">${icon[k]}<span>${name[k]}</span></button>`).join('')}</div>`;
      const draw = fresh => {
        face.win.innerHTML = list('win', fresh); face.mac.innerHTML = `<div class="web"><b>Studio-PC<span>${t.online}</span></b>${list('mac', fresh)}</div>`;
        for (const side of ['win', 'mac']) $$('.ico', face[side]).forEach(el => { el.onclick = () => send(el.dataset.k, side, fx.box($('svg', el))); });
      };
      async function send(kind, side, from) {
        if (busy) return; busy = true; const mine = turn, to = other[side]; have[to] = have[to].filter(k => k !== kind).concat(kind); draw(to + kind);
        const goal = $(`[data-k="${kind}"] svg`, face[to]); await fx.fly(iconDots(kind), from, fx.box(goal)); if (mine !== turn) return;
        goal.parentNode.classList.remove('wait'); const b = fx.box(goal); fx.burst(b.x + b.w / 2, b.y + b.h / 2, 0, 24, 3.2); tell(t.phoneSent); busy = false;
      }
      const link = () => { const b = fx.box(face.mac); draw(); fx.burst(b.x + b.w / 2, b.y + b.h / 2, 0, 50, 3.2); tell(t.phoneOn); button(); };
      $('.cam', face.mac).onclick = link; button(t.phoneAct, link); tell(t.phoneStart);
    },

    sound() {
      let at = 'win', stick = false, live = true, owed = 0, lastT = 0; const bars = n => `<span class="wave" aria-hidden="true">${'<i></i>'.repeat(n)}</span>`;
      face.win.innerHTML = `<button type="button" class="sound" aria-label="${t.goWin}"><svg viewBox="0 0 24 24"><path d="M4 9.500v5h3.500L12 18.500v-13L7.500 9.500z"/><path d="M15.500 9a4 4 0 010 6M18 6.500a8 8 0 010 11"/></svg><b></b>${bars(22)}</button>`;
      face.mac.innerHTML = `<button type="button" class="song" aria-label="${t.goMac}"><i></i><span>${t.song}</span>${bars(16)}<em>Sound Stick</em></button>`;
      const box = $('.sound', face.win), song = $('.song', face.mac), a = $$('.wave i', box), b = $$('.wave i', song), arrow = $('#cursor').cloneNode(true); arrow.removeAttribute('id'); duo.append(arrow);
      const on = () => stick || at === 'mac';
      const level = (i, n, now) => Math.max(.08, (Math.sin(now / 130 + i * .9) * .3 + Math.sin(now / 71 + i * 1.700) * .25 + .5) * (.35 + .65 * Math.sin(Math.PI * (i + .5) / n)));
      const aim = () => { const f = fx.box(face[at]); arrow.style.transform = `translate(${f.x + f.w * .74}px,${f.y + f.h * .3}px)`; };
      const paint = () => { box.classList.toggle('live', on()); song.classList.toggle('live', on()); song.classList.toggle('stuck', stick); $('b', box).textContent = on() ? t.hears : t.quiet; act.textContent = stick ? t.stickOff : t.stickOn; if (!on() || calm) a.forEach((e, i) => { e.style.transform = on() ? `scaleY(${level(i, a.length, 500)})` : ''; }); aim(); };
      const frame = now => {
        if (!live) return; const dt = Math.min(now - lastT, 60); lastT = now;
        b.forEach((e, i) => { e.style.transform = `scaleY(${level(i, b.length, now)})`; }); if (on()) a.forEach((e, i) => { e.style.transform = `scaleY(${level(i, a.length, now - 260)})`; });
        owed += on() ? dt : 0; while (owed > 22) { owed -= 22; const f = fx.box(song), w = fx.box($('svg', box)), y = f.y + f.h * rnd(.4, .8), to = [w.x + w.w / 2 + rnd(-24, 24), w.y + w.h / 2 + rnd(-24, 24)]; fx.add({ x: f.x + rnd(0, 40), y, to, mx: (f.x + to[0]) / 2, my: Math.min(y, to[1]) - rnd(10, 100), life: rnd(700, 1100), size: rnd(2.500, 6), color: [INDIGO, GREEN, '#fff', CORAL][Math.floor(rnd(0, 4))], fade: true }); }
        requestAnimationFrame(frame);
      };
      const go = side => { if (side === at) return; at = side; paint(); tell(stick ? t.soundStick : side === 'mac' ? t.soundOn : t.soundOff); };
      for (const [side, el] of [['win', box], ['mac', song]]) { el.onclick = () => go(side); el.onpointerenter = e => { if (e.pointerType === 'mouse') go(side); }; }
      button(t.stickOn, () => { stick = !stick; paint(); tell(stick ? t.soundStick : at === 'mac' ? t.soundOn : t.soundOff); });
      paint(); tell(t.soundStart); if (!calm) requestAnimationFrame(frame);
      const ro = new ResizeObserver(aim); ro.observe(duo); stop = () => { live = false; ro.disconnect(); arrow.remove(); };
    },

    shot() {
      let busy = false;
      face.win.innerHTML = wrap(t.shotDoc, `<p>${t.shotEmpty}</p>`);
      face.mac.innerHTML = `<div class="snap"><img src="${photoUrl}" alt="${t.picture}"></div>`;
      const snap = $('.snap', face.mac); let box = null, a = null;
      const size = (x, y, w, h) => { box ??= snap.appendChild(Object.assign(document.createElement('div'), { className: 'sel' })); box.style.cssText = `left:${x}px;top:${y}px;width:${w}px;height:${h}px`; box.dataset.size = `${Math.round(w * 2)} × ${Math.round(h * 2)}`; box.r = { x, y, w, h }; };
      async function take() {
        const r = box.r, mine = turn; if (r.w < 14 || r.h < 14) { box.remove(); box = null; return; }
        busy = true; const W = snap.clientWidth, H = snap.clientHeight, k = Math.max(W / 900, H / 640), ox = (900 * k - W) / 2, oy = (640 * k - H) / 2;
        const c = Object.assign(document.createElement('canvas'), { width: Math.round(r.w * 2), height: Math.round(r.h * 2) }); c.getContext('2d').drawImage(photo, (r.x + ox) / k, (r.y + oy) / k, r.w / k, r.h / k, 0, 0, c.width, c.height);
        const from = fx.box(box); box.remove(); box = null; snap.classList.add('flash'); setTimeout(() => snap.classList.remove('flash'), 460);
        const img = Object.assign(new Image(), { className: 'crop wait', alt: t.picture, src: c.toDataURL() }); $('.app > div', face.win).replaceChildren(img);
        const b = fx.box(img), s = Math.min(b.w / c.width, b.h / c.height);
        await fx.fly(dotsOf(c, c.width > c.height ? 44 : 28), from, { x: b.x, y: b.y, w: c.width * s, h: c.height * s }); if (mine !== turn) return;
        img.classList.remove('wait'); tell(t.shotDone); busy = false;
      }
      snap.onpointerdown = e => { if (busy || e.button) return; const b = snap.getBoundingClientRect(); a = { x: e.clientX - b.left, y: e.clientY - b.top }; snap.setPointerCapture(e.pointerId); size(a.x, a.y, 0, 0); };
      snap.onpointermove = e => { if (!a) return; const b = snap.getBoundingClientRect(), x = clamp(e.clientX - b.left, 0, b.width), y = clamp(e.clientY - b.top, 0, b.height); size(Math.min(a.x, x), Math.min(a.y, y), Math.abs(x - a.x), Math.abs(y - a.y)); };
      snap.onpointerup = () => { if (a) { a = null; take(); } }; snap.onpointercancel = () => { a = null; box?.remove(); box = null; };
      tell(t.shotStart);
      button(t.shotAct, async () => {
        if (busy) return; busy = true; const mine = turn, W = snap.clientWidth, H = snap.clientHeight;
        for (let i = 1; i <= 24; i++) { const k = calm ? 1 : 1 - (1 - i / 24) ** 2; size(W * .2, H * .46, W * .66 * k, H * .42 * k); if (!calm) await sleep(18); if (mine !== turn) return; }
        await sleep(260); if (mine === turn) take();
      });
    },

    mic() {
      let on = false, live = true, typed = 0, owed = 0, lastT = 0; const bars = n => `<div class="wave" aria-hidden="true">${'<i></i>'.repeat(n)}</div>`;
      face.win.innerHTML = `<button type="button" class="micbtn" aria-pressed="false" aria-label="${t.micLabel}"><svg viewBox="0 0 24 24"><rect x="9" y="2.500" width="6" height="12" rx="3"/><path d="M5 11.500a7 7 0 0014 0M12 18.500V22M8.500 22h7"/></svg></button>${bars(22)}`;
      face.mac.innerHTML = wrap(t.micApp, `<p class="dict"></p>${bars(18)}`);
      const mic = $('.micbtn', face.win), a = $$('.wave i', face.win), b = $$('.wave i', face.mac), out = $('.dict', face.mac), text = [...t.micText];
      const level = (i, n, now) => Math.max(.08, (Math.sin(now / 130 + i * .9) * .3 + Math.sin(now / 71 + i * 1.700) * .25 + .5) * (.35 + .65 * Math.sin(Math.PI * (i + .5) / n)) * (.65 + .35 * Math.sin(now / 420)));
      const frame = now => {
        if (!live || !on) return; const dt = Math.min(now - lastT, 60); lastT = now;
        a.forEach((e, i) => { e.style.transform = `scaleY(${level(i, a.length, now)})`; }); b.forEach((e, i) => { e.style.transform = `scaleY(${level(i, b.length, now - 260)})`; });
        typed += dt / (lang === 'zh' ? 130 : 62); if (typed > text.length + 28) typed = 0; out.textContent = text.slice(0, Math.floor(typed)).join('');
        owed += dt; while (owed > 16) { owed -= 16; const f = fx.box(mic), w = fx.box($('.wave', face.mac)), y = f.y + f.h / 2 + rnd(-30, 30), to = [w.x + rnd(0, w.w), w.y + w.h / 2 + rnd(-14, 14)]; fx.add({ x: f.x + f.w / 2 + rnd(0, 40), y, to, mx: (f.x + to[0]) / 2 + 30, my: y - rnd(10, 120), life: rnd(700, 1100), size: rnd(2.500, 6), color: [INDIGO, GREEN, '#fff', CORAL][Math.floor(rnd(0, 4))], fade: true }); }
        requestAnimationFrame(frame);
      };
      const flip = () => {
        on = !on; mic.setAttribute('aria-pressed', on); act.textContent = on ? t.micStop : t.micAct; tell(on ? t.micOn : t.micStart);
        if (!on) { [...a, ...b].forEach(e => { e.style.transform = ''; }); return; }
        if (calm) out.textContent = t.micText; else { typed = 0; lastT = performance.now(); requestAnimationFrame(frame); }
      };
      mic.onclick = flip; button(t.micAct, flip); tell(t.micStart); stop = () => { live = false; };
    },

    lock() {
      // One set of keys below the screens. Pressing it sends a wave of particles to both.
      const keys = (letter, label, colors, run) => {
        $('.keybtn', duo)?.remove(); button();
        const k = Object.assign(document.createElement('button'), { type: 'button', className: 'keybtn', innerHTML: `<span class="keys"><kbd>Ctrl</kbd><kbd>Alt</kbd><kbd>${letter}</kbd></span>` }); k.setAttribute('aria-label', label); act.before(k);
        k.onclick = async () => {
          const mine = turn; k.classList.add('hit'); k.onclick = null; const f = fx.box(k);
          for (const side of ['win', 'mac']) { const b = fx.box(face[side]); for (let i = 0; i < 70; i++) { const x = f.x + rnd(0, f.w), to = [b.x + rnd(0, b.w), b.y + 14]; fx.add({ x, y: f.y, to, mx: (x + to[0]) / 2, my: b.y + b.h * rnd(.2, .9), life: rnd(350, 620), size: rnd(3, 7), color: colors[i % 2], fade: true }); } }
          await sleep(calm ? 0 : 430); if (mine === turn) run(mine);
        };
        return k;
      };
      const open = () => {
        face.win.innerHTML = wrap(t.notes, `<p>${t.clipText}</p><p>${t.clipText2}</p>`); face.mac.innerHTML = wrap(t.lockApp, `<img src="${photoUrl}" alt="${t.picture}" style="border-radius:8px">`); tell(t.lockStart);
        return keys('L', t.lockLabel, [INDIGO, GREEN], async mine => {
          const now = new Date(), time = `${now.getHours()}:${String(now.getMinutes()).padStart(2, '0')}`;
          for (const side of ['win', 'mac']) face[side].insertAdjacentHTML('beforeend', `<div class="lockface"><b>${time}</b><span>${t.lockWord}</span></div>`);
          tell(t.locked); await sleep(calm ? 400 : 1300); if (mine !== turn) return;
          for (const side of ['win', 'mac']) face[side].insertAdjacentHTML('beforeend', '<div class="lockface off"></div>');
          keys('P', t.wakeLabel, ['#ffd84d', MINT], () => { $$('.lockface.off', duo).forEach(e => e.remove()); $('.keybtn', duo).remove(); tell(t.lit); button(t.unlock, () => open().focus({ preventScroll: true })); act.focus({ preventScroll: true }); }).focus({ preventScroll: true });
          tell(t.wakeStart);
        });
      };
      open(); stop = () => $('.keybtn', duo)?.remove();
    },
  };
  function show(id, focus) {
    stop(); stop = () => {}; turn++; current = id; fx.p = [];
    for (const tab of tabs) { const on = tab.dataset.demo === id; tab.setAttribute('aria-selected', on); tab.tabIndex = on ? 0 : -1; if (on && focus) tab.focus(); }
    duo.setAttribute('aria-labelledby', 't-' + id); duo.classList.toggle('phone', id === 'phone'); $('[data-side=mac] p', duo).textContent = id === 'phone' ? t.phone : 'MacBook'; demos[id]();
  }
  tabs.forEach((tab, i) => {
    tab.setAttribute('aria-controls', 'duo'); tab.onclick = () => { show(tab.dataset.demo); const bar = tab.parentNode; if (bar.scrollWidth > bar.clientWidth) bar.scrollTo({ left: tab.offsetLeft - 40, behavior: calm ? 'auto' : 'smooth' }); };
    tab.onkeydown = e => { const d = { ArrowDown: 1, ArrowRight: 1, ArrowUp: -1, ArrowLeft: -1 }[e.key]; if (d) { e.preventDefault(); show(tabs[(i + d + tabs.length) % tabs.length].dataset.demo, true); } };
  });
  onLang.push(() => show(current));
}

/* Screenshots ------------------------------------------------------------ */
{
  const img = $('#shot'), cap = $('#shotCap'), tabs = $$('#shots button'); let now = 'main-device';
  const show = id => {
    now = id; const src = `screenshot/${id}${lang === 'zh' ? '' : '-en'}.png`, [text, alt] = t.shots[id]; cap.textContent = text; img.alt = alt;
    for (const b of tabs) b.setAttribute('aria-pressed', b.dataset.shot === id);
    if (img.getAttribute('src') !== src) { img.style.opacity = 0; img.onload = img.onerror = () => { img.style.opacity = 1; }; img.src = src; }
  };
  tabs.forEach(b => { b.onclick = () => show(b.dataset.shot); }); onLang.push(() => show(now));
}

/* Pairing ---------------------------------------------------------------- */
{
  const box = $('#pair'), fx = new Fx($('.fx', box)), codes = $$('code', box), oks = $$('.ok', box), btn = $('#pairBtn'); let done = false, run = 0, shown = false;
  const make = () => Array.from({ length: 12 }, () => '0123456789ABCDEF'[Math.floor(Math.random() * 16)]).join('');
  const write = code => codes.forEach(c => { c.innerHTML = [0, 4, 8].map(i => `<span>${code.slice(i, i + 4)}</span>`).join(''); });
  let code = make(); write(code);
  const label = () => { box.classList.toggle('done', done); oks.forEach(o => { o.textContent = done ? t.paired : t.compare; }); btn.textContent = done ? t.again : t.pair; };
  btn.onclick = async () => {
    const mine = ++run; done = !done; label();
    if (done) { const w = fx.box($('.wire', box)); fx.burst(w.x + w.w / 2, w.y, 0, 60, 3.2, ['#bbffe0', '#fff', GREEN]); flow(mine); return; }
    code = make(); if (!calm) for (let i = 0; i < 14; i++) { write([...code].map((c, n) => n < i ? c : make()[0]).join('')); await sleep(45); if (mine !== run) return; } write(code);
  };
  async function flow(mine) { while (done && mine === run && !calm) { if (shown) { const w = fx.box($('.wire', box)), flip = Math.random() < .5, a = w.x - 6, b = w.x + w.w + 6, y = w.y + 2; fx.add({ x: flip ? a : b, y: y + rnd(-5, 5), to: [flip ? b : a, y + rnd(-5, 5)], mx: (a + b) / 2, my: y + rnd(-26, 26), life: rnd(600, 1000), size: rnd(3, 6), color: flip ? '#bbffe0' : '#fff', fade: true }); } await sleep(70); } }
  seen(box, v => { shown = v; }); onLang.push(label);
}

/* Downloads -------------------------------------------------------------- */
{
  const ua = navigator.userAgent, os = /Android|iPhone|iPad/.test(ua) ? '' : /Windows/.test(ua) ? 'win' : /Mac OS X/.test(ua) && navigator.maxTouchPoints < 2 ? 'mac' : /Linux/.test(ua) ? 'linux' : '';
  const links = $$('#packages a'); links.forEach(a => a.classList.toggle('mine', a.dataset.os === os));
  const tell = () => { if (version) $('#ver').textContent = t.version(version); };
  onLang.push(tell);
  // Without this answer the links still lead to the latest release page.
  fetch('https://api.github.com/repos/jacksonlin-infra/deskskim/releases/latest').then(r => r.ok ? r.json() : null).then(info => {
    if (!info) return; version = String(info.tag_name).replace(/^v/, ''); tell();
    for (const a of links) { const file = info.assets.find(f => new RegExp(a.dataset.file).test(f.name)); if (file && file.browser_download_url.startsWith('https://github.com/jacksonlin-infra/deskskim/')) a.href = file.browser_download_url; }
  }).catch(() => {});
}

setLang(lang);
})();
