// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
'use strict';

/* Every text of the page: Chinese for phones set to Chinese, English for all others. {0} and {1} are filled in. */
const words = {
  connected: ['已连接', 'Connected'],
  disconnected: ['未连接', 'Not connected'],
  connecting: ['正在连接', 'Connecting'],
  reconnecting: ['正在重新连接', 'Reconnecting'],

  toComputer: ['发到电脑', 'Send to computer'],
  choose: ['选择照片或文件', 'Choose photos or files'],
  savedInDownloads: ['保存到电脑的「下载 / {0}」。', 'Saved to “Downloads / {0}” on the computer.'],
  savedInFolder: ['保存到电脑的「{0}」文件夹。', 'Saved to the “{0}” folder on the computer.'],
  keepOpen: ['传输时不要锁屏，也不要切到别的 App。', 'Keep the screen on and stay on this page during transfers.'],
  fromComputer: ['电脑发来的文件', 'Files from the computer'],
  empty: ['还没有文件。在电脑上把文件拖到「手机」卡片，就会出现在这里。',
    'No files yet. On the computer, drag files onto the “Phone” card and they appear here.'],
  leave: ['断开', 'Disconnect'],
  leaveNow: ['还有文件没传完。断开后需要重新发送。', 'Some files are still transferring. If you disconnect, they must be sent again.'],

  cancel: ['取消', 'Cancel'],
  retry: ['重试', 'Try again'],
  download: ['下载', 'Download'],
  view: ['查看', 'View'],
  nameOf: ['{0} {1}', '{0} {1}'],
  progressOf: ['{0} 传输进度', 'Progress of {0}'],

  moving: ['{0}%，{1}，共 {2}', '{0}%, {1} of {2}'],
  waiting: ['{0}，排队中', '{0}, waiting'],
  saved: ['已保存到电脑', 'Saved on the computer'],
  sent: ['已传到手机', 'Sent to this phone'],
  cancelled: ['已取消', 'Cancelled'],
  cancelledThere: ['已在电脑上取消', 'Cancelled on the computer'],
  tooLarge: ['超过 {0}，没有发送', 'Larger than {0}, not sent'],
  disk: ['电脑保存失败，请检查电脑的磁盘空间', 'The computer could not save it. Check its free disk space.'],
  unsent: ['没有传完，请重试', 'Not finished. Try again.'],
  source: ['电脑上的文件改过或打不开了，请在电脑上重新添加', 'The file on the computer changed or cannot be opened. Add it again on the computer.'],
  unfinished: ['没有下载完，请再点一次', 'Not finished. Tap again.'],
  busy: ['同时下载的文件太多，请等前面的传完', 'Too many downloads at once. Wait for one to finish.'],

  back: ['返回', 'Back'],
  opening: ['正在打开…', 'Opening…'],
  hold: ['长按图片，可以存到相册。', 'Touch and hold the picture to save it to your photos.'],
  noPicture: ['这张图片不能在这里显示，请下载成文件。', 'This picture cannot be shown here. Download it as a file.'],
  downloadFile: ['下载成文件', 'Download as a file'],

  connectingTitle: ['正在连接电脑…', 'Connecting to the computer…'],
  endedTitle: ['连接已结束', 'The connection has ended'],
  ended: ['要继续，请在电脑上点「显示二维码」再扫一次。', 'To continue, click “Show QR code” on the computer and scan again.'],
  endedFiles: ['没传完的文件需要重新发送。', 'Files that were not finished must be sent again.'],
  scanTitle: ['请扫电脑上的二维码', 'Scan the QR code on the computer'],
  scan: ['在电脑上点「显示二维码」，用手机相机扫一扫。', 'Click “Show QR code” on the computer and scan it with the camera of this phone.'],
  usedTitle: ['这个二维码已经用过了', 'This QR code was already used'],
  used: ['请在电脑上重新显示二维码，再扫一次。', 'Show a new QR code on the computer and scan again.'],
  usedOnce: ['一个二维码只能连一台手机。', 'Each QR code connects one phone.'],
  wrongTitle: ['二维码已失效', 'This QR code no longer works'],
  wrong: ['请扫电脑上现在显示的二维码。', 'Scan the QR code that the computer shows now.'],
  wrongTyped: ['手动输入地址的，请核对最后 6 个字符。', 'If you typed the address, check its last 6 characters.'],
  lostTitle: ['连不上电脑', 'Cannot reach the computer'],
  lost: ['请确认手机和电脑连同一个 Wi‑Fi。', 'Make sure this phone and the computer use the same Wi‑Fi.'],
  lostVpn: ['手机开了 VPN 的话，先关掉再试。', 'If this phone uses a VPN, turn it off first.'],
  again: ['重试', 'Try again'],

  browserTitle: ['请在浏览器里打开', 'Open this page in your browser'],
  inWeChat: ['微信里不能传文件。', 'Files cannot be transferred inside WeChat.'],
  inApp: ['这个 App 里不能传文件。', 'Files cannot be transferred inside this app.'],
  browserMenu: ['点右上角「…」', 'Tap “…” in the top right corner'],
  browserOpen: ['选「在浏览器打开」', 'Choose “Open in browser”'],
};
const chinese = /^zh\b/i.test(navigator.language);
const say = (key, ...values) => words[key][chinese ? 0 : 1].replace(/\{(\d)\}/g, (_, index) => values[index]);

