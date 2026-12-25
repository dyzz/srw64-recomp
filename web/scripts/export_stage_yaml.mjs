// Write the stage pages' data as YAML into the repository, one file per stage, with an index.
//
//   cd web && node scripts/export_stage_yaml.mjs
//
// Reads web/.data/stages (export_stages.py) and web/.data/story (export_story.py); the words come
// from src/lib/stages.ts, as on the site. Writes docs/data/stages; its README.md holds the format
// notes, and only the table below its marker is replaced.
import { mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'vite';

process.chdir(new URL('..', import.meta.url).pathname);
const OUT = '../docs/data/stages', MARK = '<!-- index: written by web/scripts/export_stage_yaml.mjs -->';
const vite = await createServer({ configFile: false, appType: 'custom', logLevel: 'error', server: { middlewareMode: true, hmr: false, ws: false }, optimizeDeps: { noDiscovery: true } });
const { stage, stageScenes, speaker, heroesOf, HEROES } = await vite.ssrLoadModule('/src/lib/stages.ts');
const { scene: story } = await vite.ssrLoadModule('/src/lib/data.ts');

// JSON scalars are YAML scalars. Maps and lists of plain values take one line, the rest a line per entry.
const plain = (v) => v === null || typeof v !== 'object';
const flat = (v) => plain(v) ? JSON.stringify(v) : Array.isArray(v) ? `[${v.map(flat).join(', ')}]` : `{${Object.entries(v).map(([k, x]) => `${k}: ${flat(x)}`).join(', ')}}`;
const short = (v) => plain(v) || (Array.isArray(v) ? v.every(plain) : Object.values(v).every((x) => plain(x) || (Array.isArray(x) && x.every(plain))) && !('text' in v));
function yaml(v, pad = '') {
  if (Array.isArray(v)) return v.map((x) => `${pad}- ${short(x) ? flat(x) : yaml(x, `${pad}  `).trimStart()}`).join('\n');
  return Object.entries(v).map(([k, x]) => `${pad}${k}:${short(x) ? ` ${flat(x)}` : `\n${yaml(x, `${pad}  `)}`}`).join('\n');
}
/** Without the entries that say nothing. */
const some = (o) => Object.fromEntries(Object.entries(o).filter(([, v]) => v !== undefined && v !== null && v !== '' && v !== false && !(Array.isArray(v) && !v.length)));
const PHASE = { 1: 'player', 2: 'enemy', 3: 'third' };

function build(n) {
  const s = stage(n), { title, episode } = story(n);
  let count = 0;
  const names = s.waves.map((w) => (w.scene ? 'Story scene' : w.triggers.some((t) => t.kind === 'start') ? 'Starting units' : `Reinforcements ${++count}`));
  const say = speaker(s, 'en', names);
  const route = episode?.routes.join();
  const able = route === 'real' ? HEROES.slice(0, 2) : route === 'super' ? HEROES.slice(2) : [...HEROES];
  const only = (list) => (list.length < able.length ? list : undefined);
  const fits = (when, among = able) => heroesOf(when).filter((h) => among.includes(h));
  const spot = (u) => ({ pos: u.x === undefined ? undefined : [u.x, u.y], next_to: u.near === undefined ? undefined : say.pilot(u.near), next_to_id: u.near });
  const trigger = (t) => some({
    text: say.trigger(t), kind: t.kind, turn: t.turn, phase: PHASE[t.phase],
    pilot: t.pilot && say.pilot(t.pilot), pilot_id: t.pilot, by: t.by && say.pilot(t.by), by_id: t.by,
    pilots: t.pilots?.map((p) => (p ? say.pilot(p) : 'any')), pilot_ids: t.pilots,
    hp_percent: t.percent, side: t.side, units_left: t.kind === 'remaining' ? t.count : undefined, units_needed: t.need, flagship: t.flagship, leaves_map: t.leaves,
    area: t.area && { pos: t.area.slice(0, 2), size: t.area.slice(2) }, delay: t.delay && some({ turns: t.delay.turns, phase: PHASE[t.delay.phase] }),
    heroes: only(fits(t.when)), condition: say.condition(t.when), unless: t.stops.map(say.stop),
  });
  const waves = s.waves.flatMap((w, i) => {
    const triggers = w.triggers.filter((t) => fits(t.when).length);
    const heroes = able.filter((h) => triggers.some((t) => fits(t.when).includes(h)));
    const groups = w.parts.filter((p) => fits(p.when, heroes).length).map((p) => some({
      heroes: only(fits(p.when, heroes)), condition: say.condition(p.when),
      your_units: p.sorties.map((x) => some({ ...spot(x), battleship: x.ship, limit: x.limit })),
      units: p.units.map((u) => some({ ...spot(u), side: u.side, pilot: say.pilot(u.pilot), pilot_id: u.pilot, unit: s.units[u.unit].name.en, unit_id: u.unit, level: u.level, drop: u.drop === null ? null : s.parts[u.drop].en, drop_id: u.drop })),
    }));
    return groups.length ? [some({ name: names[i], map: w.map, triggers: triggers.map(trigger), groups, side_changes: w.converts.map((c) => ({ pilot: say.pilot(c.pilot), pilot_id: c.pilot, side: c.side })) })] : [];
  });
  if (say.unsaid.length) throw new Error(`stage ${n}: no words for ${say.unsaid.join(' ')}`);
  return some({
    scene: n, stage: episode?.stage, title: { en: title.en, ja: title.ja, zh: title.zh }, section: episode?.section.en,
    page: `https://srw64.dreamquest.club/en/library/stage/${n}/`,
    objectives: s.objectives.map((o) => ({ win: o.win.en, lose: o.lose.en })),
    maps: Object.entries(s.maps).filter(([m]) => waves.some((w) => String(w.map) === m)).map(([m, x]) => ({ id: Number(m), columns: x.columns, rows: x.rows })),
    waves,
  });
}

const all = stageScenes().map(build), file = (d) => `${String(d.scene).padStart(3, '0')}.yaml`;
if (!all.length) throw new Error('no stages in web/.data/stages: run export_stages.py first');
mkdirSync(OUT, { recursive: true });
for (const f of readdirSync(OUT)) if (/^\d{3}\.yaml$/.test(f)) rmSync(`${OUT}/${f}`);
for (const d of all) writeFileSync(`${OUT}/${file(d)}`, `${yaml(d)}\n`);
const readme = readFileSync(`${OUT}/README.md`, 'utf8');
if (!readme.includes(MARK)) throw new Error('README.md has lost its index marker');
writeFileSync(`${OUT}/README.md`, `${readme.split(MARK)[0]}${MARK}\n\n| File | Stage | Title | Section |\n| --- | --- | --- | --- |\n${all.map((d) => `| [${file(d)}](${file(d)}) | ${d.stage ?? ''} | ${d.title.en} | ${d.section ?? ''} |`).join('\n')}\n`);
if (process.argv[2]) writeFileSync(process.argv[2], JSON.stringify(all));
console.log(`${all.length} stages`);
await vite.close();
