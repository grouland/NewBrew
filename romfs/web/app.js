'use strict';
// The page of the web connection: the same screens of the app, in the browser. What they show is
// asked to the app, already with its words. All that comes from a store goes in as text, never as HTML.
const $ = id => document.getElementById(id);
const phone = matchMedia('(max-width: 900px)');
let T = {}, state = null, timer = 0, sending = false, moved = 0;

const t = (key, ...args) => args.reduce((s, a, i) => s.replaceAll(`{${i}}`, () => a), T[key] ?? key);

function el(tag, props = {}, ...kids) {
  const { class: name, at, ...rest } = props;
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(rest)) if (v === undefined || v === false) continue; else if (k in e && typeof v !== 'string') e[k] = v; else e.setAttribute(k, v === true ? '' : v);
  if (name) e.className = name;
  if (at !== undefined) e.style.setProperty('--at', at);
  e.append(...kids.flat().filter(k => k !== null && k !== undefined && k !== '' && k !== false));
  return e;
}
const icon = n => el('i', { class: `icon i${n}` });
const bar = (at, alive) => el('div', { class: alive ? 'bar alive' : 'bar' }, el('i', { at }));
const tone = said => el('p', { class: said.tone || 'soft' }, said.text);

// What draws a part again takes the focus of the keyboard with it: it goes to who took the place.
function keep(box, change) {
  const all = () => [...box.querySelectorAll('a[href], button, input, select, textarea')], old = document.activeElement, at = all().indexOf(old);
  change();
  if (at < 0 || document.activeElement !== document.body) return;
  if (old.isConnected) { old.focus({ preventScroll: true }); return; }  // it was used again
  const next = all()[at];
  if (next?.tagName === old.tagName) next.focus({ preventScroll: true });
}

// Draws a part again only when what it shows is another thing.
function put(box, what, make) {
  const now = JSON.stringify(what);
  if (box.shown === now) return box;
  box.shown = now;
  keep(box, () => box.replaceChildren(...[make()].flat().filter(Boolean)));
  return box;
}

// Without the decimal from |whole| on: less where there is little room.
function size(bytes, whole = 100) {
  if (!bytes) return '';
  const u = ['B', 'KB', 'MB', 'GB', 'TB'];
  let i = 0;
  while (bytes >= 1024 && i < 4) { bytes /= 1024; i++; }
  return `${bytes.toFixed(i && bytes < whole - .05 ? 1 : 0)} ${u[i]}`;
}
const speed = b => size(b || 0) ? size(b) + '/s' : '0 B/s';

function time(s) {
  if (!(s >= 0)) return '';
  if (s < 60) return `${Math.round(s)} s`;
  const m = Math.round(s / 60);
  return m < 60 ? `${m} min` : `${Math.floor(m / 60)} h ${m % 60} min`;
}

const kKinds = { games: 'kind.game', ports: 'kind.port', homebrew: 'kind.homebrew' };
const version = v => v === '0' ? '' : v; // many stores say 0 when they do not know it
const dot = (...parts) => parts.filter(Boolean).join(' · ');
const many = (n, one, more) => n === 1 ? t(one) : t(more, n);

function toast(text, kind = '') {
  const box = $('toasts'), one = el('p', { class: 'toast ' + kind }, text);
  box.append(one);
  if (box.showPopover) { if (box.matches(':popover-open')) box.hidePopover(); box.showPopover(); } // over the open dialog
  setTimeout(() => { one.remove(); if (!box.children.length && box.hidePopover) box.hidePopover(); }, 4000);
}

// ---- The app ----------------------------------------------------------------------

class Refused extends Error { constructor(status, body) { super(body.error || String(status)); this.status = status; this.body = body; } }

