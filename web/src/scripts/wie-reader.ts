// The War in the Earth reader (library/wie): a table of contents, full-text search and a
// reading view over the files under /gen/wie/<version>/. The page exists in Simplified
// Chinese and in Japanese; each shows its own text first and the other on request.
// Routes are plain hashes kept from the first, local edition: #<chapter>/<section>/L<row>.
//
// One file per section and per language (<chapter>-<section>.<zh|ja>.json), so a reader
// fetches the section in front of them, in their language; the other language comes when
// they ask for it, and the two whole-book files (all.<lang>.json) on the first search.

type Row = [number, string, string]; // row id, text, kind ('' | major | divider)
interface Section { id: string; label: string; labelJa: string; path: string; n: number; parts: [number, string, string][] }
interface Chapter { key: string; title: string; titleJa: string; short: string; code: string; originalTitle?: string; author?: string; note?: string; noteJa?: string; sections: Section[] }
interface Index { chapters: Chapter[]; faces: Record<string, [string, string]>; units: { id: string; zh: string; ja: string }[]; notes: string[]; glossary: { title: string; items: [string, string][] }[] }
interface Body { rows: Row[]; cast: [number, [number, number][]][] }
type All = Record<string, [number, string][]>;

const SRC = 'https://wie.s10.xrea.com/';