const $ = (id) => document.getElementById(id);
const pause = (ms) => new Promise((done) => setTimeout(done, ms));

function make(tag, className) {
  const element = document.createElement(tag);
  if (className) element.className = className;
  return element;
}

function write(element, text) {
  if (element.textContent !== text) element.textContent = text;
}

// The same rounding as in the window on the computer.
function size(bytes) {
  if (bytes < 1024) return `${bytes} B`;
  const unit = bytes < 1024 ** 2 ? 1 : bytes < 1024 ** 3 ? 2 : 3;
  return `${(bytes / 1024 ** unit).toFixed(1).replace(/\.0$/, '')} ${['KB', 'MB', 'GB'][unit - 1]}`;
}

function percentOf(bytes, total) {
  return total ? Math.min(100, Math.floor(bytes / total * 100)) : 100;
}

// Names come from other people's files: they are only ever set as text.
function fillName(element, name) {
  const letters = Array.from(name);
  const cut = Math.max(letters.length - 8, Math.ceil(letters.length / 2));
  const box = make('span', 'fname');
  for (const part of [letters.slice(0, cut), letters.slice(cut)]) {
    const span = make('span');
    span.textContent = part.join('');
    box.append(span);
  }
  element.replaceChildren(box);
}

/* One page with four views */
let view = 'message';
function show(next) {
  view = next;
  for (const id of ['message', 'transfer', 'picture', 'browser']) $(id).hidden = id !== next;
  $('top').hidden = next === 'picture' || next === 'browser';
  drawKeep();
}

function showLink(key) {
  write($('link'), say(key));
  $('link').classList.toggle('live', key === 'connected');
}

function tell(title, advice, detail, retry = false) {
  $('message').classList.remove('waiting');
  write($('title'), say(title));
  write($('advice'), advice ? say(advice) : '');
  $('detail').hidden = !detail;
  write($('detail'), detail ? say(detail) : '');
  $('again').hidden = !retry;
  showLink('disconnected');
  show('message');
  scrollTo(0, 0);
}

let ended = false;
let unheard = false; // It ended because the computer did not answer, which can still change.
function finish(silent = false) {
  if (ended) return;
  ended = true;
  unheard = silent;
  if (sending) sending.request.abort();
  tell('endedTitle', 'ended', 'endedFiles');
}

