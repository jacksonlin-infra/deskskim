// SPDX-License-Identifier: GPL-2.0-only
// The DeskSkim website. No libraries, no tracking. The only outside request asks GitHub for the latest release.
(() => {
'use strict';
const $ = (s, r = document) => r.querySelector(s), $$ = (s, r = document) => [...r.querySelectorAll(s)];
const { clamp, mix } = Desk, calm = matchMedia('(prefers-reduced-motion: reduce)').matches, ease = k => k < .5 ? 4 * k * k * k : 1 - (-2 * k + 2) ** 3 / 2;
const sleep = ms => new Promise(done => setTimeout(done, ms));
document.documentElement.classList.add('js');

/* Language -------------------------------------------------------------- */
const T = {
  en: { title: 'DeskSkim: all your computers, working as one', lang: '中文', cmd: 'git push origin launch',
    stickOn: 'The music keeps playing', stickOff: 'Sound follows the pointer', keyL: 'Press to lock all three', keyP: 'Press to turn the screens on', locked: 'All locked.', lit: 'All on, still locked.',
    names: { win: ['Studio-PC', 'Controller'], mac: ['MacBook', 'macOS'], oma: ['Omarchy', 'Linux'], pc: ['Ubuntu', 'Linux'] }, all: 'The pointer can reach every screen.', apart: s => `The pointer cannot reach ${s} yet.`, and: ' or ', card: n => `${n}. Drag it, or move it with the arrow keys.`,
    shots: { 'main-device': 'DeskSkim Devices page: four screens arranged on a board', 'main-sharing': 'DeskSkim Files page: connected devices and recent transfers', 'phone-code': 'DeskSkim window with a code for connecting a phone', 'main-shortcut': 'DeskSkim Shortcuts page', 'slaver-device': 'DeskSkim Connect page on a controlled Mac' },
    version: v => `Version ${v}. Free and open source. Install the matching package on each computer.` },
  zh: { title: 'DeskSkim：几台电脑，用起来像一台', lang: 'English', cmd: 'git push origin launch',
    stickOn: '音乐一直在放', stickOff: '声音跟着鼠标走', keyL: '按一下，三台一起锁', keyP: '按一下，屏幕一起亮', locked: '都锁好了。', lit: '都亮了，仍然是锁定状态。',
    names: { win: ['Studio-PC', '主控'], mac: ['MacBook', 'macOS'], oma: ['Omarchy', 'Linux'], pc: ['Ubuntu', 'Linux'] }, all: '鼠标能到每一块屏幕。', apart: s => `鼠标还到不了 ${s}。`, and: '、', card: n => `${n}。可以拖动，也可以用方向键移动。`,
    shots: { 'main-device': 'DeskSkim 设备页，四块屏幕排在画布上', 'main-sharing': 'DeskSkim 文件页，在线设备和最近的传输', 'phone-code': 'DeskSkim 的手机扫码窗口', 'main-shortcut': 'DeskSkim 快捷操作页', 'slaver-device': '被控 Mac 上的 DeskSkim 连接页' },
    version: v => `当前版本 ${v}。免费，开源。每台电脑装对应的安装包。` },
};
const kept = { get() { try { return localStorage.getItem('lang'); } catch { return null; } }, set(v) { try { localStorage.setItem('lang', v); } catch { /* private mode */ } } };
const asked = new URLSearchParams(location.search).get('lang');
let lang = [asked, kept.get(), /^zh/i.test(navigator.language) ? 'zh' : 'en'].find(l => T[l]), t = T[lang]; const onLang = [];
const words = $$('[data-zh]').map(el => [el, el.innerHTML, el.dataset.zh]);
function setLang(l) {
  lang = l; t = T[l]; document.documentElement.lang = l === 'zh' ? 'zh-CN' : 'en'; document.title = t.title; for (const [el, en, zh] of words) el.innerHTML = l === 'zh' ? zh : en;
  const b = $('#lang'); b.textContent = t.lang; b.lang = l === 'zh' ? 'en' : 'zh-CN'; onLang.forEach(f => f());
}
$('#lang').onclick = () => { setLang(lang === 'zh' ? 'en' : 'zh'); kept.set(lang); };

/* The desk -------------------------------------------------------------- */
// Corners of every screen in every picture, as fractions of its size: top left, top right, bottom right, bottom left.
const PLATES = /*plates*/{"hero":{"size":[2080,1300],"win":[[0.34983,0.55701],[0.62278,0.55701],[0.62122,0.79994],[0.35174,0.79994]],"mac":[[0.16974,0.62611],[0.32385,0.62224],[0.32678,0.77021],[0.17112,0.77861]],"oma":[[0.6423,0.58437],[0.86856,0.58872],[0.86425,0.81211],[0.64071,0.79772]]},"hero-m":{"size":[1000,1600],"win":[[0.21241,0.55864],[0.78759,0.55864],[0.78394,0.75861],[0.21606,0.75861]],"mac":[[-0.16805,0.61552],[0.1559,0.61233],[0.16234,0.73414],[-0.16485,0.74105]],"oma":[[0.82839,0.58115],[1.30655,0.58474],[1.29712,0.76863],[0.82472,0.75678]]},"edge":{"size":[2080,1300],"win":[[0.07284,0.45977],[0.48212,0.46377],[0.48287,0.88407],[0.08889,0.83391]],"mac":[[-0.11304,0.5576],[0.09891,0.55893],[0.09391,0.77777],[-0.11983,0.77416]],"oma":[[0.52353,0.51323],[0.93492,0.53256],[0.91522,0.98023],[0.52265,0.8813]]},"edge-m":{"size":[1000,1600],"win":[[-0.205,0.51436],[0.48164,0.51768],[0.48233,0.78123],[-0.18061,0.75593]],"mac":[[-0.54268,0.57758],[-0.17755,0.57751],[-0.18312,0.72006],[-0.55136,0.72023]],"oma":[[0.54689,0.54834],[1.19687,0.56074],[1.16973,0.8309],[0.54533,0.77907]]},"copy":{"size":[2080,1300],"win":[[0.44947,0.47698],[0.83824,0.47915],[0.82903,0.83625],[0.45105,0.88611]],"mac":[[0.10629,0.60736],[0.36408,0.59274],[0.38102,0.83626],[0.12258,0.8874]],"oma":[[0.85174,0.52058],[1.14704,0.51986],[1.13217,0.82022],[0.84344,0.82888]]},"copy-m":{"size":[1000,1600],"win":[[0.45638,0.5234],[1.12359,0.52293],[1.10698,0.75826],[0.45765,0.78108]],"mac":[[-0.08104,0.6033],[0.32861,0.59493],[0.3518,0.74857],[-0.06014,0.77399]],"oma":[[1.15117,0.54995],[1.68601,0.55003],[1.65849,0.75439],[1.1361,0.75384]]},"sound":{"size":[2080,1300],"win":[[-0.10131,0.44287],[0.22199,0.42962],[0.22778,0.78363],[-0.08995,0.76421]],"mac":[[-0.24635,0.54318],[-0.06204,0.54309],[-0.07254,0.72826],[-0.26012,0.7278]],"oma":[[0.25906,0.47216],[0.54316,0.45337],[0.54222,0.82187],[0.26347,0.78281]]},"sound-m":{"size":[1000,1600],"win":[[-0.71083,0.47751],[-0.06724,0.47159],[-0.05551,0.72995],[-0.68746,0.71876]],"mac":[[-1.0198,0.55124],[-0.64429,0.55133],[-0.66161,0.69107],[-1.04397,0.69252]],"oma":[[0.00234,0.50259],[0.54262,0.49382],[0.54173,0.75429],[0.01137,0.72887]]},"mic":{"size":[2080,1300],"win":[[0.74666,0.33548],[1.08968,0.3676],[1.08308,0.72705],[0.74348,0.7503]],"mac":[[0.41787,0.45362],[0.63402,0.46945],[0.6561,0.71167],[0.4381,0.73266]],"oma":[[1.09646,0.41364],[1.3781,0.41872],[1.36986,0.71983],[1.09068,0.72449]]},"mic-m":{"size":[1000,1600],"win":[[0.96905,0.44939],[1.60439,0.46506],[1.58988,0.7145],[0.96215,0.72886]],"mac":[[0.4,0.5317],[0.7805,0.5388],[0.8154,0.70144],[0.4304,0.71547]],"oma":[[1.61951,0.49657],[2.15949,0.49746],[2.14076,0.71143],[1.60676,0.71249]]},"phone":{"size":[2080,1300],"win":[[0.23667,0.37672],[0.60904,0.36326],[0.6068,0.71986],[0.24169,0.70767]],"mac":[[0.03977,0.4835],[0.23556,0.48431],[0.23168,0.6729],[0.03178,0.67449]],"oma":[[0.64024,0.40701],[1.00105,0.38269],[0.9905,0.74748],[0.63772,0.71888]],"phone":[[0.59789,0.75547],[0.6556,0.76075],[0.64721,0.97166],[0.58846,0.96091]]},"phone-m":{"size":[1000,1600],"win":[[-0.16453,0.44134],[0.62485,0.4345],[0.6222,0.72431],[-0.15113,0.71647]],"mac":[[-0.59503,0.52817],[-0.16487,0.52917],[-0.17222,0.68631],[-0.61171,0.68942]],"oma":[[0.68963,0.47006],[1.41914,0.45554],[1.39959,0.74543],[0.68611,0.72296]],"phone":[[0.60339,0.75959],[0.72316,0.76384],[0.70693,0.93645],[0.58482,0.92826]]},"night":{"size":[2080,1300],"win":[[0.34983,0.55701],[0.62278,0.55701],[0.62122,0.79994],[0.35174,0.79994]],"mac":[[0.16974,0.62611],[0.32385,0.62224],[0.32678,0.77021],[0.17112,0.77861]],"oma":[[0.6423,0.58437],[0.86856,0.58872],[0.86425,0.81211],[0.64071,0.79772]]},"night-m":{"size":[1000,1600],"win":[[0.21241,0.55864],[0.78759,0.55864],[0.78394,0.75861],[0.21606,0.75861]],"mac":[[-0.16805,0.61552],[0.1559,0.61233],[0.16234,0.73414],[-0.16485,0.74105]],"oma":[[0.82839,0.58115],[1.30655,0.58474],[1.29712,0.76863],[0.82472,0.75678]]}}/*end*/;
const ARROW = '<svg class="arrow" viewBox="0 0 24 24"><path d="M4 2l16 9.500-7.200 1.600L9 20z"/></svg>', sets = {};
class Scene {
  constructor(el) {
    this.el = el; this.name = el.dataset.set; this.names = el.dataset.screens.split(' '); this.plate = $('.plate', el); this.seen = false; this.run = 0; this.hand = 0;
    onLang.push(() => this.ready && this.build());
    new ResizeObserver(() => this.ready && this.size()).observe(el);
    new IntersectionObserver(([e]) => { if (e.isIntersecting) this.load(); }, { rootMargin: '120% 0px' }).observe(el);
    new IntersectionObserver(([e]) => { const v = e.isIntersecting; if (e.intersectionRatio > .3) el.classList.add('in'); if (v === this.seen) return; this.seen = v; if (v) this.start(); else this.run++; }, { threshold: [0, .1, .35] }).observe(el);
    el.addEventListener('pointermove', e => { if (e.pointerType === 'mouse' && this.free && this.ready) this.follow(e); });
    el.addEventListener('pointerleave', () => { this.hand = 0; });
  }
  load() { if (!this.ready) { this.ready = true; this.build(); } }
  get tall() { return this.el.clientWidth / this.el.clientHeight < .8; }
  build() {
    const key = this.name + (this.tall ? '-m' : ''); this.key = key; this.data = PLATES[key]; this.run++; this.el.classList.remove('asleep');
    const dark = this.name === 'night' ? `<img class="dark" src="site/img/dark${this.tall ? '-m' : ''}.webp" alt="">` : '';
    this.plate.innerHTML = `<img src="site/img/${key}.webp" alt="">${dark}`;
    this.desk = Desk.build(this.plate, this.names, lang, { memo: this.name === 'mic', music: this.name === 'sound', toast: this.name === 'phone' });
    this.plate.insertAdjacentHTML('beforeend', `<img class="fly" src="site/img/lamp.webp" alt="">${ARROW}`); this.arrow = $('.arrow', this.plate); this.fly = $('.fly', this.plate); this.on = ''; this.pos = null;
    this.size(true); (STORY[this.name].setup || (() => {}))(this); if (this.seen) this.start();
  }
  size(fresh) {
    if (!fresh && this.key !== this.name + (this.tall ? '-m' : '')) { this.build(); return; }
    const w = this.el.clientWidth, h = this.el.clientHeight, [a, b] = this.data.size, k = Math.max(w / a, h / b); this.W = a * k; this.H = b * k;
    this.plate.style.cssText = `width:${this.W}px;height:${this.H}px;margin-left:${-this.W / 2}px`; this.desk.fit(this.data, this.W, this.H); this.push(); if (this.pos) this.put(...this.pos);
  }
  push() { const r = this.el.getBoundingClientRect(), k = clamp((innerHeight - r.top) / (innerHeight + r.height)); if (!calm) this.plate.style.transform = `scale(${(1 + .07 * k).toFixed(4)})`; }
  // The arrow lives at (x, y), as fractions of the picture, and is always on the nearest screen.
  put(x, y) { this.pos = [x, y]; const p = this.desk.snap(x * this.W, y * this.H), s = clamp(this.W / 1500, .75, 1.5); this.arrow.style.transform = `translate(${p.x}px,${p.y}px) scale(${s})`; if (p.name !== this.on) { const first = !this.on; this.on = p.name; if (!first || this.hand) this.enter(p.name); } }
  enter(name) { const el = this.desk.screens[name].el; el.classList.add('live'); clearTimeout(el.off); el.off = setTimeout(() => el.classList.remove('live'), 260); STORY[this.name].enter?.(this, name); }
  spot(name, u, v) { const [x, y] = this.desk.spot(name, u, v); return [x / this.W, y / this.H]; }
  follow(e) { const r = this.plate.getBoundingClientRect(); this.hand = performance.now(); this.put((e.clientX - r.left) / r.width, (e.clientY - r.top) / r.height); }
  get free() { return !!STORY[this.name].free; }
  start() { if (!this.ready) return; const id = ++this.run, live = () => id === this.run; if (calm) { STORY[this.name].still?.(this); return; } STORY[this.name].play(this, live); }
  tween(ms, live, f) { return new Promise(done => { const t0 = performance.now(), tick = now => { if (!live()) return done(); const k = clamp((now - t0) / ms); f(ease(k)); if (k < 1) requestAnimationFrame(tick); else done(); }; requestAnimationFrame(tick); }); }
  async move(name, u, v, ms, live) { const a = this.pos || this.spot(name, u, v), b = this.spot(name, u, v), id = this.key; await this.tween(ms, () => live() && id === this.key, k => { if (!this.hand || performance.now() - this.hand > 2500) this.put(mix(a[0], b[0], k), mix(a[1], b[1], k) - Math.sin(k * Math.PI) * .012); }); }
  screen(name) { return this.desk.screens[name].el; }
  // Carries the photo from one element on one screen to another element on another screen.
  async carry(from, a, to, b, ms, live) {
    const f = this.fly; f.style.visibility = 'visible';
    await this.tween(ms, live, k => { const A = this.desk.quad(from, a), B = this.desk.quad(to, b), w = mix(a.offsetWidth, b.offsetWidth, k), h = mix(a.offsetHeight, b.offsetHeight, k), up = Math.sin(k * Math.PI) * this.H * .035; f.style.width = w + 'px'; f.style.height = h + 'px'; Desk.lay(f, w, h, Desk.blend(A, B, k).map(([x, y]) => [x, y - up])); });
    f.style.visibility = 'hidden';
  }
  async type(el, text, live, ms = 62) { const all = [...text]; for (let i = 0; i <= all.length && live(); i++) { el.textContent = all.slice(0, i).join(''); await sleep(ms * (.6 + Math.random() * .8)); } }
}
// Moves the bars of a sound wave while `loud()` is true.
function hum(scene, bars, live, loud) { let v = 0; const tick = now => { if (!live()) return; v += ((loud() ? 1 : 0) - v) * .09; bars.forEach((b, i) => { b.style.transform = `scaleY(${.07 + v * .9 * Math.abs(Math.sin(now / 310 + i * .62) * Math.sin(now / 190 + i * 1.7) * Math.cos(i * .21 + now / 900))})`; }); requestAnimationFrame(tick); }; requestAnimationFrame(tick); }
let stick = true;
const roam = async (s, live, stops) => { while (live()) for (const [n, u, v, wait] of stops) { await s.move(n, u, v, 1500, live); if (!live()) return; await sleep(wait); } };
const STORY = {
  hero: { free: true, setup: s => s.put(...s.spot(s.tall ? 'win' : 'mac', .62, .5)), enter: (s, n) => cmd(s, n), play: (s, live) => roam(s, live, s.tall ? [['win', .8, .4, 900], ['mac', .7, .6, 1100], ['win', .5, .7, 700], ['oma', .12, .5, 2000]] : [['win', .3, .62, 700], ['win', .82, .4, 300], ['oma', .5, .55, 2300], ['win', .5, .75, 500], ['mac', .55, .5, 1300]]) },
  edge: { free: true, setup: s => s.put(...s.spot('win', .6, .5)), enter: (s, n) => cmd(s, n), play: (s, live) => roam(s, live, [['win', .86, .42, 300], ['oma', s.tall ? .28 : .42, .5, 2400], ['win', .7, .7, 1100]]) },
  copy: {
    setup: s => { s.put(...s.spot('mac', .7, .8)); if (calm) s.screen('win').classList.add('has'); },
    async play(s, live) {
      const mac = s.screen('mac'), win = s.screen('win'), from = $('.photos main img', mac), to = $('.well', win); win.classList.remove('has'); mac.classList.remove('sel'); s.fly.style.visibility = 'hidden';
      while (live()) {
        await s.move('mac', .56, .52, 1000, live); if (!live()) return; mac.classList.add('sel'); await sleep(550);
        const go = s.carry('mac', from, 'win', to, 1500, live); s.move('win', .72, .5, 1500, live); await go; if (!live()) return;
        win.classList.add('has'); s.enter('win'); mac.classList.remove('sel'); await sleep(3000); if (!live()) return; win.classList.remove('has'); await s.move('mac', .74, .82, 1300, live); await sleep(300);
      }
    } },
  sound: {
    setup: s => { s.put(...s.spot('oma', .5, .55)); s.el.dataset.on = 'oma'; tellStick(); },
    play(s, live) { hum(s, $$('.song .wave i', s.screen('oma')), live, () => stick || s.on === 'oma'); waves(s, live); return roam(s, live, [['oma', .55, .6, 1900], ['win', s.tall ? .9 : .8, .5, 2600]]); } },
  mic: {
    setup: s => { s.put(...s.spot('mac', .82, .84)); $('.say', s.plate).textContent = Desk.WORDS[lang].say; },
    async play(s, live) { let loud = true; const say = $('.say', s.plate); hum(s, $$('.memo .wave i', s.plate), live, () => loud); while (live()) { say.textContent = ''; loud = true; await sleep(500); await s.type(say, Desk.WORDS[lang].say, live, lang === 'zh' ? 130 : 48); loud = false; await sleep(2600); } } },
  phone: {
    setup: s => { s.put(...s.spot('win', .45, .5)); if (calm) $('.toast', s.plate).classList.add('show', 'full'); },
    async play(s, live) {
      const ph = s.screen('phone'), toast = $('.toast', s.plate); toast.classList.remove('show', 'full'); ph.classList.remove('done'); s.fly.style.visibility = 'hidden';
      while (live()) { await sleep(1100); if (!live()) return; toast.classList.add('show'); await sleep(450); if (!live()) return; await s.carry('phone', $('.pic', ph), 'win', $('img', toast), 1300, live); if (!live()) return; toast.classList.add('full'); ph.classList.add('done'); await sleep(3200); if (!live()) return; toast.classList.remove('show', 'full'); ph.classList.remove('done'); await sleep(700); }
    } },
  night: { setup: s => { s.put(...s.spot('win', .55, .6)); night(0); }, async play(s, live) { if (s.pressed) return; await sleep(1500); for (const n of [1, 2]) { if (!live() || s.pressed) return; $('#keys').classList.add('hit'); await sleep(170); $('#keys').classList.remove('hit'); night(n); await sleep(3600); } } },
};
let typing = 0;
async function cmd(s, name) { const el = $('.cmd', s.plate); if (!el || calm) return; const id = ++typing; if (name === 'oma') { await sleep(260); if (id === typing) await s.type(el, t.cmd, () => id === typing); } else el.textContent = ''; }
// Rings from the headphones while something is playing.
function waves(s, live) {
  $('.waves', s.plate)?.remove(); const c = document.createElement('canvas'), g = c.getContext('2d'); c.className = 'waves'; c.width = 1040; c.height = Math.round(1040 * s.H / s.W); s.plate.append(c);
  const at = s.tall ? [[.703, .715], [.918, .715]] : [[.632, .843], [.746, .865]], R = s.tall ? 230 : 130; let v = 0;
  const tick = now => { if (!live()) { c.remove(); return; } v += ((stick || s.on === 'oma' ? 1 : 0) - v) * .08; g.clearRect(0, 0, c.width, c.height); g.lineWidth = s.tall ? 7 : 4; g.lineCap = 'round'; for (const [side, [x, y]] of at.entries()) for (let i = 0; i < 3; i++) { const k = (now / 1700 + i / 3) % 1, a = side ? 0 : Math.PI; g.globalAlpha = Math.sin(k * Math.PI) * .9 * v; g.strokeStyle = '#6ff0bb'; g.beginPath(); g.arc(x * c.width, y * c.height, 20 + k * R, a - .62, a + .62); g.stroke(); } requestAnimationFrame(tick); };
  requestAnimationFrame(tick);
}
const stickBtn = $('#stick'); function tellStick() { stickBtn.setAttribute('aria-checked', stick); $('#stickSay').textContent = stick ? t.stickOn : t.stickOff; }
onLang.push(tellStick); stickBtn.onclick = () => { stick = !stick; tellStick(); };
let step = 0; const keyBtn = $('#keys');
function night(n) {
  step = n; const s = sets.night; $('#key').textContent = n === 1 ? 'P' : 'L'; $('#keySay').textContent = [t.keyL, `${t.locked} ${t.keyP}`, `${t.lit} ${t.keyL}`][n]; if (!s?.desk) return; clearTimeout(s.off);
  for (const x of Object.values(s.desk.screens)) { x.el.classList.toggle('locked', n > 0); if (n !== 1) x.el.classList.remove('asleep'); }
  if (n === 1) s.off = setTimeout(() => { s.el.classList.add('asleep'); for (const x of Object.values(s.desk.screens)) x.el.classList.add('asleep'); }, calm ? 0 : 1000); else s.el.classList.remove('asleep'); s.arrow.style.opacity = n ? 0 : 1; if (n === 2) s.off = setTimeout(() => night(0), 5000);
}
keyBtn.onclick = () => { sets.night.pressed = true; night(step === 1 ? 2 : 1); };
for (const el of $$('.set')) sets[el.dataset.set] = new Scene(el);

/* Scrolling ------------------------------------------------------------- */
{
  const nav = $('#nav'), hero = $('#hero'), items = $$('.pain li'); let due = false;
  const draw = () => { due = false; nav.classList.toggle('solid', scrollY > hero.offsetHeight - 70); for (const s of Object.values(sets)) if (s.seen && s.ready) s.push(); for (const li of items) { const y = li.getBoundingClientRect().top / innerHeight; if (y < 1.1 && y > -.3) $('span', li)?.style.setProperty('--p', calm ? 1 : clamp((.66 - y) / .16)); } };
  addEventListener('scroll', () => { if (!due) { due = true; requestAnimationFrame(draw); } }, { passive: true }); onLang.push(draw);
}

/* Film ------------------------------------------------------------------- */
{
  const film = $('#filmVideo'), play = $('#play'); let used = false;
  const go = () => { used = true; film.controls = true; play.hidden = true; film.play().catch(() => {}); };
  play.onclick = () => { go(); film.focus(); }; $('#watch').addEventListener('click', go); film.onended = () => { play.hidden = false; film.controls = false; };
  onLang.push(() => { const src = `site/film-${lang}.mp4`; if (film.getAttribute('src') === src) return; film.poster = `site/film-${lang}.jpg`; film.src = src; film.controls = false; play.hidden = false; if (used) film.load(); });
}

/* Pairing code ----------------------------------------------------------- */
{
  const codes = $$('#codes code'), final = '7F3A 91C4 E80B', hex = '0123456789ABCDEF'; codes.forEach(c => { c.textContent = final; });
  const io = new IntersectionObserver(async ([e]) => { if (!e.isIntersecting || calm) return; io.disconnect(); for (let i = 0; i <= final.length; i++) { const s = [...final].map((c, n) => n < i || c === ' ' ? c : hex[Math.random() * 16 | 0]).join(''); codes.forEach(c => { c.textContent = s; }); await sleep(70); } }, { threshold: .6 }); io.observe($('#codes'));
}

/* Arrange the screens ---------------------------------------------------- */
{
  const board = $('#board'), small = matchMedia('(max-width: 640px)'), tiles = {}; let at, C, R = 3;
  const near = (a, b) => Math.abs(at[a][0] - at[b][0]) + Math.abs(at[a][1] - at[b][1]) === 1;
  const place = (id, x, y) => { x = clamp(x, 0, C - 1); y = clamp(y, 0, R - 1); const there = Object.keys(at).find(k => k !== id && at[k][0] === x && at[k][1] === y); if (there) at[there] = at[id]; at[id] = [x, y]; draw(); };
  for (const id of ['mac', 'win', 'oma', 'pc']) {
    const el = tiles[id] = document.createElement('button'); el.type = 'button'; el.className = 'tile'; el.innerHTML = '<span><b></b><small></small></span>'; board.append(el); let grab = null;
    el.onpointerdown = e => { if (e.button) return; el.setPointerCapture(e.pointerId); grab = [e.clientX - el.offsetLeft, e.clientY - el.offsetTop]; el.classList.add('drag'); };
    el.onpointermove = e => { if (!grab) return; el.style.left = clamp(e.clientX - grab[0], 0, board.clientWidth - el.offsetWidth) + 'px'; el.style.top = clamp(e.clientY - grab[1], 0, board.clientHeight - el.offsetHeight) + 'px'; };
    el.onpointerup = el.onpointercancel = () => { if (!grab) return; grab = null; const x = Math.round(el.offsetLeft / board.clientWidth * C), y = Math.round(el.offsetTop / board.clientHeight * R); el.classList.remove('drag'); el.style.left = el.style.top = ''; place(id, x, y); };
    el.onkeydown = e => { const d = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[e.key]; if (d) { e.preventDefault(); place(id, at[id][0] + d[0], at[id][1] + d[1]); } };
  }
  function draw() {
    const ids = Object.keys(at), reach = new Set(['win']); for (let i = 0; i < 4; i++) for (const a of [...reach]) for (const b of ids) if (near(a, b)) reach.add(b);
    $$('.joint', board).forEach(j => j.remove()); board.style.setProperty('--c', C); board.style.setProperty('--r', R);
    for (const id of ids) { const el = tiles[id], [n, k] = t.names[id]; el.style.setProperty('--x', at[id][0]); el.style.setProperty('--y', at[id][1]); el.classList.toggle('on', id === 'win'); el.classList.toggle('off', !reach.has(id)); $('b', el).textContent = n; $('small', el).textContent = k; el.setAttribute('aria-label', t.card(n)); }
    for (const a of ids) for (const b of ids) { if (!(near(a, b) && reach.has(a) && (at[b][0] > at[a][0] || at[b][1] > at[a][1]))) continue; const j = document.createElement('i'), side = at[b][0] > at[a][0]; j.className = 'joint'; j.style.cssText = side ? `left:calc(${at[b][0]}*100%/${C} - 3px);top:calc((${at[b][1]} + .28)*100%/${R});width:6px;height:calc(44%/${R})` : `top:calc(${at[b][1]}*100%/${R} - 3px);left:calc((${at[b][0]} + .3)*100%/${C});height:6px;width:calc(40%/${C})`; board.append(j); }
    const lost = ids.filter(i => !reach.has(i)).map(i => t.names[i][0]); $('#state').textContent = lost.length ? t.apart(lost.join(t.and)) : t.all;
  }
  const reset = () => { C = small.matches ? 3 : 5; at = small.matches ? { mac: [0, 1], win: [1, 1], oma: [2, 1], pc: [2, 2] } : { mac: [1, 1], win: [2, 1], oma: [3, 1], pc: [4, 2] }; draw(); };
  small.addEventListener('change', reset); onLang.push(() => at ? draw() : reset());
}

/* Screenshots ------------------------------------------------------------ */
{
  const img = $('#shot'), tabs = $$('#shots button'); let now = 'main-device';
  const show = id => { now = id; const src = `screenshot/${id}${lang === 'zh' ? '' : '-en'}.png`; img.alt = t.shots[id]; for (const b of tabs) b.setAttribute('aria-pressed', b.dataset.shot === id); if (img.getAttribute('src') !== src) { img.style.opacity = 0; img.onload = img.onerror = () => { img.style.opacity = 1; }; img.src = src; } };
  tabs.forEach(b => { b.onclick = () => show(b.dataset.shot); }); onLang.push(() => show(now));
}

/* Downloads -------------------------------------------------------------- */
{
  const ua = navigator.userAgent, os = /Android|iPhone|iPad/.test(ua) ? '' : /Windows/.test(ua) ? 'win' : /Mac OS X/.test(ua) && navigator.maxTouchPoints < 2 ? 'mac' : /Linux/.test(ua) ? 'linux' : ''; let version = '';
  $$('#packages article').forEach(a => a.classList.toggle('mine', a.dataset.os === os)); const tell = () => { if (version) $('#ver').textContent = t.version(version); }; onLang.push(tell);
  // Without this answer the links still lead to the latest release page.
  fetch('https://api.github.com/repos/jacksonlin-infra/deskskim/releases/latest').then(r => r.ok ? r.json() : null).then(info => {
    if (!info) return; version = String(info.tag_name).replace(/^v/, ''); tell();
    for (const a of $$('#packages a')) { const file = info.assets.find(f => new RegExp(a.dataset.file).test(f.name)); if (file && file.browser_download_url.startsWith('https://github.com/jacksonlin-infra/deskskim/')) a.href = file.browser_download_url; }
  }).catch(() => {});
}
setLang(lang);
})();