export async function initWie() {
  const root = document.querySelector<HTMLElement>('[data-wie]');
  if (!root) return;
  const ja = root.dataset.lang === 'ja', mine = ja ? 'ja' : 'zh', other = ja ? 'zh' : 'ja';
  const BASE = `/gen/wie/${root.dataset.v}/`;
  const T = ja
    ? { hint: '人名・機体・台詞（日本語または中国語）', found: (n: number) => `${n} 件`, more: 'さらに表示', toc: '目次', other: '中国語訳を表示', rows: (n: number) => `${n} 段`, secs: (n: number) => `${n} 節`, source: '原サイト ↗', parts: 'この節の見出し', cast: 'この場面の登場人物', prev: '← 前の章', next: '次の章 →', by: '投稿者', loading: '読み込み中…', failed: '本文を読み込めませんでした。', back: '← 目次へ' }
    : { hint: '人名、机体、台词，中文或日文', found: (n: number) => `找到 ${n} 段`, more: '再显示一批', toc: '目录', other: '日文对照', rows: (n: number) => `${n} 段`, secs: (n: number) => `${n} 节`, source: '原站日文 ↗', parts: '本节分段', cast: '本段登场', prev: '← 上一章', next: '下一章 →', by: '原站投稿者', loading: '载入中…', failed: '正文没有载入成功。', back: '← 回到目录' };

  const el = <K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, txt?: string) => { const x = document.createElement(tag); if (cls) x.className = cls; if (txt != null) x.textContent = txt; return x; };
  const link = (text: string, href: string, cls?: string) => { const a = el('a', cls, text); a.href = href; return a; };
  const $ = (sel: string) => root.querySelector<HTMLElement>(sel)!;
  const home = $('[data-wie-home]'), read = $('[data-wie-read]'), catalog = $('[data-wie-catalog]');
  const cache = new Map<string, Promise<any>>();
  const get = <X>(name: string): Promise<X> => { let p = cache.get(name); if (!p) { p = fetch(BASE + name).then((r) => { if (!r.ok) throw new Error(name); return r.json(); }); p.catch(() => cache.delete(name)); cache.set(name, p); } return p; };

  let index: Index;
  try { index = await get<Index>('index.json'); } catch { $('[data-wie-status]').textContent = T.failed; return; }
  $('[data-wie-status]').hidden = true;
  const chapters = index.chapters, byKey = new Map(chapters.map((c) => [c.key, c]));
  const title = (c: Chapter) => (ja ? c.titleJa : c.title);
  const label = (s: Section) => (ja ? s.labelJa : s.label);
  const route = (c: Chapter, s?: Section, n?: string) => '#' + [c.key, s?.id, n].filter(Boolean).join('/');
  const isSide = (c: Chapter) => c.key.startsWith('ss'), isSub = (c: Chapter) => /[ab]$/.test(c.key);
  const total = (c: Chapter) => c.sections.reduce((n, s) => n + s.n, 0);

  // Table of contents.
  const main = $('[data-wie-main]'), side = $('[data-wie-side]');
  for (const c of chapters) {
    if (isSide(c)) {
      const a = link('', route(c), 'wie-side'); a.append(el('b', '', title(c).replace(/^玩家短篇 · /, '')), el('span', '', `${c.code}　${T.by} ${c.author ?? ''}　${T.rows(total(c))}`)); side.append(a); continue;
    }
    const li = el('li', isSub(c) ? 'sub' : ''), a = link('', route(c));
    const t = el('span', 't', ja ? c.titleJa.replace(/^第\d+回 · /, '') : c.short);
    if (!ja && c.originalTitle) { const i = el('i', '', c.originalTitle); i.lang = 'ja'; t.append(i); }
    a.append(el('span', 'n latin', isSub(c) || c.key === '10b' ? c.code.replace(/ /g, '') : c.key === '00' ? '序' : c.key), t, el('span', 'm', `${T.secs(c.sections.length)} · ${T.rows(total(c))}`));
    li.append(a); main.append(li);
  }
  const unitList = $('[data-wie-units]');
  for (const u of index.units) {
    const li = el('li'), a = link('', '#index'), fr = el('span', 'frame'), im = el('img'), name = ja ? u.ja : u.zh;
    im.src = `${BASE}img/pose-${u.id}.webp`; im.alt = name; im.loading = 'lazy'; im.width = 400; im.height = 400; fr.append(im);
    a.append(fr, el('span', 'name', name));
    a.addEventListener('click', (e) => { e.preventDefault(); location.hash = '#index'; q.value = name; search(); q.scrollIntoView({ block: 'start' }); });
    li.append(a); unitList.append(li);
  }
  const names = root.querySelector<HTMLElement>('[data-wie-names]');
  if (names) {
    for (const p of index.notes) names.append(el('p', '', p));
    for (const g of index.glossary) {
      names.append(el('h3', '', g.title)); const dl = el('dl');
      for (const [j, z] of g.items) { const d = el('div'), dt = el('dt', '', j); dt.lang = 'ja'; d.append(dt, el('dd', '', z)); dl.append(d); }
      names.append(dl);
    }
  }

  // Search: this page's language first, then the other one.
  const q = $('[data-wie-q]') as HTMLInputElement, panel = $('[data-wie-results]'), hits = $('[data-wie-hits]'), more = $('[data-wie-more]'), count = $('[data-wie-count]');
  q.placeholder = T.hint; more.textContent = T.more;
  const norm = (s: string) => s.normalize('NFKC').toLowerCase();
  let matches: [Chapter, Section, number, string][] = [], shown = 0, needle = '', run = 0;
  const excerpt = (s: string) => {
    const p = el('p'), i = norm(s).indexOf(needle);
    if (i < 0) { p.textContent = s.slice(0, 150); return p; }
    const a = Math.max(0, i - 40); p.append((a ? '…' : '') + s.slice(a, i), el('mark', '', s.slice(i, i + needle.length)), s.slice(i + needle.length, i + needle.length + 110)); return p;
  };
  const showHits = () => {
    const part = matches.slice(shown, shown + 40);
    for (const [c, s, id, text] of part) { const li = el('li'); li.append(link(`${title(c)} › ${label(s)}`, route(c, s, 'L' + id)), excerpt(text)); hits.append(li); }
    shown += part.length; more.hidden = shown >= matches.length;
  };
  async function search() {
    needle = norm(q.value.trim()); const now = ++run;
    panel.hidden = !needle; catalog.hidden = !!needle; hits.replaceChildren(); matches = []; shown = 0; more.hidden = true;
    if (!needle) return;
    count.textContent = T.loading;
    let a: All, b: All;
    try { [a, b] = await Promise.all([get<All>(`all.${mine}.json`), get<All>(`all.${other}.json`)]); } catch { count.textContent = T.failed; return; }
    if (now !== run) return;
    for (const c of chapters) for (const s of c.sections) {
      const k = `${c.key}/${s.id}`, pa = a[k] ?? [], pb = b[k] ?? [];
      for (let i = 0; i < pa.length; i++) {
        if (norm(pa[i][1]).includes(needle)) matches.push([c, s, pa[i][0], pa[i][1]]);
        else if (pb[i] && norm(pb[i][1]).includes(needle)) matches.push([c, s, pb[i][0], pb[i][1]]);
      }
    }
    count.textContent = T.found(matches.length); showHits();
  }
  let timer = 0; q.addEventListener('input', () => { clearTimeout(timer); timer = window.setTimeout(search, 200); }); more.addEventListener('click', showHits);

  // Reading view.
  let both = false; try { both = localStorage.getItem('wie-bilingual') === '1'; } catch {}
  const toggle = $('[data-wie-both]') as HTMLButtonElement; toggle.textContent = T.other;
  const reader = $('[data-wie-reader]'), aside = $('[data-wie-parts]');
  let current: { c: Chapter; s: Section } | null = null, shownRoute = 0;
  // The other language, row by row under this one: fetched when first asked for.
  async function fillOther() {
    if (!current || reader.dataset.alt === '1') return;
    const { c, s } = current, now = shownRoute;
    let data: Body; try { data = await get<Body>(`${c.key}-${s.id}.${other}.json`); } catch { return; }
    if (now !== shownRoute || reader.dataset.alt === '1') return;
    const text = new Map(data.rows.map((r) => [r[0], r] as const));
    for (const div of reader.querySelectorAll<HTMLElement>('.row')) {
      const r = text.get(Number(div.id.slice(1))); if (!r || r[2] === 'divider') continue;
      const o = el('p', 'alt', r[1]); o.lang = ja ? 'zh-Hans' : 'ja'; div.append(o);
    }
    reader.dataset.alt = '1';
  }
  const setBoth = (v: boolean) => { both = v; reader.classList.toggle('both', v); toggle.setAttribute('aria-pressed', String(v)); try { localStorage.setItem('wie-bilingual', v ? '1' : '0'); } catch {} if (v) fillOther(); };
  toggle.addEventListener('click', () => setBoth(!both)); reader.classList.toggle('both', both); toggle.setAttribute('aria-pressed', String(both));

  // The section's headings, kept beside the text; the one being read is marked.
  let spy: IntersectionObserver | null = null;
  function partsNav(c: Chapter, s: Section) {
    spy?.disconnect(); spy = null; aside.replaceChildren();
    aside.hidden = s.parts.length < 2; read.classList.toggle('no-parts', aside.hidden);
    if (aside.hidden) return;
    const det = el('details'); det.open = matchMedia('(min-width: 1000px)').matches;
    det.append(el('summary', '', `${T.parts}（${s.parts.length}）`));
    const ol = el('ol'), links = new Map<string, HTMLAnchorElement>();
    for (const [id, z, j] of s.parts) { const li = el('li'), a = link(ja ? j : z, route(c, s, 'L' + id)); links.set('L' + id, a); li.append(a); ol.append(li); }
    det.append(ol); aside.append(det);
    const seen = new Set<string>();
    spy = new IntersectionObserver((es) => {
      for (const e of es) (e.isIntersecting ? seen.add(e.target.id) : seen.delete(e.target.id));
      // The heading in view, else the last one above the window.
      let at = [...links.keys()].find((id) => seen.has(id));
      if (!at) for (const id of links.keys()) { const r = document.getElementById(id)?.getBoundingClientRect(); if (r && r.top < 140) at = id; }
      for (const [id, a] of links) a.toggleAttribute('aria-current', id === at);
      const cur = at && links.get(at); if (cur && det.open) { const o = ol.getBoundingClientRect(), r = cur.getBoundingClientRect(); if (r.top < o.top || r.bottom > o.bottom) ol.scrollTop += r.top - o.top - o.height / 3; }
    }, { rootMargin: '-130px 0px -55% 0px' });
    for (const id of links.keys()) { const h = document.getElementById(id); if (h) spy.observe(h); }
  }

  async function display() {
    const [k, sid, line] = decodeURIComponent(location.hash.slice(1)).split('/'), c = byKey.get(k), now = ++shownRoute;
    read.hidden = !c; home.hidden = !!c;
    if (!c) { current = null; document.title = root.dataset.title!; if (k === 'index' || !k) scrollTo(0, 0); return; }
    const s = c.sections.find((x) => x.id === sid) ?? c.sections[0], at = chapters.indexOf(c), pos = c.sections.indexOf(s);
    // The same section, another row: only move there.
    if (current?.c === c && current.s === s && reader.dataset.ready === '1') { focusRow(line); return; }
    current = { c, s }; reader.dataset.ready = ''; reader.dataset.alt = '';
    document.title = `${title(c)} · ${label(s)} · ${root.dataset.title}`;
    const head = $('[data-wie-head]'); head.replaceChildren(link(T.back, '#index', 'back'), el('h1', '', title(c)));
    if (!ja && c.originalTitle) { const o = el('p', 'orig', c.originalTitle); o.lang = 'ja'; head.append(o); }
    if (c.author) head.append(el('p', 'by', `${T.by}　${c.author}`));
    const note = ja ? c.noteJa : c.note; if (note) head.append(el('p', 'note', note));
    const tabs = $('[data-wie-tabs]'); tabs.replaceChildren();
    for (const v of c.sections) { const a = link(label(v), route(c, v)); a.append(el('span', 'cnt', String(v.n))); if (v === s) a.setAttribute('aria-current', 'true'); tabs.append(a); }
    aside.hidden = true; read.classList.add('no-parts');
    reader.replaceChildren(el('p', 'wie-status', T.loading));
    let data: Body; try { data = await get<Body>(`${c.key}-${s.id}.${mine}.json`); } catch { if (now === shownRoute) reader.replaceChildren(el('p', 'wie-status', T.failed)); return; }
    if (now !== shownRoute) return;
    const frag = document.createDocumentFragment();
    const meta = el('div', 'meta'); meta.append(el('span', '', T.rows(s.n)), link(T.source, SRC + s.path));
    if (chapters[at - 1]) meta.append(link(T.prev, route(chapters[at - 1]))); if (chapters[at + 1]) meta.append(link(T.next, route(chapters[at + 1]))); frag.append(meta);
    const castAt = new Map(data.cast);
    const strip = (list: [number, number][]) => {
      const w = el('div'); w.append(el('p', 'cast-h', T.cast)); const ul = el('ul', 'cast');
      for (const [a, rid] of list) { const f = index.faces[a]; if (!f) continue; const li = el('li'), lk = link('', route(c, s, 'L' + rid)), im = el('img'); im.src = `${BASE}img/face/${a}.webp`; im.alt = ''; im.loading = 'lazy'; im.width = 52; im.height = 52; lk.append(im, el('span', '', (ja ? f[1] : f[0]).split(/[·・]/)[0])); lk.title = ja ? f[1] : f[0]; li.append(lk); ul.append(li); }
      w.append(ul); return w;
    };
    for (const [i, text, kind] of data.rows) {
      const div = el('div', 'row ' + kind); div.id = 'L' + i;
      const p = el('p', 'pri', text); if (ja) p.lang = 'ja'; div.append(p);
      const cl = castAt.get(i); if (cl && kind !== 'major') frag.append(strip(cl)); frag.append(div); if (cl && kind === 'major') frag.append(strip(cl));
    }
    const tail = el('nav', 'tail');
    if (pos > 0) tail.append(link('← ' + label(c.sections[pos - 1]), route(c, c.sections[pos - 1]))); else if (chapters[at - 1]) tail.append(link('← ' + title(chapters[at - 1]), route(chapters[at - 1]))); else tail.append(el('span'));
    if (c.sections[pos + 1]) tail.append(link(label(c.sections[pos + 1]) + ' →', route(c, c.sections[pos + 1]))); else if (chapters[at + 1]) tail.append(link(title(chapters[at + 1]) + ' →', route(chapters[at + 1]))); else tail.append(link(T.toc, '#index'));
    frag.append(tail); reader.replaceChildren(frag); reader.dataset.ready = '1';
    partsNav(c, s);
    if (both) fillOther();
    focusRow(line, true);
  }
  function focusRow(line: string | undefined, fresh = false) {
    reader.querySelector('.hl')?.classList.remove('hl');
    const sel = line && /^L\d+$/.test(line) ? document.getElementById(line) : null;
    if (sel) { sel.classList.add('hl'); requestAnimationFrame(() => sel.scrollIntoView({ block: sel.classList.contains('major') ? 'start' : 'center' })); } else if (fresh) scrollTo(0, 0);
  }
  addEventListener('hashchange', display); display();
}