/* A file in either list */
function addRow(name) {
  const row = { item: make('div', 'item'), name };
  const line = make('div', 'line');
  const text = make('div');
  const title = make('div');
  const note = make('p', 'num');
  const button = make('button', 'do');
  const bar = make('div', 'bar');
  const fill = make('i');
  fillName(title, name);
  text.append(title, note);
  button.type = 'button';
  button.addEventListener('click', () => row.press());
  line.append(text, button);
  bar.setAttribute('role', 'progressbar');
  bar.setAttribute('aria-valuemin', '0');
  bar.setAttribute('aria-valuemax', '100');
  bar.setAttribute('aria-label', say('progressOf', name));
  bar.append(fill);
  row.item.append(line, bar);
  // tone: '', 'done' or 'bad'. percent: null without a progress bar. action: a text, or nothing for no button.
  row.draw = ({ note: words, tone = '', percent = null, action, main = false }) => {
    write(note, words);
    note.className = `num ${tone}`;
    bar.hidden = percent === null;
    fill.style.width = `${percent || 0}%`;
    bar.setAttribute('aria-valuenow', percent || 0);
    button.hidden = !action;
    if (!action) return;
    write(button, say(action));
    button.setAttribute('aria-label', say('nameOf', say(action), name));
    button.classList.toggle('get', main);
  };
  return row;
}

function progress(bytes, total) {
  const percent = percentOf(bytes, total);
  return { note: say('moving', percent, size(bytes), size(total)), percent, action: 'cancel' };
}

/* Files to the computer, one after another. Finished ones move below those that still wait. */
let limit = 0;
let results = {}; // What the computer says about uploads, by key.
let sending = null;
const queue = [];
const uploads = $('uploads');

function place(row, over) {
  row.item.dataset.over = over ? '1' : '';
  const next = Array.from(uploads.children).find((item) => item !== row.item && item.dataset.over);
  uploads.insertBefore(row.item, next || null);
  uploads.hidden = false;
}

function newKey() {
  return Array.from(crypto.getRandomValues(new Uint8Array(12)), (n) => n.toString(16).padStart(2, '0')).join('');
}

$('choose').addEventListener('click', () => $('pick').click());
$('pick').addEventListener('change', () => {
  for (const file of $('pick').files) {
    const upload = { file, row: addRow(file.name) };
    if (limit && file.size > limit) settle(upload, { note: say('tooLarge', size(limit)), tone: 'bad' });
    else enqueue(upload);
  }
  $('pick').value = '';
  next();
});

function enqueue(upload) {
  upload.key = newKey();
  upload.stopped = false;
  upload.row.press = () => stop(upload);
  upload.row.draw({ note: say('waiting', size(upload.file.size)), action: 'cancel' });
  place(upload.row, false);
  queue.push(upload);
}

function settle(upload, outcome) {
  if (sending === upload) sending = null;
  upload.row.press = () => { enqueue(upload); next(); };
  upload.row.draw(outcome);
  place(upload.row, true);
  drawKeep();
}

function stop(upload) {
  const index = queue.indexOf(upload);
  if (index >= 0) {
    queue.splice(index, 1);
    settle(upload, { note: say('cancelled') });
  } else if (sending === upload && !upload.stopped) {
    upload.stopped = true;
    // Tell the computer first. If the connection just broke off, it would report a lost phone.
    Promise.race([post(`/api/cancel?key=${upload.key}`), pause(2000)]).finally(() => {
      if (sending === upload) upload.request.abort();
    });
  }
}

function next() {
  drawKeep();
  if (sending || ended || !queue.length) return;
  const upload = queue.shift();
  const request = new XMLHttpRequest();
  sending = upload;
  upload.request = request;
  request.open('POST', `/api/upload?key=${upload.key}&name=${encodeURIComponent(upload.file.name)}`);
  request.setRequestHeader('Content-Type', 'application/octet-stream');
  request.upload.onprogress = (event) => upload.row.draw(progress(event.loaded, event.total));
  request.onloadend = async () => {
    let state = request.status === 201 ? 'done' : '';
    let error = request.status && !state ? errorIn(request.responseText) : '';
    // The connection broke before an answer arrived. The computer remembers what happened.
    for (let i = 0; !request.status && !results[upload.key] && !ended && i < 4; ++i) {
      await pause(500);
      await refresh().catch(() => {});
    }
    const result = results[upload.key];
    if (!request.status && result) ({ state, error } = result);
    if (state === 'done') settle(upload, { note: say('saved'), tone: 'done' });
    else if (upload.stopped) settle(upload, { note: say('cancelled') });
    else if (state === 'cancelled' || error === 'cancelled') settle(upload, { note: say('cancelledThere') });
    else if (error === 'tooLarge') settle(upload, { note: say('tooLarge', size(limit)), tone: 'bad' });
    else settle(upload, { note: say(error === 'disk' ? 'disk' : 'unsent'), tone: 'bad', action: 'retry' });
    next();
  };
  upload.row.draw(progress(0, upload.file.size));
  request.send(upload.file);
  drawKeep();
}

