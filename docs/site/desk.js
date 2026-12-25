// SPDX-License-Identifier: GPL-2.0-only
// Puts live screens onto the rendered desk. Used by the website and by the film.
window.Desk = (() => {
'use strict';
const SIZE = { win: [1280, 720], mac: [1280, 800], oma: [1280, 800], phone: [390, 849] };
const clamp = (v, a = 0, b = 1) => Math.max(a, Math.min(b, v)), mix = (a, b, k) => a + (b - a) * k;
// The projective map from a w x h rectangle to four corners (top left, top right, bottom right, bottom left).
function solve(w, h, q) {
  const [[x0, y0], [x1, y1], [x2, y2], [x3, y3]] = q, dx1 = x1 - x2, dx2 = x3 - x2, sx = x0 - x1 + x2 - x3, dy1 = y1 - y2, dy2 = y3 - y2, sy = y0 - y1 + y2 - y3;
  const det = dx1 * dy2 - dx2 * dy1, g = (sx * dy2 - dx2 * sy) / det, k = (dx1 * sy - sx * dy1) / det;
  return [(x1 - x0 + g * x1) / w, (x3 - x0 + k * x3) / h, x0, (y1 - y0 + g * y1) / w, (y3 - y0 + k * y3) / h, y0, g / w, k / h];
}
const at = (m, x, y) => { const d = m[6] * x + m[7] * y + 1; return [(m[0] * x + m[1] * y + m[2]) / d, (m[3] * x + m[4] * y + m[5]) / d]; };
function back(m, X, Y) { // From the picture to screen coordinates.
  const a = m[0] - X * m[6], b = m[1] - X * m[7], c = X - m[2], d = m[3] - Y * m[6], e = m[4] - Y * m[7], f = Y - m[5], det = a * e - b * d;
  return [(c * e - b * f) / det, (a * f - c * d) / det];
}
const css = m => `matrix3d(${m[0]},${m[3]},0,${m[6]},${m[1]},${m[4]},0,${m[7]},0,0,1,0,${m[2]},${m[5]},0,1)`;
const rect = (m, x, y, w, h) => [at(m, x, y), at(m, x + w, y), at(m, x + w, y + h), at(m, x, y + h)];
const blend = (a, b, k) => a.map((p, i) => [mix(p[0], b[i][0], k), mix(p[1], b[i][1], k)]);

/* What is on the screens ------------------------------------------------- */
const WORDS = {
  en: { deck: 'Autumn launch', slide: 'Halo', sub: 'A lamp that knows when you are done.', drop: 'Paste a photo', photos: 'Photos', lib: ['Library', 'Halo', 'Studio', 'Shared'], file: 'halo-hero.jpg', music: 'Now playing', song: 'Slow Afternoon', by: 'Paper Lanterns', memo: 'Dictation', say: 'Moving the launch review to Thursday. Everyone gets the new deck tonight.', on: 'Connected', up: 'Send to computer', pick: 'Choose photos or files', saved: 'Saved on the computer', scan: 'Studio-PC', got: 'halo-hero.jpg', recv: 'From the phone', lock: 'Locked', day: 'Thursday, October 16', code: 'Pairing code', same: 'Codes match', chat: ['Can I see the new photo?', 'One second'], note: 'Launch notes' },
  zh: { deck: '秋季发布会', slide: 'Halo 台灯', sub: '你忙完了，它就暗下来。', drop: '把照片粘贴到这里', photos: '照片', lib: ['图库', 'Halo', '棚拍', '共享'], file: 'halo-主图.jpg', music: '正在播放', song: '慢下来的下午', by: '纸灯笼', memo: '听写', say: '发布会评审改到周四，新的演示稿今晚发给大家。', on: '已连接', up: '发到电脑', pick: '选择照片或文件', saved: '已保存到电脑', scan: 'Studio-PC', got: 'halo-主图.jpg', recv: '来自手机', lock: '已锁定', day: '10 月 16 日，星期四', code: '配对码', same: '配对码一致', chat: ['新照片能看看吗？', '马上'], note: '发布会记录' },
};
const wave = n => `<div class="wave">${'<i></i>'.repeat(n)}</div>`;
const art = '<svg class="art" viewBox="0 0 100 100"><defs><linearGradient id="sa" x1="0" y1="0" x2="0" y2="1"><stop stop-color="#ffcf9c"/><stop offset="1" stop-color="#ef6a55"/></linearGradient></defs><path fill="url(#sa)" d="M0 0h100v100H0z"/><circle cx="62" cy="44" r="21" fill="#fff4dc"/><path fill="#7a3fae" d="M0 66c22-14 40 6 62-4s28-6 38 0v38H0z"/><path fill="#35197a" d="M0 82c26-10 48 4 70-3s22-4 30 0v21H0z"/></svg>';
const lock = L => `<div class="lock"><b>21:06</b><span>${L.day}</span><em>${L.lock}</em></div><div class="off"></div><div class="rim"></div>`;
const bar = title => `<header><i></i><i></i><i></i><b>${title}</b></header>`;
const SCREEN = {
  win: (img, L, o) => `<img class="wp" src="${img}wall-win.webp" alt=""><section class="w deck"><header><b>${L.deck}</b><u></u><u></u><u></u></header><aside><i class="t1"></i><i class="t2 on"></i><i class="t3"></i><i class="t4"></i></aside><main><h5>${L.slide}</h5><p>${L.sub}</p><div class="well"><span>${L.drop}</span><img src="${img}lamp.webp" alt=""></div></main></section>${o.toast ? `<div class="toast"><img src="${img}lamp.webp" alt=""><b>${L.recv}</b><span>${L.got}</span></div>` : ''}<nav class="task"><i></i><i></i><i></i><img src="${img}../icon.png" alt=""><i></i><i></i></nav>${lock(L)}`,
  mac: (img, L, o) => `<img class="wp" src="${img}wall-mac.webp" alt=""><div class="menu"><i></i><i></i><i></i><i></i><u></u></div>${o.memo ? `<section class="w memo">${bar(L.memo)}<p class="say"></p>${wave(44)}</section>` : `<section class="w photos">${bar(L.photos)}<aside>${L.lib.map((x, i) => `<span class="${i === 1 ? 'on' : ''}">${x}</span>`).join('')}</aside><main><img src="${img}lamp.webp" alt=""></main></section>`}<nav class="dock"><i></i><i></i><i></i><i></i><i></i><i></i></nav>${lock(L)}`,
  oma: (img, L, o) => `<img class="wp" src="${img}wall-oma.webp" alt=""><div class="way"><span>1 &nbsp;2 &nbsp;3</span><span>21:06</span><span>wifi &nbsp;82%</span></div>${o.music ? `<div class="tiles one"><div class="song">${art}<div><small>${L.music}</small><b>${L.song}</b><span>${L.by}</span></div>${wave(48)}</div></div>` : `<div class="tiles"><pre><s>~/halo</s> git status
<q>On branch launch</q>
<s>~/halo</s> npm run build
<em>  built in 1.4s</em>
<s>~/halo</s> <span class="cmd"></span><b class="caret"></b></pre><div class="meter"><i style="--v:72%"></i><i style="--v:44%"></i><i style="--v:58%"></i><i style="--v:31%"></i></div><pre class="code"><q>const</q> halo = <s>lamp</s>({
  glow: <em>0.8</em>,
  dim: <em>'at rest'</em>,
})</pre></div>`}${lock(L)}`,
  phone: (img, L) => `<div class="ph"><small>10:24</small><header><img src="${img}../icon.png" alt=""><b>${L.scan}</b><span>${L.on}</span></header><h5>${L.up}</h5><img class="pic" src="${img}lamp.webp" alt=""><div class="go">${L.pick}</div><p>${L.saved}</p></div>`,
};
// Builds the screens inside `plate`. Call `fit` whenever its size changes.
function build(plate, names, lang, { img = 'site/img/', ...options } = {}) {
  const screens = {};
  for (const name of names) { const el = document.createElement('div'); el.className = `glass g-${name}`; el.style.cssText = `width:${SIZE[name][0]}px;height:${SIZE[name][1]}px`; el.innerHTML = SCREEN[name](img, WORDS[lang], options); plate.append(el); screens[name] = { el, w: SIZE[name][0], h: SIZE[name][1] }; }
  function fit(corners, W, H) { for (const [name, s] of Object.entries(screens)) { s.q = corners[name].map(([x, y]) => [x * W, y * H]); s.m = solve(s.w, s.h, s.q); s.el.style.transform = css(s.m); } }
  // The nearest place on any screen to a point in the picture.
  function snap(x, y, pad = 14) { let best = null; for (const [name, s] of Object.entries(screens)) { if (name === 'phone') continue; const [u, v] = back(s.m, x, y), uu = clamp(u, pad, s.w - pad), vv = clamp(v, pad, s.h - pad), [X, Y] = at(s.m, uu, vv), d = Math.hypot(X - x, Y - y); if (!best || d < best.d) best = { name, u: uu, v: vv, x: X, y: Y, d }; } return best; }
  const spot = (name, u, v) => at(screens[name].m, u * screens[name].w, v * screens[name].h);
  // Where an element inside a screen sits, in that screen's own pixels.
  function inside(name, el) { let x = 0, y = 0, e = el; while (e && e !== screens[name].el) { x += e.offsetLeft; y += e.offsetTop; e = e.offsetParent; } return [x, y, el.offsetWidth, el.offsetHeight]; }
  const quad = (name, el) => rect(screens[name].m, ...inside(name, el));
  return { screens, fit, snap, spot, quad };
}
// Lays a w x h element over four corners.
const lay = (el, w, h, q) => { el.style.transform = css(solve(w, h, q)); };
return { build, lay, blend, solve, at, css, clamp, mix, WORDS, SIZE };
})();
