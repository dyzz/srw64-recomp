// The War in the Earth reader (library/wie): a table of contents, full-text search and a
// reading view over the chapter files under /gen/wie/. The page exists in Simplified
// Chinese and in Japanese; each shows its own text first and the other on request.
// Routes are plain hashes kept from the first, local edition: #<chapter>/<section>/L<row>.

type Row = [number, string, string, string]; // row id, Chinese, Japanese, kind ('' | major | divider)
interface Section { id: string; label: string; labelJa: string; path: string; n: number; parts: [number, string, string][] }
interface Chapter { key: string; title: string; titleJa: string; short: string; code: string; originalTitle?: string; author?: string; note?: string; noteJa?: string; sections: Section[] }
interface Index { chapters: Chapter[]; faces: Record<string, [string, string]>; units: { id: string; zh: string; ja: string }[]; notes: string[]; glossary: { title: string; items: [string, string][] }[] }
type Body = Record<string, { rows: Row[]; cast: [number, [number, number][]][] }>;

const BASE = '/gen/wie/';
const SRC = 'https://wie.s10.xrea.com/';

export async function initWie() {
  const root = document.querySelector<HTMLElement>('[data-wie]');
  if (!root) return;
  const ja = root.dataset.lang === 'ja';
  const T = ja
    ? { search: '全文検索', hint: '人名・機体・台詞（日本語または中国語）', found: (n: number) => `${n} 件`, more: 'さらに表示', toc: '目次', main: 'ミッション連載', side: 'プレイヤー短編', units: '『64』オリジナル機体', other: '中国語訳を表示', rows: (n: number) => `${n} 段`, secs: (n: number) => `${n} 節`, source: '原サイト ↗', parts: (n: number) => `この節の見出し（${n}）`, cast: 'この場面の登場人物', prev: '← 前の章', next: '次の章 →', by: '投稿者', loading: '読み込み中…', failed: '本文を読み込めませんでした。', back: '← 目次へ', jump: [[1488, 'ログレスが見た九機'], [1517, '夜叉王の名乗り'], [1547, '舞踏王と二人の弟子']] as [number, string][] }
    : { search: '全文搜索', hint: '人名、机体、台词，中文或日文', found: (n: number) => `找到 ${n} 段`, more: '再显示一批', toc: '目录', main: '作战连载', side: '玩家短篇', units: '《64》的原创机体', other: '日文对照', rows: (n: number) => `${n} 段`, secs: (n: number) => `${n} 节`, source: '原站日文 ↗', parts: (n: number) => `本节分段（${n}）`, cast: '本段登场', prev: '← 上一章', next: '下一章 →', by: '原站投稿者', loading: '载入中…', failed: '正文没有载入成功。', back: '← 回到目录', jump: [[1488, '洛格雷斯看见九机'], [1517, '夜叉王报上名号'], [1547, '舞踏王与两名弟子']] as [number, string][] };

  const el = <K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, txt?: string) => { const x = document.createElement(tag); if (cls) x.className = cls; if (txt != null) x.textContent = txt; return x; };
  const link = (text: string, href: string, cls?: string) => { const a = el('a', cls, text); a.href = href; return a; };
  const $ = (sel: string) => root.querySelector<HTMLElement>(sel)!;
  const home = $('[data-wie-home]'), read = $('[data-wie-read]'), catalog = $('[data-wie-catalog]');

  let index: Index;
  try { index = await (await fetch(BASE + 'index.json')).json(); } catch { $('[data-wie-status]').textContent = T.failed; return; }
  $('[data-wie-status]').hidden = true;
  const chapters = index.chapters, byKey = new Map(chapters.map((c) => [c.key, c]));
  const bodies = new Map<string, Promise<Body>>();
  const body = (key: string) => { let p = bodies.get(key); if (!p) bodies.set(key, (p = fetch(`${BASE}${key}.json`).then((r) => r.json()))); return p; };
  const title = (c: Chapter) => (ja ? c.titleJa : c.title);
  const label = (s: Section) => (ja ? s.labelJa : s.label);
  const text = (r: Row) => (ja ? r[2] : r[1]);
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
    a.append(el('span', 'n latin', isSub(c) || c.key === '10b' ? c.code.replace(/ /g, '') : c.key === '00' ? (ja ? '序' : '序') : c.key), t, el('span', 'm', `${T.secs(c.sections.length)} · ${T.rows(total(c))}`));
    li.append(a); main.append(li);
  }
  const unitList = $('[data-wie-units]');
  for (const u of index.units) {
    const li = el('li'), a = link('', '#index'), fr = el('span', 'frame'), im = el('img'), name = ja ? u.ja : u.zh;
    im.src = `${BASE}img/pose-${u.id}.png`; im.alt = name; im.loading = 'lazy'; im.width = 512; im.height = 512; fr.append(im);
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

  // Search: every chapter file, fetched on the first query.
  const q = $('[data-wie-q]') as HTMLInputElement, panel = $('[data-wie-results]'), hits = $('[data-wie-hits]'), more = $('[data-wie-more]'), count = $('[data-wie-count]');
  q.placeholder = T.hint; more.textContent = T.more;
  const norm = (s: string) => s.normalize('NFKC').toLowerCase();
  let matches: [Chapter, Section, Row, boolean][] = [], shown = 0, needle = '', run = 0;
  const excerpt = (s: string) => {
    const p = el('p'), i = norm(s).indexOf(needle);
    if (i < 0) { p.textContent = s.slice(0, 150); return p; }
    const a = Math.max(0, i - 40); p.append((a ? '…' : '') + s.slice(a, i), el('mark', '', s.slice(i, i + needle.length)), s.slice(i + needle.length, i + needle.length + 110)); return p;
  };
  const showHits = () => {
    const part = matches.slice(shown, shown + 40);
    for (const [c, s, row, alt] of part) { const li = el('li'); li.append(link(`${title(c)} › ${label(s)}`, route(c, s, 'L' + row[0])), excerpt(alt ? (ja ? row[1] : row[2]) : text(row))); hits.append(li); }
    shown += part.length; more.hidden = shown >= matches.length;
  };
  async function search() {
    needle = norm(q.value.trim()); const mine = ++run;
    panel.hidden = !needle; catalog.hidden = !!needle; hits.replaceChildren(); matches = []; shown = 0;
    if (!needle) return;
    count.textContent = T.loading;
    const all = await Promise.all(chapters.map((c) => body(c.key)));
    if (mine !== run) return;
    chapters.forEach((c, i) => { for (const s of c.sections) for (const row of all[i][s.id].rows) { if (row[3] === 'divider') continue; if (norm(text(row)).includes(needle)) matches.push([c, s, row, false]); else if (norm(ja ? row[1] : row[2]).includes(needle)) matches.push([c, s, row, true]); } });
    count.textContent = T.found(matches.length); showHits();
  }
  let timer = 0; q.addEventListener('input', () => { clearTimeout(timer); timer = window.setTimeout(search, 160); }); more.addEventListener('click', showHits);

  // Reading view.
  let both = false; try { both = localStorage.getItem('wie-bilingual') === '1'; } catch {}
  const toggle = $('[data-wie-both]') as HTMLButtonElement; toggle.textContent = T.other;
  const reader = $('[data-wie-reader]');
  const setBoth = (v: boolean) => { both = v; reader.classList.toggle('both', v); toggle.setAttribute('aria-pressed', String(v)); try { localStorage.setItem('wie-bilingual', v ? '1' : '0'); } catch {} };
  toggle.addEventListener('click', () => setBoth(!both)); setBoth(both);
  let shownRoute = 0;
  async function display() {
    const [k, sid, line] = decodeURIComponent(location.hash.slice(1)).split('/'), c = byKey.get(k), mine = ++shownRoute;
    read.hidden = !c; home.hidden = !!c;
    if (!c) { document.title = root.dataset.title!; if (k === 'index' || !k) scrollTo(0, 0); return; }
    const s = c.sections.find((x) => x.id === sid) ?? c.sections[0], at = chapters.indexOf(c), pos = c.sections.indexOf(s);
    document.title = `${title(c)} · ${label(s)} · ${root.dataset.title}`;
    const head = $('[data-wie-head]'); head.replaceChildren(link(T.back, '#index', 'back'), el('h1', '', title(c)));
    if (!ja && c.originalTitle) { const o = el('p', 'orig', c.originalTitle); o.lang = 'ja'; head.append(o); }
    if (c.author) head.append(el('p', 'by', `${T.by}　${c.author}`));
    const note = ja ? c.noteJa : c.note; if (note) head.append(el('p', 'note', note));
    const tabs = $('[data-wie-tabs]'); tabs.replaceChildren();
    for (const v of c.sections) { const a = link(label(v), route(c, v)); a.append(el('span', 'cnt', String(v.n))); if (v === s) a.setAttribute('aria-current', 'true'); tabs.append(a); }
    reader.replaceChildren(el('p', 'wie-status', T.loading));
    let data: Body; try { data = await body(c.key); } catch { reader.replaceChildren(el('p', 'wie-status', T.failed)); return; }
    if (mine !== shownRoute) return;
    const sec = data[s.id], frag = document.createDocumentFragment();
    const meta = el('div', 'meta'); meta.append(el('span', '', T.rows(s.n)), link(T.source, SRC + s.path));
    if (chapters[at - 1]) meta.append(link(T.prev, route(chapters[at - 1]))); if (chapters[at + 1]) meta.append(link(T.next, route(chapters[at + 1]))); frag.append(meta);
    if (c.key === '09' && s.id === 'story') { const f = el('nav', 'jump'); for (const [n, t] of T.jump) f.append(link(t, route(c, s, 'L' + n))); frag.append(f); }
    if (s.parts.length > 1) { const det = el('details', 'parts'); det.append(el('summary', '', T.parts(s.parts.length))); const ol = el('ol'); for (const [id, z, j] of s.parts) { const li = el('li'); li.append(link(ja ? j : z, route(c, s, 'L' + id))); ol.append(li); } det.append(ol); frag.append(det); }
    const castAt = new Map(sec.cast);
    const strip = (list: [number, number][]) => {
      const w = el('div'); w.append(el('p', 'cast-h', T.cast)); const ul = el('ul', 'cast');
      for (const [a, rid] of list) { const f = index.faces[a]; if (!f) continue; const li = el('li'), lk = link('', route(c, s, 'L' + rid)), im = el('img'); im.src = `${BASE}img/face/${a}.png`; im.alt = ''; im.loading = 'lazy'; im.width = 52; im.height = 52; lk.append(im, el('span', '', (ja ? f[1] : f[0]).split(/[·・]/)[0])); lk.title = ja ? f[1] : f[0]; li.append(lk); ul.append(li); }
      w.append(ul); return w;
    };
    for (const row of sec.rows) {
      const [i, , , kind] = row, div = el('div', 'row ' + kind); div.id = 'L' + i;
      const p = el('p', 'pri', kind === 'divider' ? row[1] : text(row)); if (ja) p.lang = 'ja'; div.append(p);
      if (kind !== 'divider') { const o = el('p', 'alt', ja ? row[1] : row[2]); o.lang = ja ? 'zh-Hans' : 'ja'; div.append(o); }
      const cl = castAt.get(i); if (cl && kind !== 'major') frag.append(strip(cl)); frag.append(div); if (cl && kind === 'major') frag.append(strip(cl));
    }
    const tail = el('nav', 'tail');
    if (pos > 0) tail.append(link('← ' + label(c.sections[pos - 1]), route(c, c.sections[pos - 1]))); else if (chapters[at - 1]) tail.append(link('← ' + title(chapters[at - 1]), route(chapters[at - 1]))); else tail.append(el('span'));
    if (c.sections[pos + 1]) tail.append(link(label(c.sections[pos + 1]) + ' →', route(c, c.sections[pos + 1]))); else if (chapters[at + 1]) tail.append(link(title(chapters[at + 1]) + ' →', route(chapters[at + 1]))); else tail.append(link(T.toc, '#index'));
    frag.append(tail); reader.replaceChildren(frag);
    const sel = line && /^L\d+$/.test(line) ? document.getElementById(line) : null;
    if (sel) { sel.classList.add('hl'); requestAnimationFrame(() => sel.scrollIntoView({ block: 'center' })); } else scrollTo(0, 0);
  }
  addEventListener('hashchange', display); display();
}