function errorIn(text) {
  try { return JSON.parse(text).error; } catch { return ''; }
}

function post(address) {
  return fetch(address, { method: 'POST' }).catch(() => {});
}

/* Files from the computer. The browser saves them itself, so a large file needs no memory here. Only the computer knows
   how far such a download is, and reports it with the list. */
const offered = new Map();
let pictured = null;

function drawFiles(files) {
  const listed = new Set(files.map((file) => file.id));
  for (const [id, entry] of offered) {
    if (listed.has(id)) continue;
    entry.row.item.remove();
    offered.delete(id);
  }
  for (const file of files) {
    let entry = offered.get(file.id);
    if (!entry) {
      entry = { row: addRow(file.name), problem: '', tapped: 0, quiet: 0 };
      entry.row.press = () => (entry.file.image && !running(entry) ? look(entry) : downloadOrCancel(entry));
      offered.set(file.id, entry);
      $('files').append(entry.row.item);
    }
    if (JSON.stringify(entry.file?.download) !== JSON.stringify(file.download)) {
      entry.problem = '';
      entry.quiet = Math.min(entry.quiet, entry.tapped + 700);
    }
    entry.file = file;
    drawFile(entry);
  }
  $('empty').hidden = files.length > 0;
  drawPicture();
  drawKeep();
}

function running(entry) {
  return entry.file.download?.state === 'running';
}

function describe({ file, problem }) {
  const { state, error, bytes } = file.download || {};
  if (state === 'running') return progress(bytes, file.size);
  if (problem) return { note: say(problem), tone: 'bad' };
  if (state === 'done') return { note: say('sent'), tone: 'done' };
  if (state === 'cancelled') return { note: say('cancelled') };
  if (state === 'failed') return { note: say(error === 'source' ? 'source' : 'unfinished'), tone: 'bad' };
  return { note: size(file.size) };
}

function drawFile(entry) {
  const action = running(entry) ? 'cancel' : entry.file.image ? 'view' : 'download';
  entry.row.draw({ ...describe(entry), action, main: action !== 'cancel' });
}

const addressOf = (entry) => `/api/files/${encodeURIComponent(entry.file.id)}`;

// Asks before the browser takes over, because it would replace this page with an error or save the error as the file.
async function available(entry) {
  if (entry.asking) return false;
  entry.asking = true;
  let problem = '';
  try {
    const reply = await fetch(addressOf(entry), { method: 'HEAD' });
    if (reply.status === 401 || reply.status === 410) finish();
    else if (reply.status === 409) {
      problem = 'source';
      // A real request, so that the window on the computer shows the problem too.
      const real = await fetch(addressOf(entry));
      await real.body?.cancel();
    } else if (reply.status === 429) problem = 'busy';
    else if (!reply.ok) problem = 'unfinished';
  } catch {
    problem = 'unfinished';
  }
  entry.asking = false;
  entry.problem = problem;
  drawFile(entry);
  drawPicture();
  return !problem && !ended;
}

function downloadOrCancel(entry) {
  if (running(entry)) {
    entry.quiet = 0;
    post(`/api/cancel?file=${encodeURIComponent(entry.file.id)}`);
  } else if (performance.now() >= entry.quiet) {
    // A second tap right after the first does not fetch another copy.
    download(entry);
  }
}

async function download(entry) {
  const tapped = performance.now();
  if (!await available(entry)) return;
  entry.tapped = tapped;
  // Until the computer reports the download. It never does if the user turns down the question of the browser.
  entry.quiet = performance.now() + 3000;
  const link = make('a');
  // With a new key each time. Browsers repeat a download that was cancelled, and the computer tells by the key.
  link.href = `${addressOf(entry)}?key=${newKey()}`;
  link.download = entry.file.name;
  link.hidden = true;
  document.body.append(link);
  link.click();
  link.remove();
}