async function call(path, body) {
  const r = await fetch('/api/' + path, body === undefined ? {} : { method: 'POST', headers: { 'X-NewBrew': '1', 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
  if (r.status === 204) return null;
  if (r.ok) return (r.headers.get('content-type') || '').startsWith('application/json') ? r.json() : r.text();
  const answer = await r.json().catch(() => ({}));
  if (r.status === 401 && path !== 'login') showLogin();
  throw new Refused(r.status, answer);
}

const kNear = { wait: 'library.wait', installing: 'library.installing', running: 'library.running', name: 'details.bad_name' };
const why = e => !(e instanceof Refused) ? t('web.error_network') : T[kNear[e.message]] ?? T['web.error_' + e.message] ?? T[e.message] ?? t('web.error_network');
const complain = e => { if (e.status !== 401) toast(why(e), 'bad'); };
const later = again => setTimeout(again, 5000); // what failed to load is asked for again

// Sends, says what went wrong, and looks at the app again.
async function act(path, body, said) {
  try {
    const r = await call(path, body);
    if (said) toast(typeof said === 'function' ? said(r) : said);
    poll();
    return r ?? true;
  } catch (e) { complain(e); return null; }
}

// ---- Covers -----------------------------------------------------------------------

const good = new Map(); // where each cover came from, for the light and the highlight

// The store first, and then who has it by the number of the game, as the app does.
const sources = i => [good.get(i.id), i.icon, i.title && `https://tinfoil.media/ti/${i.title}/512/512`, i.title && `https://api.nlib.cc/nx/${i.title}/icon/512/512`].filter(Boolean);

function picture(item, none) {
  const from = sources(item), img = el('img', { alt: '', loading: 'lazy', decoding: 'async', referrerPolicy: 'no-referrer' });
  if (!from.length) { none?.(); return null; }
  img.onload = () => { img.classList.add('on'); good.set(item.id, img.src); };
  img.onerror = () => { from.shift(); if (from.length) img.src = from[0]; else { img.remove(); none?.(); } };
  if (good.has(item.id)) { img.className = 'on'; img.decoding = 'sync'; } // already seen: no fade
  img.src = from[0];
  return img;
}

const rated = item => item.score > 0 ? '★ ' + item.score : '';
function cover(item, badge) {
  const art = el('span', { class: 'art' });
  // There is no cover to come: the name in its place.
  const img = picture(item, () => { art.classList.add('none'); art.append(el('span', { class: 'lost' }, item.name)); });
  if (img) art.append(img);
  return el('span', { class: 'cover' }, art, badge && el('span', { class: badge === t('badge.update') ? 'badge call' : 'badge' }, badge), rated(item) && el('span', { class: 'score', title: 'Metacritic' }, rated(item)));
}

let lit = '', lightTimer = 0;
// |how|: true, of what the screen is about; 'calm', of a screen without a cover of its own.
function light(item, how) {
  $('light').classList.toggle('strong', how === true);
  $('light').classList.toggle('calm', how === 'calm');
  clearTimeout(lightTimer);
  if (!item || item.id === lit) return;
  lightTimer = setTimeout(() => {
    lit = item.id;
    const img = picture(item), old = [...$('light').children];
    if (!img) return;
    img.loading = 'eager';
    $('light').append(img);
    setTimeout(() => old.forEach(o => o.classList.remove('on')), 60);
    setTimeout(() => old.forEach(o => o.remove()), 900);
  }, 180);
}
const still = matchMedia('(prefers-reduced-motion: reduce)');
const art = (name, item) => { const img = picture(item); if (img) img.loading = 'eager'; return img && el('span', { class: name, 'aria-hidden': 'true' }, img); };
function lights(e, item) {
  const box = e.querySelector('.cover');
  e.addEventListener('pointerenter', p => { if (p.pointerType !== 'mouse') return; light(item); if (!box.querySelector('.glow')) box.prepend(art('glow', item) || ''); });
  e.addEventListener('pointerleave', () => box.querySelector('.glow')?.remove());
  e.addEventListener('focus', () => light(item));
  // The cover that is opened is the one that flies to the page of the item.
  e.addEventListener('click', () => { document.querySelectorAll('.cover').forEach(c => { c.style.viewTransitionName = ''; }); box.style.viewTransitionName = 'cover'; });
  return e;
}

// Where the pointer is, for the glass and the covers under it.
let under = null, leaned = null, aim = null;
function follow(e) {
  if (e.pointerType !== 'mouse' || still.matches) return;
  if (!aim) requestAnimationFrame(() => {
    const at = aim, on = at.target.closest?.('.tile, .panel, .field, .pill:not(.light), .hero, .mark'), c = at.target.closest?.('.card, .details .cover'), box = c && (c.matches('.cover') ? c : c.querySelector('.cover'));
    aim = null;
    if (under !== on) { under?.classList.remove('on'); under = on; on?.classList.add('shine', 'on'); }
    if (leaned !== box) { leaned?.classList.remove('tilt'); leaned = box; box?.classList.add('tilt'); }
    for (const o of [on, box]) {
      if (!o) continue;
      const b = o.getBoundingClientRect(), x = Math.min(1, Math.max(0, (at.clientX - b.left) / b.width)), y = Math.min(1, Math.max(0, (at.clientY - b.top) / b.height)), s = o.style;
      s.setProperty('--mx', x * 100 + '%'); s.setProperty('--my', y * 100 + '%'); s.setProperty('--px', (x * 2 - 1).toFixed(3)); s.setProperty('--py', (y * 2 - 1).toFixed(3));
    }
  });
  aim = e;
}

const subOf = i => i.tag || i.size ? [el('span', {}, i.tag || size(i.size, 10)), i.tag && i.size > 0 && el('span', {}, ' · ' + size(i.size, 10))] : [el('span', {}, (i.format || '').toUpperCase())];

const known = new Map(); // what the covers say of each item, for its page to open with it
function card(item, sub) {
  known.set(item.id, item);
  return Object.assign(lights(el('a', { class: 'card', href: '#/item/' + item.id, title: item.name }, cover(item, item.badge && t('badge.' + item.badge)), el('span', { class: 'name line' }, item.name),
    sub !== false && el('span', { class: 'sub' }, sub || subOf(item))), item), { badge: item.badge });
}

// ---- What opens over the screen ------------------------------------------------------

// |leave|: what a click outside and Esc do, when closing is not enough.
function modal(name, ...kids) {
  const d = el('dialog', { class: name }, ...kids);
  d.leave = () => d.close();
  // Esc comes here first: a second "cancel" in a row closes the dialog whatever is said to it.
  d.addEventListener('keydown', e => { if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); d.leave(); } });
  d.addEventListener('cancel', e => { if (e.target === d) { e.preventDefault(); d.leave(); } });
  d.addEventListener('click', e => { if (e.target !== d) return; const b = d.getBoundingClientRect(); if (e.clientX < b.left || e.clientX > b.right || e.clientY < b.top || e.clientY > b.bottom) d.leave(); });
  d.addEventListener('close', () => { d.remove(); document.documentElement.style.overflow = document.querySelector('dialog') ? 'hidden' : ''; });
  document.body.append(d);
  document.documentElement.style.overflow = 'hidden';
  d.showModal();
  return d;
}
const closeAll = () => document.querySelectorAll('dialog').forEach(d => d.close());

// The question of the app: the last button changes nothing, and is where the focus starts unless another is given.
function ask(title, text, labels, first = labels.length - 1) {
  return new Promise(done => {
    let picked = -1;
    const buttons = labels.map((label, i) => el('button', { class: i === first ? 'button ring main' : 'button ring', type: 'button', onclick: () => { picked = i === labels.length - 1 ? -1 : i; d.close(); } }, label));
    const d = modal('ask', el('h1', { class: 'two' }, title), text && el('p', {}, text), el('div', { class: 'buttons' }, buttons));
    buttons[first].focus();
    d.addEventListener('close', () => done(picked));
  });
}

// |other|: a second way out, under the button.
const message = (title, text, label, run, other) => el('div', { class: 'message rise' }, el('h1', {}, title), text && el('p', {}, text), label && el('button', { class: 'button main ring', type: 'button', onclick: run }, label), other);
const toStores = () => { location.hash = '#/settings/stores'; };
const otherWay = () => el('button', { class: 'button ring', type: 'button', onclick: toStores }, t('state.open_settings'));

// ---- Rows of covers -------------------------------------------------------------------

function rail(title, items, total, end) {
  const strip = el('div', { class: 'strip' }, items.map(i => card(i, false)));
  const go = d => strip.scrollBy({ left: d * strip.clientWidth * .8, behavior: 'smooth' });
  const prev = el('button', { class: 'button turn prev', type: 'button', tabindex: '-1', 'aria-hidden': 'true', onclick: () => go(-1) }, icon(12)), next = el('button', { class: 'button turn next', type: 'button', tabindex: '-1', 'aria-hidden': 'true', onclick: () => go(1) }, icon(12));
  const look = () => { prev.disabled = strip.scrollLeft < 8; next.disabled = strip.scrollLeft + strip.clientWidth > strip.scrollWidth - 8; };
  strip.addEventListener('scroll', look, { passive: true });
  new ResizeObserver(look).observe(strip);
  return el('section', { class: 'rail' }, el('header', {}, el('h2', { class: 'line' }, title), el('span', { class: 'soft' }, String(total)), end && el('div', { class: 'end' }, end)),
    items.length ? [strip, prev, next] : el('p', { class: 'none' }, t('search.none_here')));
}

// ---- Panel of filters --------------------------------------------------------------------

// pages(): [{ name, single, options: [{ id, name, count, on }], undo, none }]
function openFilters(pages, pick, undo) {
  let at = 0;
  const tabs = el('div', { class: 'pills', role: 'tablist' }), list = el('div', { class: 'list' }), foot = el('footer');
  const draw = () => keep(d, () => {
    const all = pages(), page = all[at], top = list.scrollTop;
    tabs.replaceChildren(...all.map((p, i) => el('button', { class: 'pill ring ' + (i === at ? 'on' : 'off'), type: 'button', role: 'tab', 'aria-selected': String(i === at), onclick: () => { at = i; list.scrollTop = 0; draw(); } }, p.name)));
    list.replaceChildren(...(page.options.length ? page.options.map(o => el('button', { class: 'mark', type: 'button', role: page.single ? 'radio' : 'checkbox', 'aria-checked': String(!!o.on), onclick: () => { pick(page, o); draw(); } },
      el('i', { class: 'box' }, icon(6)), el('span', { class: 'grow line' }, o.name), o.count !== undefined && el('span', { class: 'soft' }, String(o.count)))) : [el('p', { class: 'none' }, page.none || '')]));
    list.scrollTop = top;
    foot.replaceChildren(page.undo ? el('button', { class: 'button ring', type: 'button', onclick: () => { undo(page); draw(); } }, page.undo) : el('span'), el('button', { class: 'button main ring', type: 'button', onclick: () => d.close() }, t('list.done')));
  });
  const d = modal('filters', el('h1', {}, t('list.filters')), tabs, list, foot);
  draw();
}

const kSorts = ['name_asc', 'name_desc', 'newest', 'oldest', 'largest', 'smallest', 'best_rated', 'worst_rated'];
const orderPage = (now, rated) => ({ key: 'sort', name: t('list.order'), single: true, options: kSorts.slice(0, rated ? 8 : 6).map(s => ({ id: 'sort.' + s, name: t('sort.' + s), on: now === 'sort.' + s })) });

function field(value, label, change) {
  let typing = 0;
  const input = el('input', { type: 'search', autocomplete: 'off', spellcheck: 'false', enterkeyhint: 'search', 'aria-label': label, placeholder: label });
  input.value = value;
  const clear = el('button', { type: 'button', hidden: !value, onclick: () => { input.value = ''; clear.hidden = true; change(''); input.focus(); } }, t('list.clear'));
  input.oninput = () => { clear.hidden = !input.value; clearTimeout(typing); typing = setTimeout(() => change(input.value.trim()), 280); };
  input.onkeydown = e => { if (e.key === 'Enter') { clearTimeout(typing); change(input.value.trim()); if (phone.matches) input.blur(); } };
  return Object.assign(el('label', { class: 'field' }, icon(3), input, clear), { set: v => { input.value = v; clear.hidden = !v; } });
}

// ---- Discover -------------------------------------------------------------------------------

function Discover() {
  const box = el('section');
  let data = null, news = null, shown = 0, mine = 0, seen = '', show, order, counts = {};
  const slides = () => [...(news?.items.length ? [null] : []), ...(data?.highlights || [])].slice(0, 5);

  const showing = () => el('button', { class: 'pill ring', type: 'button', onclick: () => {
    const names = [['', t('discover.all'), counts.games + counts.ports + counts.homebrew], ...['games', 'ports', 'homebrew'].map(k => [k, t('nav.' + k), counts[k]])];
    openFilters(() => [{ name: t('discover.show'), single: true, options: names.map(([id, name, count]) => ({ id, name, count, on: (data?.show || '') === id })) }, orderPage(data?.order || 'sort.best_rated', true)], (page, o) => { closeAll(); if (page.key === 'sort') order = o.id; else show = o.id; shown = 0; load(); });
  } }, data?.show ? t('list.filters') + ` (${t('nav.' + data.show)})` : t('list.filters'));

  function offer() {
    const all = news.items, left = news.left, kinds = ['games', 'ports', 'homebrew'].map(k => [k, all.filter(u => u.kind === k).length]).filter(([, n]) => n);
    const rows = all.length <= 4 ? all : all.slice(0, 3);
    return [el('div', { class: 'back' }, picture(all[0])), el('div', { class: 'shade' }), el('div', { class: 'fan' }, all.slice(0, 4).map((u, i) => { const c = cover(u); c.style.setProperty('--i', i); return c; })),
      el('div', { class: 'text rise' }, el('span', { class: 'tag line' }, dot(...kinds.map(([k, n]) => `${t('nav.' + k)} ${n}`))),
        el('h1', { class: 'two' }, left ? many(all.length, 'updates.found_one', 'updates.found') : t('updates.on_the_way')),
        el('p', { class: 'soft line' }, left ? dot(t('updates.why'), size(news.bytes)) : t('updates.on_the_way_text')),
        el('div', { class: 'news' }, rows.map(u => el('p', {}, el('span', { class: 'grow line' }, u.name), u.state ? el('span', { class: 'soft line' }, u.state) : el('span', { class: 'line' }, el('span', { class: 'faint' }, u.from + '  →  '), u.to))),
          rows.length < all.length && el('p', { class: 'soft' }, t('updates.more', all.length - rows.length))),
        el('div', { class: 'go' }, el('button', { class: 'button main ring', type: 'button', onclick: () => updateAll(news) }, t(!left ? 'updates.see' : all.length === 1 ? 'updates.update' : 'updates.all')), el('button', { class: 'button ring', type: 'button', onclick: showUpdates }, t('updates.list'))))];
  }

  const highlight = e => [el('div', { class: 'back' }, picture(e)), el('div', { class: 'front' }, picture(e)), el('div', { class: 'shade' }),
    el('div', { class: 'text rise' }, el('span', { class: 'tag line' }, dot(t(kKinds[e.kind]), e.genre)), el('h1', { class: 'two' }, e.name),
      el('p', { class: 'soft line' }, dot(rated(e), e.year ? String(e.year) : '', size(e.size), e.publisher)), el('p', { class: 'about' }, e.description), el('div', { class: 'go' }, el('a', { class: 'button main ring', href: '#/item/' + e.id }, t('discover.view'))))];

  function drawShow() {
    const all = slides(), now = all[shown = Math.min(shown, all.length - 1)], hero = box.querySelector('.hero'), picks = box.querySelector('.picks');
    if (!hero) return;
    put(hero, now === null ? news : now, () => now === null ? offer() : highlight(now));
    light(now || news.items[0], true);
    if (hero.lit !== (now || news.items[0]).id) { hero.lit = (now || news.items[0]).id; hero.parentNode.querySelectorAll('.glow, .mirror').forEach(o => o.remove()); hero.before(...[art('glow', now || news.items[0]), art('mirror', now || news.items[0])].filter(Boolean)); }
    keep(picks, () => picks.replaceChildren(...all.map((e, i) => {
      const line = i === shown && now !== null ? el('i') : null;
      // It changes by itself every 7 s, except while the updates are in sight.
      if (line) line.onanimationend = () => { shown = (shown + 1) % all.length; drawShow(); };
      return el('button', { class: 'tile ring', type: 'button', 'aria-current': i === shown ? 'true' : undefined, 'aria-label': e ? e.name : t('updates.title'), onclick: () => { if (i === shown && e && !phone.matches) location.hash = '#/item/' + e.id; else { shown = i; drawShow(); } } },
        e ? cover({ ...e, score: 0 }) : el('span', { class: 'count' }, news.items.length > 99 ? '99+' : String(news.items.length)), el('span', { class: 'grow two' }, e ? e.name : t(news.items.length === 1 ? 'updates.title_one' : 'updates.title')), e && rated(e) && el('span', { class: 'rate' }, rated(e)), el('span', { class: 'time' }, line));
    })));
  }

  function draw() {
    const kinds = data.show ? [data.show] : ['games', 'ports', 'homebrew'], tabs = kinds.map(k => state?.tabs[k]).filter(Boolean);
    if (!slides().length) {
      if (tabs.some(s => s.state === 'loading') || !state) { skeleton(); return; }
      const bad = tabs.find(s => s.state === 'error');
      put(box, [data.show, tabs], () => [el('div', { class: 'head' }, el('div', { class: 'tools' }, showing())), tabs.every(s => s.state === 'none') ? message(data.show ? t('state.nosource_title', t('nav.' + data.show)) : t('state.nosource_any'), t('state.nosource_text'), t('state.open_settings'), toStores)
        : message(t(bad ? 'state.error_title' : 'state.empty_title'), bad ? bad.why : t('discover.empty'), t('state.retry'), () => kinds.forEach(k => act('settings', { set: 'reload', tab: k })), bad && otherWay())]);
      return;
    }
    const at = scrollY, strips = [...box.querySelectorAll('.strip')].map(s => s.scrollLeft);
    put(box, [data, news?.items.length > 0], () => [el('div', { class: 'show' }, el('div', { class: 'stage' }, el('article', { class: 'hero' })), el('div', { class: 'picks' })),
      ...data.rows.map((r, i) => rail(r.key ? t(r.key, r.arg) : r.arg, r.items, r.total, i === 0 && showing()))]);
    box.querySelectorAll('.strip').forEach((s, i) => { s.scrollLeft = strips[i] || 0; });
    if (box.isConnected && at) scrollTo(0, at);
    drawShow();
  }
  const skeleton = () => put(box, 'loading', () => [el('div', { class: 'show' }, el('div', { class: 'stage' }, el('div', { class: 'hero blank' }, el('p', { class: 'text soft' }, t('browse.loading')))), el('div', { class: 'picks' }, Array.from({ length: 5 }, () => el('div', { class: 'tile blank' })))), el('div', { class: 'rail' }, el('header'), el('div', { class: 'strip' }, Array.from({ length: 8 }, () => el('div', { class: 'cover blank' }))))]);

  async function load() {
    const me = ++mine;
    try {
      const [d, n] = await Promise.all([call('discover?' + new URLSearchParams({ ...(show !== undefined && { show }), ...(order !== undefined && { order }) })), call('updates')]);
      if (me !== mine) return;
      data = d;
      const before = news?.items.length;
      news = n;
      if (!before && n.items.length && moved < 2) shown = 0;
      draw();
    } catch (e) { if (me === mine) { complain(e); later(() => { seen = ''; }); } }
  }
  async function refreshNews() { try { news = await call('updates'); draw(); } catch (e) { complain(e); } }

  skeleton();
  return { box, name: 'discover', enter() { if (data) drawShow(); }, tick() {
    for (const k in state.tabs) counts[k] = state.tabs[k].count;
    const now = JSON.stringify([state.tabs, state.updates]);
    if (now !== seen) { seen = now; load(); return; }
    if (news?.items.length && slides()[shown] === null) { const q = JSON.stringify(state.queue.map(i => [i.id, i.state, i.percent])); if (q !== this.q) { this.q = q; refreshNews(); } }
  } };
}

async function updateAll(news) {
  if (!news.left) { closeAll(); location.hash = '#/downloads'; return; }
  if (news.short !== undefined && await ask(t('updates.space_title'), t('updates.space_text', size(news.bytes), size(news.free), news.short), [t('updates.anyway'), t('hints.cancel')]) !== 0) return;
  await act('updates', { do: 'all' }, r => many(r.started, 'updates.started_one', 'updates.started'));
}

const updateOne = u => act('updates', { id: u.id, do: 'update' }, t('dl.toast', u.name));

function showUpdates() {
  const sub = el('p', { class: 'soft' }), title = el('h1'), list = el('div', { class: 'rows' }), all = el('button', { class: 'button main ring', type: 'button' });
  const d = modal('picker wide', title, sub, list, el('footer', { class: 'send' }, all, el('button', { class: 'button ring', type: 'button', onclick: () => d.close() }, t('hints.close'))));
  const draw = async () => {
    let n;
    try { n = await call('updates'); } catch (e) { complain(e); return; }
    if (!n.items.length) { d.close(); return; }
    title.textContent = t(n.items.length === 1 ? 'updates.title_one' : 'updates.title');
    sub.textContent = dot(n.bytes ? t('updates.size', size(n.bytes)) : '', n.left < n.items.length ? t('updates.running', n.items.length - n.left) : '');
    all.textContent = t(!n.left ? 'updates.see' : n.items.length === 1 ? 'updates.update' : 'updates.all');
    all.onclick = async () => { await updateAll(n); draw(); };
    put(list, n.items, () => n.items.map(u => el('div', { class: 'tile' }, cover(u), el('div', { class: 'grow' }, el('p', { class: 'name line' }, u.name), u.state && !u.moving ? el('p', { class: 'bad line' }, u.state) : el('p', { class: 'soft line' }, u.from + ' → ', el('span', { class: 'call' }, u.to), u.size ? '  ·  ' + size(u.size) : '')),
      el('button', { class: 'pill ring', type: 'button', onclick: async () => { if (u.moving) { d.close(); location.hash = '#/downloads'; return; } await updateOne(u); draw(); } }, u.moving ? u.state : t(u.state ? 'state.retry' : 'updates.update')),
      el('button', { class: 'more ring', type: 'button', 'aria-label': t('library.options'), onclick: async () => { if (await ask(u.name, `${u.from} → ${u.to}`, [t('updates.ignore'), t('hints.cancel')]) === 0) { await act('updates', { id: u.id, do: 'ignore' }, t('updates.ignored')); draw(); } } }, '⋯'))));
  };
  const each = setInterval(draw, 1500);
  d.addEventListener('close', () => clearInterval(each));
  draw();
}

// ---- Games, Ports and Homebrew -----------------------------------------------------------------

function Shelf(tab) {
  const box = el('section'), grid = el('div', { class: 'grid' }), count = el('span', { class: 'count' }), body = el('div'), end = el('div', { class: 'end-of-list' });
  const marks = { genre: new Set(), region: new Set(), band: new Set() };
  let q = '', sort = tab === 'homebrew' ? 'sort.newest' : 'sort.best_rated', next = 0, total = 0, mine = 0, loading = false, filters = null, seen = '', badges = '';
  const marked = () => marks.genre.size + marks.region.size + marks.band.size;
  const button = el('button', { class: 'pill ring', type: 'button', onclick: open });
  const text = field('', t('search.by_name'), v => { q = v; load(); });
  box.append(el('header', { class: 'head' }, el('h1', {}, t('nav.' + tab)), count, el('div', { class: 'tools' }, text, button)), body);
  body.append(grid, end);

  async function open() {
    try { filters = await call('filters?tab=' + tab); } catch (e) { complain(e); return; }
    const page = (key, name) => ({ key, name, undo: t('list.clear'), none: t('list.no_genres'), options: filters[key].map(([id, n]) => ({ id, name: id || t('list.unknown'), count: n, on: marks[key].has(id) })) });
    openFilters(() => [page('genre', t('list.genre')), page('region', t('list.region')),
      ...(filters.band ? [{ key: 'band', name: t('list.score'), undo: t('list.clear'), options: ['score_90', 'score_75', 'score_50', 'score_low', 'score_none'].map((k, i) => ({ id: String(i), name: t('list.' + k), count: filters.band[i], on: marks.band.has(String(i)) })) }] : []), orderPage(sort, tab !== 'homebrew')],
      (p, o) => { if (p.key === 'sort') sort = o.id; else if (!marks[p.key].delete(o.id)) marks[p.key].add(o.id); load(); }, p => { marks[p.key].clear(); load(); });
  }

  const query = from => { const a = new URLSearchParams({ tab, q, sort, from }); for (const k in marks) if (marks[k].size) a.set(k, [...marks[k]].join('|')); return 'items?' + a; };

  function draw() {
    const s = state?.tabs[tab], some = marked() || q;
    button.textContent = marked() ? t('list.filters_n', marked()) : t('list.filters');
    count.textContent = dot(s?.state === 'none' ? '' : total !== s?.count && some ? t('list.count_filtered', total, s?.count ?? 0) : total ? many(total, 'list.count_one', 'list.count') : '', state?.busy && s?.state === 'loading' && total ? t('browse.loading') : '');
    if (total || loading) { if (grid.parentNode !== body) body.replaceChildren(grid, end); return; }
    if (s?.state === 'loading') { body.replaceChildren(grid, end); blocks(); return; }
    body.replaceChildren(s?.state === 'none' ? message(t('state.nosource_title', t('nav.' + tab)), t('state.nosource_text'), t('state.open_settings'), toStores)
      : some ? message(t('state.nomatch_title'), '', t('state.clear_filters'), () => { for (const k in marks) marks[k].clear(); q = ''; text.set(''); load(); })
        : s?.state === 'error' ? message(t('state.error_title'), s.why, t('state.retry'), () => act('settings', { set: 'reload', tab }), otherWay()) : message(t('state.empty_title'), s?.why || t('state.empty_text'), t('state.retry'), () => act('settings', { set: 'reload', tab })));
  }
  const blocks = () => grid.replaceChildren(...Array.from({ length: 18 }, () => el('div', { class: 'blank' })));

  async function load(more) {
    const me = ++mine;
    loading = true;
    try {
      const r = await call(query(more ? next : 0));
      if (me !== mine) return;
      const cards = r.items.map(i => card(i));
      if (more) grid.append(...cards); else { grid.replaceChildren(...cards); if (scrollY > 0 && box.isConnected) scrollTo(0, 0); }
      next = r.next; total = r.total; loading = false;
      draw();
      if (next < total) { watch.unobserve(end); watch.observe(end); }
    } catch (e) { if (me === mine) { loading = false; complain(e); later(() => { if (me !== mine) return; if (more) { watch.unobserve(end); watch.observe(end); } else seen = ''; }); } }
  }
  const watch = new IntersectionObserver(es => { if (es.some(e => e.isIntersecting) && !loading && next && next < total) load(true); }, { rootMargin: '1200px' });
  watch.observe(end);
  // Only the marks of the covers: the list stays where it is.
  async function refresh() {
    try {
      const r = await call(query(0));
      r.items.forEach((i, n) => { const old = grid.children[n]; if (old && old.getAttribute('href') === '#/item/' + i.id && (old.badge || '') !== (i.badge || '')) keep(grid, () => old.replaceWith(card(i))); });
    } catch (e) { complain(e); }
  }
  blocks();
  return { box, name: tab, tick() {
    const s = state.tabs[tab], now = JSON.stringify([s.at, s.state]), q2 = state.queue.map(i => i.id + i.state).join();
    if (now !== seen) { seen = now; if (scrollY < 300 || !total) load(); else draw(); } else if (q2 !== badges && scrollY < 600) refresh();
    badges = q2;
  } };
}

// ---- One item --------------------------------------------------------------------------------------

function Item(id, from) {
  const box = el('section');
  let d = null, seen = '', again = 0, gone = false;

  async function load() {
    clearTimeout(again);
    try { d = await call('item?id=' + id); } catch (e) {
      if (e.message === 'item') { if (state?.busy) again = setTimeout(load, 1500); else put(box, 'none', () => [over(), message(t('state.empty_title'), t('web.error_item'), t('hints.back'), goBack)]); } else complain(e);
      return;
    }
    if (gone) return;
    draw();
    if (d.more || d.loading) again = setTimeout(load, 1200);
  }
  const over = () => el('div', { class: 'over' }, el('button', { class: 'pill ring', type: 'button', onclick: goBack }, t('hints.back')), d?.shots?.length > 0 && el('button', { class: 'pill ring', type: 'button', onclick: () => gallery(d) }, t('details.screenshots')));
  const big_ = i => { const c = cover(i); c.prepend(...[art('glow', i), art('mirror', i)].filter(Boolean)); c.style.viewTransitionName = 'cover'; return c; };
  const add = async (row, name) => await act('add', { id, file: row.id }, t('dl.toast', name)) && load();

  function main() {
    const a = d.action;
    if (a.what === 'downloads') { location.hash = '#/downloads'; return; }
    if (a.what === 'update') { updateOne({ id: d.update, name: d.name }).then(load); return; }
    const one = d.options.length === 1 && !(d.options[0].sources?.length > 1) && d.options[0];
    if (one) add(one, d.name); else pick(d.same ? t('details.catalogs') : t('pick.edition'), x => x.options, true);
  }

  // The editions, the DLCs or the updates; a file with more than one store opens its list over this one.
  function pick(title, rows, last) {
    const list = el('div', { class: 'rows' }), foot = el('div', { class: 'grow' });
    const p = modal('picker', el('h1', { class: 'line' }, title), list, el('footer', {}, foot, el('button', { class: 'pill ring', type: 'button', onclick: () => p.close() }, t('hints.close'))));
    const draw = () => {
      const all = rows(d) || [];
      put(list, [all, d.loading], () => all.length ? all.map(r => el('button', { class: 'tile ring', type: 'button', disabled: r.locked, onclick: async () => {
        if (r.sources) { pick(t('pick.title'), x => (rows(x) || []).find(o => o.id === r.id)?.sources, last); return; }
        if (await add(r, last ? d.name : r.name) && last) closeAll();
        draw();
      } }, el('span', { class: 'grow' }, el('span', { class: 'name two' }, r.name), r.info && el('span', { class: 'soft line name-2' }, r.info)), el('span', { class: 'right' }, r.right))) : el('p', { class: 'none' }, t(d.loading ? 'browse.loading' : title.startsWith(t('details.dlcs')) ? 'details.no_dlcs' : 'details.no_updates')));
      put(foot, [d.dest, d.free], () => [d.dest, d.free !== undefined && ' · ' + t('details.free', size(d.free)), all.some(r => d.free !== undefined && r.size > d.free) && el('p', { class: 'warn' }, t('details.low_space'))]);
    };
    pickers.add(draw);
    p.addEventListener('close', () => pickers.delete(draw));
    draw();
  }
  const pickers = new Set();

  // What changes while it is downloaded has its own places: the rest of the page stays still.
  const go = el('button', { type: 'button', onclick: main }), where = el('div', { class: 'where' });
  function drawAction() {
    const a = d.action, on = a.going;
    go.className = a.main ? 'button main ring' : 'button ring';
    go.disabled = !a.what;
    const left = on ? time(on.left) : '';
    // The same pieces until the end, or the fill would jump.
    put(go, on ? [] : a.label, () => on ? [el('i', { class: 'fill' }), el('span', { class: 'grow line' }), el('span')] : a.label);
    go.classList.toggle('going', !!on);
    if (on) { go.children[1].textContent = on.step.length + left.length > 31 ? a.label : on.step; go.children[2].textContent = left; go.style.setProperty('--at', on.percent / 100); }
    const big = Math.max(0, ...d.options.map(o => o.size)), low = d.free !== undefined && big > d.free;
    put(where, [d.dest, d.said, d.free, low], () => [el('p', {}, d.dest), d.said ? tone(d.said) : [d.free !== undefined && el('p', {}, t('details.free', size(d.free))), low && el('p', { class: 'warn' }, t('details.low_space'))]].flat());
  }
  const thumb = (s, i) => { const b = el('button', { class: 'ring', type: 'button', 'aria-label': `${t('details.screenshots')} ${i + 1}`, onclick: () => gallery(d, i) }), img = el('img', { alt: '', loading: 'lazy', decoding: 'async', referrerPolicy: 'no-referrer' });
    img.onload = () => img.classList.add('on'); img.onerror = () => b.replaceChildren(el('span', {}, t('details.screenshot_unavailable'))); img.src = s; b.append(img); return b; };

  function draw() {
    light(d, true);
    const { action, options, dlcs, updates, said, free, dest, badge, ...rest } = d, extra = [['dlcs', 'details.dlcs'], ['updates', 'details.updates']].filter(([k]) => d[k].length);
    put(box, [rest, dlcs.length, updates.length], () => [over(), el('div', { class: 'details' }, el('div', { class: 'left' }, big_(d),
      el('div', { class: 'act' }, go,
        extra.length > 0 && el('div', { class: 'extra' }, extra.map(([k, name]) => el('button', { class: 'button ring', type: 'button', onclick: () => pick(t(name) + ' · ' + d.name, x => x[k]) }, d.loading ? t(name) : `${t(name)} (${d[k].length})`))),
        where)),
      el('div', { class: 'info' }, el('div', { class: 'title' }, el('p', { class: 'soft' }, d.kind_name), el('h1', {}, d.name), rated(d) && el('p', { class: 'rating' }, el('b', {}, rated(d)), el('span', {}, t('details.score')), d.score_platform && el('span', { class: 'faint' }, d.score_platform))),
        el('div', { class: 'rest' }, el('dl', { class: 'facts' }, d.facts.map(([k, v]) => el('div', {}, el('dt', {}, k), el('dd', {}, v)))), d.shots.length > 0 && el('div', { class: 'thumbs' }, d.shots.slice(0, 3).map(thumb)), el('p', { class: d.description ? 'about' : 'about soft' }, d.description || t('details.no_description')),
          d.changes && [el('h3', {}, t('details.changes')), el('p', { class: 'note' }, d.changes)], d.notes && [el('h3', {}, t('details.notes')), el('p', { class: 'note' }, d.notes)])))]);
    drawAction();
    pickers.forEach(f => f());
  }
  const first = known.get(id);
  put(box, 'loading', () => [over(), el('div', { class: 'details' }, el('div', { class: 'left' }, first ? big_(first) : el('div', { class: 'cover blank' }), el('div', { class: 'act' })), el('div', { class: 'info' }, el('div', { class: 'title' }, first && [el('p', { class: 'soft' }, t(kKinds[first.kind])), el('h1', {}, first.name)])))]);
  if (first) light(first, true);
  load();
  return { box, name: 'item', from: () => d?.kind || from, leave() { gone = true; clearTimeout(again); }, tick() {
    const now = JSON.stringify([state.queue.map(i => [i.id, i.state, i.percent]), state.tabs, state.updates]);
    if (seen && now !== seen) load();
    seen = now;
  } };
}

function gallery(d, start = 0) {
  const roll = el('div', { class: 'roll', tabindex: '0' }, d.shots.map(s => {
    const slot = el('div', {}, t('details.screenshot_loading')), img = el('img', { alt: '', referrerPolicy: 'no-referrer' });
    img.onload = () => slot.replaceChildren(img);
    img.onerror = () => slot.replaceChildren(t('details.screenshot_unavailable'));
    img.src = s;
    return slot;
  })), at = el('span'), go = n => roll.scrollBy({ left: n * roll.clientWidth, behavior: 'smooth' }), n = d.shots.length;
  const prev = el('button', { class: 'pill ring turn prev', type: 'button', 'aria-label': t('hints.back'), onclick: () => go(-1) }, icon(12)), next = el('button', { class: 'pill ring turn', type: 'button', 'aria-label': t('hints.jump'), onclick: () => go(1) }, icon(12));
  const look = () => { const i = Math.round(roll.scrollLeft / roll.clientWidth); at.textContent = n > 1 ? `${i + 1}/${n}` : ''; prev.disabled = i === 0; next.disabled = i >= n - 1; };
  roll.addEventListener('scroll', look, { passive: true });
  const m = modal('shots', el('h1', { class: 'line' }, d.name), roll, el('footer', {}, n > 1 && [prev, next], at, el('span', { class: 'line' }, d.shots_from || ''), el('button', { class: 'pill ring close', type: 'button', onclick: () => m.close() }, t('hints.close'))));
  m.addEventListener('keydown', e => { if (e.key === 'ArrowRight' || e.key === 'ArrowLeft') { e.preventDefault(); go(e.key === 'ArrowRight' ? 1 : -1); } });
  roll.scrollLeft = start * roll.clientWidth;
  look();
}

// ---- Downloads --------------------------------------------------------------------------------------

function Downloads() {
  const box = el('section', { class: 'fit' }), sum = el('span', { class: 'count' }), cards = el('div'), pills = el('div', { class: 'pills', role: 'tablist' }), rows = el('div', { class: 'rows' }), side = el('aside', { class: 'aside pane' });
  box.append(el('header', { class: 'head' }, el('h1', {}, t('nav.downloads')), sum), el('div', { class: 'queue columns' }, el('div', { class: 'pane' }, cards, pills, rows), side));
  let pill = -1, files = [], filesOf = null, last = '', ended = '';
  const live = new Map(), do_ = (i, what) => act('queue', { id: i.id, do: what });

  async function cancel(i) {
    if (i.direct) { if (await ask(t('dl.cancel_title'), i.name, [t('hints.cancel'), t('dl.cancel_no')]) === 0) do_(i, 'cancel'); return; }
    const p = await ask(t('dl.cancel_title'), t('dl.cancel_text', i.name), [t('dl.cancel_keep'), t('dl.cancel_delete'), t('dl.cancel_no')]);
    if (p >= 0) do_(i, p === 1 ? 'cancel_delete' : 'cancel');
  }
  async function wipe(f) {
    if (await ask(t('dl.delete_title'), t(f.partial ? 'dl.delete_partial' : 'dl.delete_complete', f.name, size(f.size)), [t('dl.delete'), t('hints.cancel')]) !== 0) return;
    await act('files', { file: f.file }, t('dl.deleted'));
    readFiles();
  }
  const fileOf = i => !i.direct && files.find(f => f.file === i.file);
  async function options(i, first) {
    if (i.state === 'waiting') {
      const p = await ask(i.name, t('dl.waiting'), [...(first ? [] : [t('dl.put_first')]), t('dl.dequeue'), t('hints.cancel')]);
      if (p >= 0) do_(i, !first && p === 0 ? 'first' : 'cancel');
      return;
    }
    const f = fileOf(i), bad = i.state !== 'done', p = await ask(i.name, bad ? i.help || i.said.text : i.said.text, [...(bad ? [t('state.retry')] : []), t('dl.remove'), ...(f ? [t('dl.delete')] : []), t('dl.close')]);
    const what = [...(bad ? ['retry'] : []), 'remove', 'file'][p];
    if (what === 'file') wipe(f); else if (what) do_(i, what);
  }
  async function readFiles() { try { files = (await call('files')).files; draw(); } catch (e) { complain(e); } }

  function now(i) {
    let c = live.get(i.id);
    if (!c) {
      const line = bar(0, true), said = el('div'), steps = el('div', { class: 'steps' }), numbers = el('div', { class: 'numbers' }), more = el('div');
      c = { box: el('article', { class: 'panel now' }, el('a', { href: '#/item/' + i.id }, cover(i)), el('div', { class: 'grow' }, el('header', {}, el('div', { class: 'grow main-line' }, el('h2', { class: 'two' }, i.name), said), more), el('div', { class: 'grow-all' }, line, steps, numbers))), line, said, steps, numbers, more };
      live.set(i.id, c);
    }
    const done = i.state === 'done';
    c.line.classList.toggle('alive', !done && i.moves !== false);
    c.line.firstChild.style.setProperty('--at', done ? 1 : i.percent / 100);
    put(c.said, i.said, () => tone(i.said));
    put(c.steps, [i.steps, i.step], () => i.steps.flatMap((s, n) => [n > 0 && el('span', {}, '→'), el('span', { class: done && n === i.steps.length - 1 ? 'good' : n === i.step ? 'on' : '' }, s)]));
    put(c.numbers, [i.done, i.speed, i.left, done], () => [el('span', {}, done ? '100%' : i.total ? t('dl.progress', i.percent, size(i.done) || '0 B', size(i.total)) : size(i.done)), !done && i.speed > 0 && el('span', { class: 'soft quick' }, dot(speed(i.speed), time(i.left)))]);
    put(c.more, [done, i.canceling], () => !done && el('button', { class: 'pill ring', type: 'button', disabled: i.canceling, onclick: () => cancel(i) }, t('hints.cancel')));
    return c.box;
  }

  function draw() {
    const of = (...s) => state.queue.filter(i => s.includes(i.state)), active = of('active'), lists = [of('waiting'), of('failed', 'canceled'), of('done'), files];
    if (pill < 0) pill = Math.max(0, lists.findIndex(l => l.length));
    sum.textContent = dot(active.length ? many(active.length, 'dl.active_one', 'dl.active') : '', lists[0].length ? t('dl.waiting_n', lists[0].length) : '');
    // The one that has just ended stays, with everything done, until another starts.
    if (active.length) ended = active.at(-1).id;
    const show = active.length ? active : lists[2].filter(i => i.id === ended).slice(0, 1), boxes = show.map(now);
    for (const id of live.keys()) if (!show.some(i => i.id === id)) live.delete(id);
    if (!boxes.length) boxes.push(cards.idle ??= el('article', { class: 'panel now idle' }, el('h2', {}, t('dl.idle_title')), el('p', {}, t('dl.idle_text'))));
    if (boxes.length !== cards.children.length || boxes.some((b, n) => cards.children[n] !== b)) cards.replaceChildren(...boxes);
    put(pills, [pill, lists.map(l => l.length)], () => ['dl.waiting', 'dl.failed', 'dl.done', 'dl.on_card'].map((k, i) => el('button', { class: 'pill ring ' + (pill === i ? 'on' : 'off'), type: 'button', role: 'tab', 'aria-selected': String(pill === i), onclick: () => { pill = i; if (i === 3) readFiles(); draw(); } }, `${t(k)} (${lists[i].length})`)));
    put(rows, [pill, lists[pill]], () => !lists[pill].length ? el('p', { class: 'none' }, t(['dl.none_waiting', 'dl.none_failed', 'dl.none_done', 'dl.none_on_card'][pill]))
      : pill === 3 ? files.map(f => el('button', { class: 'tile ring', type: 'button', onclick: () => wipe(f) }, el('span', { class: 'box' }, icon(4)), el('span', { class: 'grow' }, el('span', { class: 'name line' }, f.name), el('span', { class: 'soft line name-2' }, t(f.partial ? 'dl.file_partial' : 'dl.file_complete'))), el('span', { class: 'right' }, size(f.size))))
        : lists[pill].map((i, n) => el('div', { class: 'tile' }, el('a', { class: 'grow', href: '#/item/' + i.id }, cover(i), el('span', { class: 'grow' }, el('span', { class: 'name line' }, i.name), el('span', { class: (i.said.tone || 'soft') + ' line name-2' }, i.said.text))),
          pill === 1 ? el('button', { class: 'pill ring', type: 'button', onclick: () => do_(i, 'retry') }, t('state.retry')) : el('span', { class: 'right' }, pill === 0 ? t('dl.position', n + 1) : size(i.size)), el('button', { class: 'more ring', type: 'button', 'aria-label': t('library.options'), onclick: () => options(i, n === 0) }, '⋯'))));
    const a = active[0], pair = (k, v) => el('p', { class: 'pair' }, el('span', { class: 'soft' }, t(k)), el('span', {}, v || '—'));
    if (box.isConnected) light(a || show[0] || state.light, a || show[0] ? false : 'calm');
    // With nothing going on there is only the space.
    put(side, [a && [a.speed, a.left, a.peak, a.average], state.space, state.nand], () => [...(a ? [el('p', { class: 'faint' }, t('dl.activity')), el('p', { class: 'speed' }, speed(a.speed)), pair('dl.time_left', time(a.left)), pair('dl.peak', a.peak > 0 && speed(a.peak)), pair('dl.average', a.average > 0 && speed(a.average)), el('hr')] : []),
       el('p', { class: 'faint' }, t('dl.storage')), ...state.space.map((s, i) => el('div', { class: 'disk' }, el('p', {}, !!i === state.nand ? t('dl.is_dest', state.target[i]) : state.target[i]), s.ok ? [bar(1 - s.free / s.total), el('p', { class: 'soft' }, t('dl.space', size(s.free), size(s.total)))] : el('p', { class: 'soft' }, t('dl.unavailable')))),
      a && el('button', { class: 'button ring', type: 'button', onclick: dark }, t('dl.screen_off'))]);
  }
  return { box, name: 'downloads', enter() { pill = -1; ended = ''; if (state) draw(); readFiles(); }, tick() {
    const now = state.queue.map(i => i.id + i.state).join();
    if (now !== last) { last = now; readFiles(); }
    draw();
  } };
}

const dark = () => act('settings', { set: 'dark' }, t('web.dark'));

// ---- What is in the console ----------------------------------------------------------------------------

function Library() {
  const box = el('section'), count = el('span', { class: 'count' }), grid = el('div', { class: 'grid' }), body = el('div', {}, grid), kinds = { games: true, ports: true, homebrew: true };
  let data = null, q = '', sort = 'sort.newest', seen = '';
  const button = el('button', { class: 'pill ring', type: 'button', onclick: () => openFilters(() => [{ key: 'kind', name: t('library.kinds'), undo: t('library.all_kinds'), options: Object.keys(kinds).map(k => ({ id: k, name: t('nav.' + k), count: data ? data.items.filter(i => i.kind === k).length : 0, on: kinds[k] })) }, orderPage(sort)],
    (p, o) => { if (p.key === 'sort') sort = o.id; else kinds[o.id] = !kinds[o.id]; draw(); }, () => { for (const k in kinds) kinds[k] = true; draw(); }) });
  const text = field('', t('search.by_name'), v => { q = v; draw(); }), news = el('button', { class: 'pill light ring', type: 'button', hidden: true, onclick: showUpdates });
  box.append(el('header', { class: 'head' }, el('h1', {}, t('nav.library')), count, el('div', { class: 'tools' }, news, text, button)), body);
  const plain = s => (s || '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase();

  function draw() {
    const on = Object.values(kinds).filter(Boolean).length, all = data?.items || [];
    button.textContent = on < 3 ? t('list.filters_n', on) : t('list.filters');
    news.hidden = !state?.updates;
    news.textContent = many(state?.updates || 0, 'updates.short_one', 'updates.short');
    if (!data || (data.state === 'loading' && !all.length)) { put(grid, 'loading', () => Array.from({ length: 18 }, () => el('div', { class: 'blank' }))); return; }
    const by = { 'sort.name_asc': (a, b) => a.name.localeCompare(b.name), 'sort.name_desc': (a, b) => b.name.localeCompare(a.name), 'sort.newest': (a, b) => b.when - a.when, 'sort.oldest': (a, b) => (a.when || Infinity) - (b.when || Infinity), 'sort.largest': (a, b) => b.size - a.size, 'sort.smallest': (a, b) => (a.size || Infinity) - (b.size || Infinity) };
    const list = all.filter(i => kinds[i.kind] && plain(i.name + ' ' + i.publisher).includes(plain(q))).sort(by[sort]);
    count.textContent = dot(list.length < all.length ? t('list.count_filtered', list.length, all.length) : all.length ? many(all.length, 'list.count_one', 'list.count') : '', list.length === all.length ? size(all.reduce((s, i) => s + i.size, 0)) : '', data.error && all.length ? t('library.no_titles', data.error) : '');
    if (list.length) {
      if (grid.parentNode !== body) body.replaceChildren(grid);
      put(grid, list, () => list.map(i => {
        const badge = i.leaving ? t('library.removing') : i.update ? t('badge.update') : i.kind === 'games' ? '' : t(i.kind === 'ports' ? 'kind.port' : 'kind.homebrew');
        return lights(el('button', { class: i.leaving ? 'card leaving' : 'card', type: 'button', title: i.name, onclick: () => options(i) }, cover({ ...i, score: 0 }, badge), el('span', { class: 'name line' }, i.name),
          el('span', { class: 'sub' }, i.update ? el('span', {}, `${version(i.update.from)} → ${i.update.to}`.trim()) : [el('span', {}, size(i.size, 10) || version(i.version)), i.size > 0 && version(i.version) && el('span', {}, ' · ' + i.version)])), i);
      }));
      return;
    }
    body.replaceChildren(all.length ? message(t('state.nomatch_title'), '', t('state.clear_filters'), () => { q = ''; text.set(''); for (const k in kinds) kinds[k] = true; draw(); })
      : data.error ? message(t('library.error_title'), t('library.error_text', data.error), t('state.retry'), reload) : message(t('library.empty_title'), t('library.empty_text'), t('library.refresh'), reload));
  }
  const reload = () => act('library', { do: 'reload' });

  async function options(i) {
    const can = [...(i.update && !i.update.state ? [['update', t('details.update_to', i.update.to)]] : []), ['play', t('library.play')], ...(i.homebrew && data.links ? [['link', t('library.link')]] : []), ['remove', t(i.homebrew ? 'library.delete' : 'library.remove')]];
    const what = can[await ask(i.name, dot(t(kKinds[i.kind]), i.publisher, version(i.version), size(i.size)), [...can.map(c => c[1]), t('hints.cancel')], can.findIndex(c => c[0] === 'play'))]?.[0];
    if (what === 'update') { const all = await call('updates').catch(() => null), u = all?.items.find(u => u.title ? u.title === i.title : u.name === i.name); if (u) updateOne(u); else showUpdates(); }
    if (what === 'play' && await ask(t('library.play_title', i.name), t('web.play_text'), [t('library.play'), t('hints.cancel')]) === 0) act('library', { id: i.id, do: 'play' }, t('status.opening', i.name));
    if (what === 'link') act('library', { id: i.id, do: 'link' }, t('library.linking', i.name));
    if (what !== 'remove') return;
    let how = 'remove', p;
    if (i.homebrew && i.folder) { p = await ask(t('library.delete_title', i.name), t('library.delete_folder_text', i.folder), [t('library.delete_folder'), t('library.delete_nro'), t('hints.cancel')]); how = p === 0 ? 'remove_folder' : 'remove'; }
    else if (i.homebrew) p = await ask(t('library.delete_title', i.name), t('library.delete_text', i.path), [t('library.delete'), t('hints.cancel')]);
    else p = await ask(t('library.remove_title', i.name), [dot(i.sd ? t('library.in', size(i.sd), state.target[0]) : '', i.nand ? t('library.in', size(i.nand), state.target[1]) : ''), t('library.remove_text')].filter(Boolean).join('. '), [t('library.remove'), t('hints.cancel')]);
    if (p >= 0 && await act('library', { id: i.id, do: how }, t('library.removing'))) load();
  }
  async function load() { try { data = await call('library'); draw(); } catch (e) { complain(e); later(() => { seen = ''; }); } }
  draw();
  return { box, name: 'library', enter() { if (data) load(); }, tick() {
    const now = JSON.stringify([state.library_at, state.updates_at, state.updates, data?.state === 'loading' ? Date.now() : 0, data?.items.some(i => i.leaving) ? Date.now() : 0]);
    if (now !== seen) { seen = now; load(); }
  } };
}

// ---- Search ------------------------------------------------------------------------------------------------

function Search() {
  const box = el('section'), body = el('div');
  let q = '', genre = '', mine = 0, seen = '', calm = true;
  const text = field('', t('search.placeholder'), v => { if (now?.name !== 'search') return; history.replaceState(null, '', '#/search' + (v ? '/' + encodeURIComponent(v) : '')); path = location.hash.slice(2); q = v; genre = ''; load(); });
  text.classList.add('big');
  box.append(text, body);
  async function load() {
    const me = ++mine;
    try {
      const r = await call('search?' + new URLSearchParams(genre ? { genre } : { q }));
      if (me !== mine) return;
      calm = !!r.genres || r.rows.every(x => !x.total);
      if (now?.name === 'search') light(calm ? state?.light : null, calm && 'calm');
      put(body, [r, q, genre, state?.busy], () => {
        if (r.genres) return r.genres.length ? [el('h2', {}, t('search.by_genre')), el('div', { class: 'genres' }, r.genres.map(([name, n, of]) => el('a', { class: of ? 'tile ring lit' : 'tile ring', href: '#/search//' + encodeURIComponent(name) }, of && art('behind', of), el('span', { class: 'grow two' }, name), el('span', { class: of ? '' : 'soft' }, String(n)), of && cover({ ...of, score: 0 }))))] : el('p', { class: 'none' }, t(state?.busy ? 'browse.loading' : 'search.start'));
        if (r.rows.every(x => !x.total)) return message(state?.busy ? t('search.none_yet', genre || q) : t('search.none_title', genre || q), '', t('search.again'), () => { location.hash = '#/search'; text.querySelector('input').focus(); });
        return r.rows.map(x => rail(t(x.key), x.items, x.total));
      });
    } catch (e) { if (me === mine) { complain(e); later(() => { if (me === mine) seen = '?'; }); } }
  }
  return { box, name: 'search', enter(a, b) { const v = decodeURIComponent(a || ''), g = decodeURIComponent(b || ''); if (v !== q || g !== genre || !body.children.length) { q = v; genre = g; text.set(g ? t('search.genre', g) : v); load(); } if (!v && !g && !phone.matches) text.querySelector('input').focus({ preventScroll: true }); }, tick() {
    const now = JSON.stringify(state.tabs);
    if (calm) light(state.light, 'calm');
    if (seen && now !== seen) load();
    seen = now;
  } };
}

// ---- The form of a store: the fields of the console, in its order, and a try before saving ----

const kAddress = /^\s*(https?):\/\/(?:([^/?#]*)@)?(\[[^\]]*\]|[^/?#:]*)(?::(\d*))?([/?#].*)?$/i;
const plain = s => { try { return decodeURIComponent(s); } catch { return s; } };

async function openStore(tab, id, changed) {
  let first = { protocol: 'https', host: '', port: '', path: '/', user: '', name: '', on: true };
  if (id) try { first = await call('store?' + new URLSearchParams({ tab, id })); } catch (e) { complain(e); if (e.message === 'item') changed(); return; }
  let protocol = first.protocol, on = first.on, mine = 0, bare = false; // |bare|: a login pasted without a password: the one kept goes
  const inputs = {};
  const entry = (key, wide, name, help, props) => el('label', { class: 'entry ' + wide }, el('span', {}, t(name)), inputs[key] = el('input', { type: 'text', autocomplete: 'off', autocapitalize: 'none', spellcheck: 'false', value: first[key] || '', oninput: forget, ...props }), el('span', { class: 'help' }, t(help)));
  const choice = (options, now, pick) => { const all = options.map(([v, name]) => el('button', { class: 'pill ring', type: 'button', role: 'radio', onclick: () => { pick(v); forget(); mark(); } }, name)); const mark = () => all.forEach((b, i) => { const it = options[i][0] === now(); b.classList.toggle('on', it); b.classList.toggle('off', !it); b.setAttribute('aria-checked', String(it)); }); mark(); return Object.assign(el('div', { class: 'choice', role: 'radiogroup' }, all), { mark }); };

  // What came of the try is of what was in the fields then.
  function forget() { mine++; tryButton.disabled = false; say('soft', t('web.store_try_help')); }
  function say(kind, text, names) { result.replaceChildren(el('p', { class: kind }, text), names?.length ? el('p', { class: 'soft two' }, t('web.store_first', names.join(' · '))) : ''); }

  const result = el('div', { class: 'result', role: 'status' });
  const protocols = choice([['https', 'https'], ['http', 'http']], () => protocol, v => { protocol = v; });
  const tryButton = el('button', { class: 'button ring', type: 'button', onclick: attempt }, t('web.store_try')), saveButton = el('button', { class: 'button main ring' }, t('settings.save'));
  const flag = el('button', { class: 'tile ring', type: 'button', role: 'switch', 'aria-checked': String(on), onclick: () => { on = !on; flag.setAttribute('aria-checked', String(on)); } }, el('span', { class: 'grow' }, el('span', { class: 'name' }, t('settings.enabled')), el('span', { class: 'help' }, t('settings.enabled_help'))), el('i', { class: 'switch' }));
  const form = el('form', { noValidate: true, autocomplete: 'off', onsubmit: e => { e.preventDefault(); save(); } }, el('h1', {}, t(id ? 'settings.edit_catalog' : 'settings.add_catalog')),
    !id && el('div', { class: 'entry' }, el('span', {}, t('settings.which_tab')), choice(['games', 'ports', 'homebrew'].map(k => [k, t('nav.' + k)]), () => tab, v => { tab = v; }), el('span', { class: 'help' }, t('settings.which_tab_text'))),
    el('div', { class: 'fields' }, el('div', { class: 'entry one' }, el('span', {}, t('settings.protocol')), protocols),
      entry('host', '', 'settings.host', 'settings.host_help', { inputmode: 'url', maxLength: 500, placeholder: t('settings.required'), onchange: split }),
      entry('port', 'one', 'settings.port', 'settings.port_help', { inputmode: 'numeric', maxLength: 5, placeholder: t('settings.optional') }),
      entry('path', 'all', 'settings.path', 'settings.path_help', { inputmode: 'url', maxLength: 500, onchange: split }),
      entry('user', '', 'settings.user', 'settings.user_help', { maxLength: 100, placeholder: t('settings.optional') }),
      entry('password', '', 'settings.password', 'web.store_plain', { type: 'password', autocomplete: 'new-password', maxLength: 100, placeholder: t(first.has_password ? 'web.store_keep' : 'settings.optional') }),
      entry('name', '', 'settings.catalog_name', 'settings.name_help', { autocapitalize: 'sentences', maxLength: 40, placeholder: t('settings.optional') }), el('div', { class: 'entry flag' }, flag)),
    el('footer', {}, result, el('div', { class: id ? 'buttons' : 'buttons three' }, id && el('button', { class: 'button ring', type: 'button', onclick: remove }, t('hints.remove')), el('span', { class: 'grow' }), el('button', { class: 'button ring', type: 'button', onclick: () => d.leave() }, t('hints.cancel')), tryButton, saveButton)));
  const values = () => ({ tab, id, protocol, ...Object.fromEntries(Object.entries(inputs).filter(([k, i]) => k !== 'password' || i.value || bare).map(([k, i]) => [k, i.value])), on });
  const d = modal('store-form', form), start = JSON.stringify(values());
  forget();
  if (!phone.matches) inputs.host.focus();
  d.leave = async () => {
    if (JSON.stringify(values()) === start) { d.close(); return; }
    const answer = await ask(t('settings.unsaved_title'), t('settings.unsaved_text'), [t('settings.save'), t('settings.discard'), t('settings.keep_editing')]);
    if (answer === 0) save(); else if (answer === 1) d.close();
  };
  d.addEventListener('close', () => { mine++; });

  // A whole address in one of the fields fills the others.
  function split(e) {
    const at = kAddress.exec(e.target.value);
    if (!at) return;
    protocol = at[1].toLowerCase();
    protocols.mark();
    inputs.host.value = at[3]; inputs.port.value = at[4] || ''; inputs.path.value = at[5] ? at[5].replace(/^(?!\/)/, '/').trimEnd() : '/';
    if (at[2] !== undefined) { const c = at[2].indexOf(':'); bare = c < 0; if (bare) inputs.password.placeholder = t('settings.optional'); inputs.user.value = plain(c < 0 ? at[2] : at[2].slice(0, c)); inputs.password.value = c < 0 ? '' : plain(at[2].slice(c + 1)); }
  }
  for (const k of ['host', 'path']) inputs[k].addEventListener('paste', e => setTimeout(() => split(e)));

  function wrong(e) {
    if (e.status === 401) return;
    say('bad', why(e));
    ({ 'settings.need_host': inputs.host, 'settings.bad_port': inputs.port, password: inputs.password })[e.message]?.focus();
  }
  async function attempt() {
    forget();
    const now = mine;
    tryButton.disabled = true;
    say('soft', t('web.store_trying'));
    try {
      const asked = await call('store', { do: 'try', ...values() });
      while (now === mine) {
        const r = await call('store/try?id=' + asked.id);
        if (now !== mine) return;
        if (r.said) { say(r.said.tone, r.said.text, r.names); break; }
        if (r.got) say('soft', t('web.store_trying_size', size(r.got)));
        await new Promise(done => setTimeout(done, 500));
      }
    } catch (e) { if (now === mine) wrong(e); }
    if (now === mine) tryButton.disabled = false;
  }
  async function send(body, said) {
    saveButton.disabled = true;
    try { await call('store', body); toast(said); d.close(); changed(); poll(); } catch (e) { forget(); wrong(e); }
    saveButton.disabled = false;
  }
  function save() { if (!saveButton.disabled) send({ do: 'save', ...values() }, t('web.store_saved')); }
  async function remove() { if (await ask(t('settings.remove_title'), t('settings.remove_text', first.name || first.host), [t('hints.remove'), t('hints.cancel')]) === 0) send({ do: 'remove', tab, id }, t('web.store_removed')); }
}

// The screen of the console in few strokes, with the tabs where they would be: the same drawing of the app.
function preview(side) {
  const all = [], block = (x, y, w, h, light) => { const i = el('i'); Object.assign(i.style, { left: x / 19.2 + '%', top: y / 10.8 + '%', width: w / 19.2 + '%', height: h / 10.8 + '%', opacity: light }); all.push(i); };
  const strong = .86, soft = .35, faint = .15, dx = side ? 88 : 0, dy = side ? -72 : 0, right = 1864;
  if (side) { block(32, 32, 88, 1016, faint); for (let i = 0; i < 8; i++) block(56, (i < 5 ? 128 : 356) + 88 * i, 40, 40, i ? soft : strong); }
  else { for (let i = 0; i < 5; i++) block(56 + 236 * i, 52, 196, 36, i ? soft : strong); for (let i = 0; i < 3; i++) block(right - 40 - 80 * i, 50, 40, 40, soft); }
  const x = 56 + dx, y = 140 + dy, list = 380, big = right - x - list - 32, h = 500 - dy, cell = (right - x - 160) / 6;
  block(x, y, big, h, faint); block(x + 56, y + h - 116, 260, 60, strong); block(x + 56, y + 80, 520, 44, soft); block(x + 56, y + 152, 380, 26, soft);
  for (let i = 0; i < 4; i++) block(right - list, y + (h + 24) / 4 * i, list, (h + 24) / 4 - 24, faint);
  for (let i = 0; i < 6; i++) block(x + (cell + 32) * i, y + h + 44, cell, cell, soft);
  return el('span', { class: 'screen ring' }, all);
}

// ---- Settings ------------------------------------------------------------------------------------------------

function Settings() {
  const box = el('section', { class: 'fit' }), menu = el('nav', { class: 'sections pane' }), part = el('div', { class: 'part pane' });
  const all = [['stores', 17], ['downloads', 4], ['language', 18], ['themes', 11], ['update', 19], ['web', 14], ['about', 8]];
  box.append(el('header', { class: 'head' }, el('h1', {}, t('nav.settings'))), el('div', { class: 'settings columns' }, menu, part));
  let at = 'stores', s = null, file = null, log = 'network', said = ['', ''], seen = '', notes = '', notesOf = '', leaving = '';

  async function set(body, text) { if (await act('settings', body, text)) load(); }
  const row = (o) => el('button', { class: 'tile ring', type: 'button', role: o.on === undefined ? undefined : o.radio ? 'radio' : 'switch', 'aria-checked': o.on === undefined ? undefined : String(!!o.on), onclick: o.run },
    el('span', { class: 'grow' }, el('span', { class: 'name two' }, o.name), o.help && el('span', { class: (o.tone || 'help') + ' two' }, o.help)), o.value && el('span', { class: 'value' }, o.value), o.on !== undefined && (o.radio ? el('i', { class: 'radio' }, icon(6)) : [el('span', { class: 'value state' }, t(o.on ? 'settings.on' : 'settings.off')), el('i', { class: 'switch' })]));
  const group = (...rows) => el('div', { class: 'options' }, rows.flat().filter(Boolean).map(row));
  const flip = (key, name, help) => ({ name: t(name), help: t(help), on: s[key], run: () => set({ set: key, on: !s[key] }) });

  const parts = {
    stores: () => [el('p', {}, t('settings.stores_text')), el('button', { class: 'button main ring add', type: 'button', onclick: () => openStore('games', '', load) }, '+  ' + t('settings.add_catalog')), ...['games', 'ports', 'homebrew'].flatMap(k => [el('h3', {}, t({ games: 'settings.games_catalog', ports: 'settings.ports_catalog', homebrew: 'settings.homebrew_catalog' }[k])),
      s.stores[k].length ? el('div', { class: 'options' }, s.stores[k].map(c => el('div', { class: 'store' }, row({ name: c.name, help: c.said.text, tone: c.said.tone === 'good' ? '' : c.said.tone, on: c.on, run: () => set({ set: 'store', tab: k, id: c.id, on: !c.on }) }), el('button', { class: 'button ring', type: 'button', 'aria-label': t('hints.change') + ': ' + c.name, onclick: () => openStore(k, c.id, load) }, t('hints.change'))))) : el('p', {}, t('settings.not_set'))]), el('p', {}, t('web.stores_note')), el('p', {}, t('notice.short'))],
    downloads: () => [el('p', {}, t('settings.dest_text')), group(s.choose ? [false, true].map(n => ({ radio: true, name: t(n ? 'settings.nand' : 'settings.sd_card'), help: t(n ? 'settings.nand_help' : 'settings.sd_help'), value: state.space[+n].ok ? t('details.free', size(state.space[+n].free)) : '', on: s.nand === n, run: () => set({ set: 'nand', on: n }) })) : [],
      flip('delete_after', 'settings.delete_after', 'settings.delete_after_help'), flip('several', 'settings.several', 'settings.several_help'), s.ignored > 0 && { name: t('settings.ignored'), help: t('settings.ignored_help'), value: String(s.ignored), run: () => set({ set: 'ignored' }, t('settings.ignored_back')) })],
    language: () => [el('p', {}, t('settings.language_help')), group([['pt-BR', 'lang_ptbr'], ['en-US', 'lang_en'], ['es', 'lang_es']].map(([v, k]) => ({ radio: true, name: t('settings.' + k), help: t(`settings.${k}_help`), on: s.language === v, run: async () => { if (s.language !== v && await act('settings', { set: 'language', value: v })) location.reload(); } })))],
    themes: () => [el('p', {}, t(phone.matches ? 'web.themes_phone' : 'settings.themes_text')), el('div', { class: 'themes', role: 'radiogroup' }, [false, true].map(v => el('button', { type: 'button', role: 'radio', 'aria-checked': String(s.side === v), onclick: () => set({ set: 'side', on: v }) }, preview(v),
      el('i', { class: 'radio' }, icon(6)), el('span', { class: 'name' }, t(v ? 'settings.menu_side' : 'settings.menu_titles')), el('span', { class: 'help' }, t(v ? 'settings.menu_side_help' : 'settings.menu_titles_help')))))],
    update: () => [el('p', {}, t('update.help')), group(flip('auto', 'update.auto', 'update.auto_help'), flip('beta', 'update.beta', 'update.beta_help')), own.box, el('h3', {}, t('web.update_title')), el('p', {}, dot(t('update.current', state.version), t('details.free', size(state.space[0].free)), state.applet ? t('web.applet') : '')), sender(),
      el('h3', {}, t('web.logs_title')), el('div', { class: 'pills' }, [['network', 'web.log_network'], ['covers', 'web.log_covers']].map(([k, name]) => el('button', { class: 'pill ring ' + (log === k ? 'on' : 'off'), type: 'button', onclick: () => { log = k; draw(true); } }, t(name))), el('button', { class: 'pill ring', type: 'button', onclick: readLog }, t('web.refresh'))), el('pre', { class: 'log', id: 'log', tabindex: '0' })],
    web: () => [el('p', {}, t('webset.text')), el('div', { class: 'panel' }, el('p', {}, t('web.asleep'))), el('div', { class: 'send' }, el('button', { class: 'button ring', type: 'button', onclick: dark }, t('dl.screen_off')))],
    about: () => [el('p', {}, t('settings.about_text')), el('div', { class: 'panel about-app' }, icon(8), el('div', {}, el('h2', {}, 'NewBrew'), el('p', { class: 'soft' }, t('settings.version', state.version)), el('p', { class: 'soft' }, t('settings.about_help')))), el('p', {}, t('settings.about_license'), ' ', el('a', { href: 'https://github.com/grouland/NewBrew', target: '_blank', rel: 'noopener noreferrer' }, 'github.com/grouland/NewBrew')), el('p', {}, t('notice.text'))],
  };

  // ---- A new version, found by the app: what its own Settings say, and the same button ----
  const own = { said: el('p', { role: 'status' }), bar: bar(0, true), button: el('button', { class: 'button ring', type: 'button', onclick: press }), side: el('p', { class: 'grow soft' }), where: el('p', { class: 'warn' }), news: el('div') };
  own.box = el('div', { class: 'panel own' }, own.said, own.bar, el('div', { class: 'send' }, own.button, own.side), own.where, own.news);
  const waiting = () => leaving || state.update.state === 'checking';
  function drawOwn() {
    const u = state.update, down = u?.state === 'downloading', text = (e, s) => { if (e.textContent !== s) e.textContent = s; e.hidden = !s; };
    own.box.hidden = !u;
    if (!u) return;
    text(own.said, leaving || u.said.text);
    own.said.className = leaving ? '' : u.said.tone;
    own.bar.hidden = !down;
    own.bar.firstChild.style.setProperty('--at', u.size ? u.done / u.size : 0);
    text(own.button, u.label);
    own.button.classList.toggle('main', !down);
    own.button.disabled = !!waiting();
    text(own.side, u.state === 'available' ? size(u.size) : down ? `${size(u.done) || '0 B'} / ${size(u.size)}` : u.state === 'failed' ? u.detail : '');
    text(own.where, u.version ? u.where : '');
    if (u.version && u.version !== notesOf) { notesOf = u.version; notes = ''; call('version').then(r => { notes = r.notes; drawOwn(); }).catch(() => { notesOf = ''; }); }
    put(own.news, u.version ? notes : '', () => u.version && notes && [el('h3', {}, t('update.news')), el('p', { class: 'soft notes' }, notes)]);
  }
  async function press() {
    const u = state.update;
    if (sending || waiting()) return;
    if (u.state !== 'ready') { await act('version', { do: u.state === 'available' || (u.state === 'failed' && u.version) ? 'download' : u.state === 'downloading' ? 'cancel' : 'check' }); return; }
    const tell = s => { leaving = s; drawOwn(); };
    sending = true;
    try {
      if (!await close('version', { do: 'apply' })) return;
      tell(t(state.reopens ? 'web.swapping' : 'web.swap_by_hand', u.version));
      if (state.reopens) await back(u.version, tell);
    } catch (e) { leaving = ''; complain(e); } finally { sending = false; }
  }
  // Asks first when something is in the queue; false: it stays open.
  async function close(path, body) {
    for (let anyway = false; ; anyway = true) {
      try { await call(path, { ...body, anyway }); return true; } catch (e) {
        if (e.message !== 'pending' || anyway) throw e;
        if (await ask(t('update.exit_title'), t('web.pending', e.body.count), [t('web.reopen_now'), t('hints.cancel')]) !== 0) return false;
      }
    }
  }

  // ---- A new version, sent from here ----
  function sender() {
    const input = el('input', { type: 'file', accept: '.nro', id: 'file', onchange: e => choose(e.target.files[0]) });
    return el('div', {}, el('label', { class: 'drop' }, icon(4), el('strong', { id: 'file-name' }, file ? dot(file.name, size(file.size)) : t('web.drop')), el('span', { class: 'soft' }, t('web.drop_help')), input),
      el('div', { class: 'send' }, el('div', { class: 'bar', id: 'progress', hidden: true }, el('i')), el('button', { class: 'button main ring', type: 'button', id: 'send', disabled: !file || sending, onclick: send }, t('web.send')), el('p', { class: 'grow ' + said[1], id: 'update-text', role: 'status' }, said[0])));
  }
  function choose(f) {
    if (!f || sending) return;
    file = f;
    $('file-name').textContent = dot(f.name, size(f.size));
    $('send').disabled = false;
    say('');
  }
  function say(text, kind = '') { said = [text, kind]; const p = $('update-text'); if (p) { p.textContent = text; p.className = 'grow ' + kind; } }

  const upload = () => new Promise((done, fail) => {
    const x = new XMLHttpRequest(), start = performance.now();
    x.open('POST', '/api/update');
    x.setRequestHeader('X-NewBrew', '1');
    x.setRequestHeader('Content-Type', 'application/octet-stream');
    x.upload.onprogress = e => { $('progress')?.firstChild.style.setProperty('--at', e.loaded / e.total); say(t('web.sending', Math.floor(e.loaded / e.total * 100), speed(e.loaded / Math.max(.1, (performance.now() - start) / 1000)))); };
    x.onerror = () => fail(new TypeError('network'));
    x.onload = () => {
      let body = {};
      try { body = JSON.parse(x.responseText); } catch { }
      if (x.status === 200) { done(body); return; }
      if (x.status === 401) showLogin();
      fail(new Refused(x.status, body));
    };
    x.send(file);
  });

  async function send() {
    if (!file || sending) return;
    sending = true;
    $('send').disabled = true;
    $('progress').hidden = false;
    try {
      const got = await upload();
      if (!await close('restart', {})) { say(t('web.kept'), 'warn'); return; }
      say(t(state?.reopens ? 'web.reopening' : 'web.open_by_hand', got.version), 'soft');
      if (state?.reopens) await back(got.version, s => say(s, 'bad'));
    } catch (e) { say(why(e), 'bad'); } finally {
      sending = false;
      if ($('progress')) $('progress').hidden = true;
      if ($('send')) $('send').disabled = !file;
    }
  }
  // Until the new one answers. It asks nothing in the first seconds: this one is still leaving.
  async function back(version, tell) {
    await new Promise(r => setTimeout(r, 4000));
    for (let i = 0; i < 45; i++) {
      try { renew((await call('state')).version); return; } catch (e) { if (e.status === 401) return; }
      await new Promise(r => setTimeout(r, 2000));
    }
    tell(t('web.not_back', version));
  }

  async function readLog() {
    const p = $('log');
    if (!p) return;
    try { p.textContent = await call('log?name=' + log) || t('web.log_empty'); p.scrollTop = p.scrollHeight; } catch (e) { if (e.status !== 401) p.textContent = why(e); }
  }

  // The mark of the section slides to the new one, as that of the tabs.
  let marked = '';
  function mark(from) {
    if (marked === at || !menu.clientWidth) return;
    const a = menu.querySelector('[aria-current]'), slides = marked && from && !still.matches;
    marked = at;
    if (phone.matches) menu.scrollTo({ left: a.offsetLeft - (menu.clientWidth - a.offsetWidth) / 2, behavior: slides ? 'smooth' : 'auto' });
    if (slides) a.querySelector('.here').animate([{ transform: `translate(${from.x - a.offsetLeft}px, ${from.y - a.offsetTop}px)`, width: from.w + 'px' }, { transform: 'none', width: a.offsetWidth + 'px' }], { duration: 450, easing: 'cubic-bezier(.16, 1, .3, 1)' });
  }

  function draw(again) {
    const found = waits(), old = marked !== at && menu.querySelector('[aria-current]'), from = old && { x: old.offsetLeft, y: old.offsetTop, w: old.offsetWidth };
    put(menu, [at, found], () => all.map(([k, i]) => el('a', { class: 'ring', href: '#/settings/' + k, 'aria-current': k === at ? 'page' : undefined }, k === at && el('i', { class: 'here' }), icon(i), t('settings.sec_' + k), k === 'update' && found && el('i', { class: 'dot' }))));
    mark(from);
    if (state && box.isConnected) light(state.light, 'calm');
    if (!s || !state || (sending && !again)) return;
    if (again) part.shown = '';
    put(part, [at, s, at === 'downloads' ? state.space.map(x => size(x.free)) : 0], () => [el('h2', {}, t('settings.sec_' + at)), ...parts[at]()]);
    if (at === 'update') drawOwn();
    if (at === 'update' && $('log')?.textContent === '') readLog();
  }
  async function load() { try { s = await call('settings'); draw(); } catch (e) { complain(e); later(() => { seen = ''; }); } }
  return { box, name: 'settings', choose, say, press, open: () => at === 'update', enter(a, b, fresh) { if (fresh) marked = ''; at = all.some(x => x[0] === a) ? a : 'stores'; draw(); load(); }, tick() {
    const now = JSON.stringify([state.tabs, state.side]);
    if (now !== seen) { seen = now; load(); } else draw();
  } };
}

// ---- The frame: tabs, light, status ------------------------------------------------------------------------------

const kTabs = [['discover', 0], ['games', 1], ['ports', 2], ['homebrew', 10], ['library', 9]], kTools = [['search', 3], ['downloads', 4], ['settings', 5]];
const make = { discover: Discover, games: () => Shelf('games'), ports: () => Shelf('ports'), homebrew: () => Shelf('homebrew'), library: Library, search: Search, downloads: Downloads, settings: Settings };
let made = {}, now = null, tab = 'discover', path = '', scrolls = new Map();

// A new version of the app, until it is in place. One that failed can be tried again.
const waits = () => ['available', 'ready'].includes(state?.update?.state) || (state?.update?.state === 'failed' && !!state.update.version);

// The button under the mug: the section of the settings, with the download already going.
function openUpdate() {
  const there = path === 'settings/update';
  if (!there) location.hash = '#/settings/update';
  if (state.update.state !== 'ready') act('version', { do: 'download' }); else if (there) now.press();
}

function drawTop() {
  document.body.classList.toggle('side', !!state?.side);
  const link = ([k, i]) => el('a', { class: 'ring', href: '#/' + k, 'aria-current': k === tab ? 'page' : undefined, 'aria-label': t('nav.' + k), title: t('nav.' + k), onclick: () => { if (path === k) scrollTo({ top: 0, behavior: 'smooth' }); } }, k === tab && el('i', { class: 'here' }), icon(i), el('span', {}, t('nav.' + k)),
    k === 'downloads' && state?.pending > 0 && [el('b', { class: 'n' }, state.pending > 9 ? '9+' : String(state.pending)), bar((state.queue.find(q => q.state === 'active')?.percent || 0) / 100)], ((k === 'library' && state?.updates > 0) || (k === 'settings' && waits())) && el('i', { class: 'dot' }));
  put($('tabs'), [tab, state?.updates > 0], () => kTabs.map(link));
  put($('tools'), [tab, waits(), state?.pending, state?.queue.find(q => q.state === 'active')?.percent], () => kTools.map(link));
  // Almost empty until then.
  $('brand').firstElementChild.className = 'icon ' + (waits() || state?.update?.state === 'downloading' ? 'i16' : 'i8');
  const u = $('update');
  document.body.classList.toggle('waits', waits());
  u.hidden = !waits();
  if (!u.hidden) { u.title = t('details.update_to', state.update.version); u.setAttribute('aria-label', u.title); put(u, u.title, () => [icon(4), el('span', { class: 'short' }, t('update.exit_yes')), el('span', { class: 'long line' }, u.title)]); }
  const b = state?.battery, box = $('battery');
  box.hidden = !b;
  if (!b) return;
  box.className = b.charging ? 'charging' : b.percent <= 15 ? 'low' : '';
  box.title = t(b.charging ? 'web.battery_charging' : 'web.battery', b.percent);
  box.setAttribute('aria-label', box.title);
  put(box, b, () => [el('span', {}, b.percent + '%'), el('i', { class: 'cell' }, el('i', { at: b.percent / 100 }), b.charging && icon(15))]);
}

let wasBusy = false, doneTimer = 0;
function drawStatus() {
  const s = $('status');
  if (state.busy) { wasBusy = true; clearTimeout(doneTimer); put(s, [state.stores, state.ratio], () => [bar(state.ratio), el('span', { class: 'line' }, state.stores.text)]); return; }
  if (state.stores.text) { wasBusy = false; put(s, state.stores, () => el('span', { class: state.stores.tone + ' line' }, state.stores.text)); return; }
  if (!wasBusy) { if (!doneTimer) put(s, '', () => []); return; }
  wasBusy = false;
  put(s, 'done', () => [icon(6), el('span', {}, t('status.updated'))]);
  doneTimer = setTimeout(() => { doneTimer = 0; put(s, '', () => []); }, 4000);
}

// The columns that scroll by themselves. The menu of the settings stays where it is.
const panes = () => [...$('view').querySelectorAll('.pane:not(nav)')];

function route() {
  if ($('top').hidden) return;
  const [name = '', a, b] = location.hash.slice(2).split('/'), known = name === 'item' && a ? 'item' : make[name] ? name : 'discover', before = now;
  closeAll();
  scrolls.set(path, [scrollY, ...panes().map(p => p.scrollTop)]);
  path = location.hash.slice(2) || 'discover';
  now?.leave?.();
  if (known === 'item') now = Item(a, tab); else { now = made[known] ??= make[known](); }
  const order = [...kTabs, ...kTools].map(x => x[0]), step = order.indexOf(known) - order.indexOf(tab);
  // The tab the item was opened from stays marked, as in the app.
  if (known !== 'item') tab = known;
  const swap = () => {
  document.body.classList.remove('open');
  drawTop();
  if (now !== before) {
    const s = document.documentElement.style;
    s.setProperty('--from', known === 'item' || before?.name === 'item' ? '0' : step < 0 ? '-5.6rem' : step > 0 ? '5.6rem' : '0');
    s.setProperty('--rise', known === 'item' ? '2.6rem' : '0');
    $('view').replaceChildren(now.box);
    if (known !== 'item' && known !== 'discover') $('light').classList.remove('strong', 'calm');
    document.title = known === 'item' ? 'NewBrew' : `${t('nav.' + known)} · NewBrew`;
  }
  now.enter?.(a, b, now !== before);
  if (state) now.tick();
  const [y = 0, ...at] = known === 'item' ? [] : scrolls.get(path) || [];
  scrollTo(0, y);
  panes().forEach((p, i) => { p.scrollTop = at[i] || 0; });
  };
  moved++;
  if (document.startViewTransition && before && before !== now && !still.matches && !document.hidden) { const v = document.startViewTransition(swap); v.ready.catch(() => {}); v.finished.catch(() => {}); } else swap();
  poll();
}
const goBack = () => { if (moved > 1) history.back(); else location.hash = '#/' + (now?.from?.() || 'discover'); };

// The page is part of the app: the new version brings its own. The browser is still in, because
// the PIN and the key stay in the settings.
function renew(version) {
  sessionStorage.setItem('installed', version);
  location.reload();
}

async function poll() {
  clearTimeout(timer);
  if (!document.hidden && !$('top').hidden && !sending) {
    try {
      const before = state?.version, s = await call('state');
      if (before && before !== s.version) { renew(s.version); return; }
      state = s;
      $('lost').hidden = true;
      drawTop();
      drawStatus();
      now?.tick();
    } catch (e) {
      if (e.status === 401) return;
      if (!(e instanceof Refused) && !(e instanceof TypeError)) console.error(e);
      $('lost').textContent = t(e instanceof Refused ? 'web.error_busy' : 'web.lost');
      $('lost').hidden = false;
    }
  }
  clearTimeout(timer);
  timer = setTimeout(poll, state?.pending || state?.busy || ['checking', 'downloading'].includes(state?.update?.state) || now?.name === 'downloads' ? 1000 : 2500);
}

function showLogin() {
  clearTimeout(timer);
  closeAll();
  now?.leave?.();
  state = now = null;
  made = {};
  $('view').replaceChildren();
  $('status').replaceChildren();
  $('lost').hidden = $('top').hidden = true;
  $('login').hidden = false;
  $('pin').focus();
}

async function login(pin) {
  try { await call('login', { pin }); $('pin').value = $('pin-error').textContent = ''; return true; } catch (e) {
    $('pin-error').textContent = e.message === 'locked' ? t('web.error_locked', e.body.seconds) : why(e);
    $('pin').value = '';
    return false;
  }
}

function enter() {
  $('login').hidden = true;
  $('top').hidden = false;
  const installed = sessionStorage.getItem('installed');
  sessionStorage.removeItem('installed');
  if (installed) history.replaceState(null, '', '#/settings/update');
  route();
  if (installed) { made.settings.say(t('web.installed', installed), 'good'); toast(t('web.installed', installed)); }
}

async function start() {
  // With the PIN of the code that was read, which leaves the address at once.
  const pin = /^#(\d{6})$/.exec(location.hash);
  if (pin) history.replaceState(null, '', '/');
  $('login').onsubmit = e => e.preventDefault();
  try { T = await call('texts'); } catch { if (pin) history.replaceState(null, '', '/#' + pin[1]); setTimeout(start, 2000); return; }
  document.documentElement.lang = T.lang;
  for (const e of document.querySelectorAll('[data-t]')) e.textContent = t(e.dataset.t);
  $('expand').setAttribute('aria-label', t('hints.menu'));
  $('toasts').setAttribute('popover', 'manual');
  history.scrollRestoration = 'manual';
  $('update').onclick = openUpdate;
  $('expand').onclick = () => document.body.classList.toggle('open');
  $('login').onsubmit = async e => { e.preventDefault(); $('pin-error').textContent = ''; if (await login($('pin').value.replace(/\D/g, ''))) enter(); };
  $('pin').oninput = () => { if ($('pin').value.replace(/\D/g, '').length === 6) $('login').requestSubmit(); };
  addEventListener('pointermove', follow, { passive: true });
  addEventListener('hashchange', route);
  addEventListener('scroll', () => document.body.classList.toggle('scrolled', scrollY > 8), { passive: true });
  document.addEventListener('visibilitychange', () => { if (!document.hidden) poll(); });
  document.addEventListener('pointerdown', e => { if (!$('top').contains(e.target)) document.body.classList.remove('open'); });
  addEventListener('keydown', e => {
    if (e.target.matches?.('input') || e.ctrlKey || e.metaKey || e.altKey || document.querySelector('dialog') || $('top').hidden) return;
    if (e.key === '/') { e.preventDefault(); location.hash = '#/search'; }
    if ((e.key === 'Escape' || e.key === 'Backspace') && now?.name === 'item') goBack();
  });
  for (const name of ['dragover', 'dragleave', 'drop']) addEventListener(name, e => {
    e.preventDefault();
    document.querySelector('.drop')?.classList.toggle('over', name === 'dragover');
    if (name === 'drop' && now?.name === 'settings' && now.open()) now.choose(e.dataTransfer.files[0]);
  });
  if (pin && !await login(pin[1])) { const text = $('pin-error').textContent; showLogin(); $('pin-error').textContent = text; return; }
  try { state = await call('state'); } catch (e) { if (e.status === 401) return; }
  enter();
}

start();