let scrolled = 0;
async function look(entry) {
  if (!await available(entry) || view !== 'transfer') return;
  pictured = entry;
  scrolled = scrollY;
  fillName($('caption'), entry.file.name);
  $('image').alt = entry.file.name;
  $('image').hidden = false;
  $('image').src = `${addressOf(entry)}?view=1`;
  write($('hint'), say('opening'));
  drawPicture();
  show('picture');
  scrollTo(0, 0);
  // The phone's own way back leads to the list instead of leaving the page, which would stop every upload.
  history.pushState('picture', '');
}
$('image').addEventListener('load', () => write($('hint'), say('hold')));
$('image').addEventListener('error', () => {
  if (!pictured) return;
  $('image').hidden = true;
  write($('hint'), say('noPicture'));
});
$('back').addEventListener('click', () => history.back());
addEventListener('popstate', () => {
  if (!pictured) return;
  const entry = pictured;
  pictured = null;
  $('image').removeAttribute('src');
  if (ended) return;
  show('transfer');
  scrollTo(0, scrolled);
  entry.row.item.querySelector('button').focus({ preventScroll: true });
});
$('save').addEventListener('click', () => downloadOrCancel(pictured));

function drawPicture() {
  if (!pictured) return;
  const { note, tone = '' } = describe(pictured);
  const active = running(pictured);
  $('progress').hidden = !pictured.file.download && !pictured.problem;
  $('progress').className = `num ${tone}`;
  write($('progress'), note);
  write($('save'), say(active ? 'cancel' : 'downloadFile'));
  $('save').classList.toggle('get', !active);
  // The computer took it off the list.
  $('save').hidden = !offered.has(pictured.file.id);
}

function moving() {
  return Boolean(sending) || queue.length > 0 || Array.from(offered.values()).some(running);
}

function drawKeep() {
  const active = moving();
  $('keep').hidden = !active || (view !== 'transfer' && view !== 'picture');
  $('calm').hidden = active;
}

/* Whether the user looks at this page. The computer shows it, so every state request says so, and leaving the page is
   reported at once. The number grows with every change, because a report can arrive after a later request. Name and
   number survive a reload, which is how the computer tells it from a closed page. They are only stored while the page is
   away: a tab opened from this one gets a copy of what is stored, and has to have a name of its own. */
function keep(values) {
  // Some apps show pages without this storage. A reload then counts as another page.
  try {
    for (const [name, value] of Object.entries(values)) sessionStorage.setItem(name, value);
  } catch { /* nothing to keep it in */ }
}
function recall(name) {
  try {
    const value = sessionStorage.getItem(name);
    sessionStorage.removeItem(name);
    return value;
  } catch {
    return null;
  }
}
const tab = recall('page') || newKey();
let turn = (Number(recall('turn')) || 0) + 1;
let following = false;
let closing = false;
const whoAsks = () => `page=${tab}&turn=${turn}`;

function depart(state) {
  if (!following || ended) return;
  ++turn;
  keep({ page: tab, turn });
  // The type matters: without it the browser hides where the report comes from, and the computer turns it down.
  navigator.sendBeacon(`/api/presence?${whoAsks()}&state=${state}`, new Blob(['{}'], { type: 'application/json' }));
}

function comeBack() {
  closing = false;
  recall('page');
  recall('turn');
  if (ended) {
    // The computer may only have been out of reach for a while.
    if (unheard) refresh().then((status) => { if (status === 200) location.reload(); }).catch(() => {});
    return;
  }
  if (!following) return;
  ++turn;
  hurry();
}

document.addEventListener('visibilitychange', () => {
  if (!document.hidden) comeBack();
  // Closing the page hides it too.
  else if (!closing) depart('hidden');
});
addEventListener('pagehide', (event) => {
  // The browser may keep the page and show it again later.
  if (event.persisted) return depart('hidden');
  closing = true;
  depart('closed');
  // Still here after all, for example because a download only looked like another page.
  setTimeout(() => {
    if (!closing) return;
    if (!document.hidden) return comeBack();
    closing = false;
    depart('hidden');
  }, 1000);
});
addEventListener('pageshow', (event) => { if (event.persisted) comeBack(); });
addEventListener('online', comeBack);

/* Connection */
let revision = 0;
async function refresh(wait, signal) {
  const query = `${whoAsks()}${document.hidden ? '&hidden=1' : ''}${wait ? `&after=${revision}` : ''}`;
  const reply = await fetch(`/api/state?${query}`, { cache: 'no-store', signal });
  if (!reply.ok) return reply.status;
  const state = await reply.json();
  if (state.ended) return 410;
  if (state.revision < revision) return 200; // A newer answer came first.
  revision = state.revision;
  limit = state.limit;
  results = state.uploads;
  write($('computer'), state.computer);
  write($('folder'), say(state.inDownloads ? 'savedInDownloads' : 'savedInFolder', state.folder) + (chinese ? '' : ' '));
  drawFiles(state.files);
  return 200;
}

// Ask for the state now, whatever follow() waits for.
let hurry = () => {};

async function follow() {
  let failures = 0;
  let fresh = true;
  following = true;
  while (!ended) {
    const request = new AbortController();
    let hurried = false;
    const called = new Promise((done) => {
      hurry = () => { hurried = true; request.abort(); done(); };
    });
    // The computer answers within 10 seconds even without news. A connection that broke off can stay silent for minutes.
    const patience = setTimeout(() => request.abort(), 15000);
    try {
      // After a break ask for the state at once instead of waiting for news.
      const status = await refresh(fresh, request.signal);
      if (status !== 200) return finish();
      failures = 0;
      fresh = true;
      showLink('connected');
      // While a file is on its way the news never ends. A few times a second is enough.
      if (Array.from(offered.values()).some(running)) await Promise.race([pause(300), called]);
    } catch {
      fresh = false;
      if (hurried) failures = 0;
      else {
        // A phone that wakes up needs a moment for its Wi-Fi. Nobody waits for a page that is out of view.
        if (!document.hidden && ++failures > 5) return finish(true);
        if (!ended) showLink('reconnecting');
        await Promise.race([pause(1000), called]);
      }
    } finally {
      clearTimeout(patience);
    }
    if (hurried) fresh = false;
  }
}

$('leave').addEventListener('click', async () => {
  if (moving() && !confirm(say('leaveNow'))) return;
  await post('/api/leave');
  finish();
});
$('again').addEventListener('click', () => location.reload());

async function connect() {
  // These browsers cannot download files. The code stays unused, so it still works in the real browser.
  const wechat = /MicroMessenger/i.test(navigator.userAgent);
  if (wechat || /\bQQ\/|AlipayClient|DingTalk|Weibo/i.test(navigator.userAgent)) {
    write($('reason'), say(wechat ? 'inWeChat' : 'inApp'));
    return show('browser');
  }
  const code = location.hash.slice(1);
  let status = await refresh();
  if (status === 401 && code) {
    const reply = await fetch(`/api/claim?${whoAsks()}`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ code, touch: navigator.maxTouchPoints > 1 }),
    });
    if (reply.status === 410) return tell('usedTitle', 'used', 'usedOnce');
    if (reply.status === 403) return tell('wrongTitle', 'wrong', 'wrongTyped');
    if (reply.ok) status = await refresh();
  }
  if (status !== 200) return tell('scanTitle', 'scan');
  history.replaceState(null, '', '/');
  showLink('connected');
  show('transfer');
  follow();
}

document.documentElement.lang = chinese ? 'zh-CN' : 'en';
for (const element of document.querySelectorAll('[data-text]')) write(element, say(element.dataset.text));
tell('connectingTitle');
$('message').classList.add('waiting');
showLink('connecting');
// Scanning a new code in the same tab only changes the part after #.
addEventListener('hashchange', () => location.reload());
connect().catch(() => tell('lostTitle', 'lost', 'lostVpn', true));
