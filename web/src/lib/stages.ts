// The stage pages' data (web/scripts/export_stages.py) and what its triggers and conditions
// say in words.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import mods from '../data/data-mods.json';
import { tl, type Lang } from '../i18n';
import { loc, storyIndex, type L3 } from './data';

export type Side = 'ally' | 'enemy' | 'third' | 'friend';
type Spot = { x?: number; y?: number; near?: number };
export type Placed = Spot & { pilot: number; unit: number; level: number; side: Side; drop: number | null };
type Sortie = Spot & { ship: boolean; limit: number };
export type Trigger = {
  kind: 'start' | 'turn' | 'downed' | 'hp' | 'fought' | 'fighting' | 'cleared' | 'remaining' | 'reach' | 'persuaded';
  turn?: number | null; phase?: number; pilot?: number; by?: number; pilots?: number[]; percent?: number; side?: Side; count?: number;
  need?: number; leaves?: boolean; flagship?: boolean; area?: [number, number, number, number]; delay?: { turns: number; phase: number };
};
type Happened = { wave: number } | { trigger: Trigger; struck: boolean };
export type Literal = { on: string; of?: number[]; op: '=' | '!=' | '<' | '>='; value: number | string; events?: Happened[] };
/** Any of the clauses, each all of its literals; none at all: always. */
export type When = Literal[][];
export type Part = { when: When; units: Placed[]; sorties: Sortie[] };
export type Wave = { map: number; scene: boolean; triggers: (Trigger & { when: When; stops: Happened[] })[]; parts: Part[]; converts: { pilot: number; side: Side }[] };
export type Stage = {
  scene: number; objectives: { win: L3; lose: L3 }[]; waves: Wave[]; maps: Record<string, { columns: number; rows: number; hd: boolean }>;
  pilots: Record<string, L3>; units: Record<string, { name: L3; icon: number; facing: string }>; parts: Record<string, L3>;
  choices: Record<string, { ja: string[]; zh: string[]; en: string[]; ko?: string[] }>;
};

const folder = join(process.cwd(), '.data/stages');
const list = () => (existsSync(folder) ? readdirSync(folder).filter((f) => /^\d+\.json$/.test(f)).map((f) => parseInt(f)).sort((a, b) => a - b) : []);
let numbers: number[] | null = null;
/** The scenes that have a stage page. The dev server looks each time: an export may be running. */
export const stageScenes = () => (import.meta.env.DEV ? list() : (numbers ??= list()));
export const stage = (n: number): Stage => JSON.parse(readFileSync(join(folder, `${String(n).padStart(4, '0')}.json`), 'utf8'));

export const HEROES = ['ark', 'selain', 'brad', 'manami'] as const;
export type Hero = (typeof HEROES)[number];
export const HERO_PILOT: Record<Hero, number> = { ark: 25, selain: 26, brad: 27, manami: 28 };
/** The protagonists who can meet this condition. */
export const heroesOf = (when: When): Hero[] =>
  when.length === 0 ? [...HEROES] : HEROES.filter((h) => when.some((clause) => clause.every((l) => l.on !== 'hero' || (l.op === '=') === (l.value === h))));

const everyone = new Map((mods.pilots as { id: number; name: L3 }[]).map((p) => [p.id, p.name]));
const REACH_FLAGSHIP = 21;

export function speaker(s: Stage, lang: Lang, waveNames: string[]) {
  const k = tl(lang) as 'zh' | 'en' | 'ja' | 'ko';
  const say = (zh: string, en: string, ja: string, ko: string) => ({ zh, en, ja, ko })[k];
  const and = say('，', ' and ', '、', ', '), or = say('，或者', ', or ', '、または', ', 또는 '), any = say('或', ' or ', 'または', ' 또는 ');
  const pilot = (id: number) => (id === REACH_FLAGSHIP ? say('母舰', 'your battleship', '母艦', '모함') : loc(s.pilots[id] ?? everyone.get(id)!, lang));
  // Many machines are flown by a nameless "AI": in a sentence the machine says more.
  const who = (id: number): string => {
    const flown = everyone.get(id)?.ja === 'AI' ? [...new Set(s.waves.flatMap((w) => w.parts.flatMap((p) => p.units)).filter((u) => u.pilot === id).map((u) => loc(s.units[u.unit].name, lang)))] : [];
    return flown.length === 1 ? flown[0] : pilot(id);
  };
  const phase = (p?: number) => ({
    1: say('我方阶段', 'player phase', '味方フェイズ', '아군 페이즈'), 2: say('敌方阶段', 'enemy phase', '敵フェイズ', '적군 페이즈'),
    3: say('第三方阶段', 'third-force phase', '第三軍フェイズ', '제3군 페이즈') } as Record<number, string>)[p ?? 0];
  const force = (side?: Side) => (side === 'third' ? say('第三方', 'third-force', '第三軍', '제3군') : side === 'ally' ? say('我方', 'your', '味方', '아군') : say('敌方', 'enemy', '敵', '적'));

  /** What happens, as a phrase in the middle of a sentence. */
  function event(t: Trigger): string {
    const p = t.pilot !== undefined ? who(t.pilot) : '', by = t.by ? who(t.by) : '';
    const [a, b] = (t.pilots ?? []).map((x) => (x ? who(x) : say('任意机体', 'any unit', '任意の機体', '아무 기체')));
    switch (t.kind) {
      case 'start': return say('关卡开始时', 'the stage starts', 'ステージ開始時', '스테이지 시작 시');
      case 'turn': {
        const f = phase(t.phase);
        return f ? say(`第 ${t.turn} 回合${f}开始`, `the ${f} of turn ${t.turn} starts`, `${t.turn}ターン目の${f}開始`, `${t.turn}턴 ${f} 시작`)
          : say(`到第 ${t.turn} 回合`, `turn ${t.turn} comes`, `${t.turn}ターン目になる`, `${t.turn}턴이 됨`);
      }
      case 'downed': return say(`${p}被击破或撤退`, `${p} is shot down or retreats`, `${p}が撃墜または撤退`, `${p} 격추 또는 후퇴`);
      case 'hp': return say(`${p}的 HP 降到 ${t.percent}% 以下`, `${p} is at ${t.percent}% HP or less`, `${p}のHPが${t.percent}%以下`, `${p}의 HP가 ${t.percent}% 이하`);
      case 'fought': return say(`${a}与${b}交战之后`, `${a} and ${b} have fought`, `${a}と${b}の戦闘後`, `${a}와(과) ${b}의 전투 후`);
      case 'fighting': return say(`${a}与${b}交战`, `${a} and ${b} fight`, `${a}と${b}が戦闘`, `${a}와(과) ${b}가 전투`);
      case 'cleared': return t.turn ? say(`第 ${t.turn} 回合以内敌方全灭`, `all enemies are down by turn ${t.turn}`, `${t.turn}ターン以内に敵全滅`, `${t.turn}턴 이내에 적 전멸`)
        : say('敌方全灭', 'all enemies are down', '敵全滅', '적 전멸');
      case 'remaining': {
        const f = force(t.side), during = phase(t.phase) ? say(`（${phase(t.phase)}）`, ` (${phase(t.phase)})`, `（${phase(t.phase)}）`, ` (${phase(t.phase)})`) : '';
        return (t.count === 0 ? say(`${f}全灭`, `all ${t.side === 'third' ? 'third-force units' : 'enemies'} are down`, `${f}全滅`, `${f} 전멸`)
          : say(`${f}剩 ${t.count} 台以下`, `${t.count} or fewer ${t.side === 'third' ? 'third-force units' : 'enemies'} are left`, `${f}の残り${t.count}機以下`, `${f} ${t.count}기 이하`)) + during;
      }
      case 'reach': {
        const n = t.need ?? 0;
        const whom = t.flagship ? who(REACH_FLAGSHIP) : t.pilot !== undefined ? p
          : t.side === 'ally' ? (n > 1 ? say(`${n} 台我方机体`, `${n} of your units`, `味方${n}機`, `아군 ${n}기`) : say('我方机体', 'one of your units', '味方機', '아군 기체'))
          : n > 1 ? say(`${n} 台${force(t.side)}机体`, `${n} ${force(t.side)} units`, `${force(t.side)}${n}機`, `${force(t.side)} ${n}기`)
          : say(`${force(t.side)}机体`, `a unit of the ${force(t.side)} side`, `${force(t.side)}機`, `${force(t.side)} 기체`);
        return t.leaves ? say(`${whom}从标出的区域撤离`, `${whom} leaves through the marked area`, `${whom}が表示区域から離脱`, `${whom}이(가) 표시 구역에서 이탈`)
          : say(`${whom}进入标出的区域`, `${whom} enters the marked area`, `${whom}が表示区域に進入`, `${whom}이(가) 표시 구역에 진입`);
      }
      case 'persuaded': return say(`${by}说服${p}`, `${by} persuades ${p}`, `${by}が${p}を説得`, `${by}이(가) ${p}을(를) 설득`);
    }
  }
  /** A trigger as a line of its own. */
  function trigger(t: Trigger, line = event(t)): string {
    const d = t.delay;
    if (d) {
      const f = phase(d.phase), n = d.turns;
      if (n === 1 && f) return cap(say(`${line}后，下一回合${f}开始时`, `The ${f} of the turn after ${line}`, `${line}の次のターン、${f}開始時`, `${line} 다음 턴 ${f} 시작 시`));
      return cap(say(`${line}后第 ${n} 回合${f ? `的${f}开始时` : ''}`, `${f ? `The ${f} ` : ''}${n} turns after ${line}`, `${line}から${n}ターン後${f ? `の${f}開始時` : ''}`, `${line}부터 ${n}턴 후${f ? ` ${f} 시작 시` : ''}`));
    }
    if (t.kind === 'start') return say('关卡开始时', 'At the start of the stage', 'ステージ開始時', '스테이지 시작 시');
    if (t.kind === 'turn' && phase(t.phase)) return say(`第 ${t.turn} 回合${phase(t.phase)}开始时`, `Start of the ${phase(t.phase)}, turn ${t.turn}`, `${t.turn}ターン目の${phase(t.phase)}開始時`, `${t.turn}턴 ${phase(t.phase)} 시작 시`);
    return cap(line);
  }
  const cap = (x: string) => (k === 'en' && x ? x[0].toUpperCase() + x.slice(1) : x);

  const happened = (e: Happened) => ('wave' in e ? say(`${waveNames[e.wave]} 登场`, `${waveNames[e.wave]} has arrived`, `${waveNames[e.wave]}が登場`, `${waveNames[e.wave]} 등장`) : event(e.trigger));
  const stop = (e: Happened) => {
    if ('trigger' in e && e.struck && e.trigger.pilots) {
      const [a, b] = e.trigger.pilots.map(who);
      return say(`${b}对${a}出过手（包括反击）就不会发生`, `Does not happen once ${b} has attacked or countered ${a}`, `${b}が${a}に攻撃（反撃を含む）すると発生しない`, `${b}이(가) ${a}을(를) 공격(반격 포함)하면 발생하지 않음`);
    }
    return say(`${happened(e)}后就不会发生`, `Does not happen once ${happened(e)}`, `${happened(e)}の後は発生しない`, `${happened(e)} 후에는 발생하지 않음`);
  };

  // --- what earlier stages left behind (docs/gameplay/hidden-elements.md 5.1) ---
  const stagesOf = (scenes: number[], every: boolean) => {
    const no = [...new Set(scenes.map((n) => storyIndex().find((x) => x.scene === n)!.episode!.stage))].sort((a, b) => Number(a) - Number(b));
    return say(`第 ${no.join(every ? '、' : ' 或 ')} 话`, `stage ${no.join(every ? ' and ' : ' or ')}`, `第${no.join(every ? '・' : 'または')}話`, `제${no.join(every ? '·' : ' 또는 ')}화`);
  };
  type YesNo = [string, string];
  const persuaded = (id: number, scenes: number[], every = false): YesNo => {
    const p = who(id), w = stagesOf(scenes, every);
    return [say(`在${w}说服了${p}`, `you persuaded ${p} in ${w}`, `${w}で${p}を説得した`, `${w}에서 ${p}을(를) 설득함`),
      say(`没有在${w}说服${p}`, `you did not persuade ${p} in ${w}`, `${w}で${p}を説得していない`, `${w}에서 ${p}을(를) 설득하지 않음`)];
  };
  const twice = (id: number): YesNo => {
    const p = who(id);
    return [say(`之前两次说服过${p}`, `you have persuaded ${p} twice before`, `以前に${p}を2回説得した`, `이전에 ${p}을(를) 두 번 설득함`),
      say(`之前没有两次说服过${p}`, `you have not persuaded ${p} twice before`, `以前に${p}を2回説得していない`, `이전에 ${p}을(를) 두 번 설득하지 않음`)];
  };
  const joined = (id: number, scene: number): YesNo => {
    const p = who(id), w = stagesOf([scene], true);
    return [say(`${p}在${w}加入了我方`, `${p} joined you in ${w}`, `${w}で${p}が仲間になった`, `${w}에서 ${p}이(가) 합류함`),
      say(`${p}没有在${w}加入我方`, `${p} did not join you in ${w}`, `${w}で${p}が仲間になっていない`, `${w}에서 ${p}이(가) 합류하지 않음`)];
  };
  const beaten = (id: number, scenes: number[], by?: number): YesNo => {
    const p = who(id), w = stagesOf(scenes, false), b = by ? who(by) : '';
    return [say(`在${w}${b ? `由${b}` : ''}击破了${p}`, `${p} was shot down${b && ` by ${b}`} in ${w}`, `${w}で${b && `${b}が`}${p}を撃墜した`, `${w}에서 ${b && `${b}(으)로 `}${p}을(를) 격추함`),
      say(`没有在${w}${b ? `由${b}` : ''}击破${p}`, `${p} was not shot down${b && ` by ${b}`} in ${w}`, `${w}で${b && `${b}が`}${p}を撃墜していない`, `${w}에서 ${b && `${b}(으)로 `}${p}을(를) 격추하지 않음`)];
  };
  const route = (zh: string, en: string, ja: string, ko: string): YesNo => [say(`走${zh}路线`, `you took the ${en} route`, `${ja}ルート`, `${ko} 루트`), say(`没有走${zh}路线`, `you did not take the ${en} route`, `${ja}ルート以外`, `${ko} 루트가 아님`)];
  const went = (id: number): YesNo => {
    const p = who(id), w = stagesOf([26], true);
    return [say(`${w}选择了前往${p}那边`, `you went to ${p} in ${w}`, `${w}で${p}の方へ向かった`, `${w}에서 ${p} 쪽으로 감`), say(`${w}没有前往${p}那边`, `you did not go to ${p} in ${w}`, `${w}で${p}の方へ向かっていない`, `${w}에서 ${p} 쪽으로 가지 않음`)];
  };
  // S62: who was on the map as Drake fell to 30% HP decides S63's enemies.
  const watched = (yes: number[], no: number[]): string => {
    const w = stagesOf([62], true), drake = who(190);
    const here = yes.map(who).join(say('和', ' and ', 'と', ', ')), gone = no.map(who).join(say('和', ' and ', 'と', ', '));
    return say(`${w}中${drake}的 HP 降到 30% 时${[here && `${here}在场`, gone && `${gone}不在场`].filter(Boolean).join('、')}`,
      `when ${drake} fell to 30% HP in ${w}, ${[here && `${here} ${yes.length > 1 ? 'were' : 'was'} on the map`, gone && `${gone} ${no.length > 1 ? 'were' : 'was'} not on the map`].filter(Boolean).join(' and ')}`,
      `${w}で${drake}のHPが30%以下になった時に${[here && `${here}がいた`, gone && `${gone}がいなかった`].filter(Boolean).join('、')}`,
      `${w}에서 ${drake}의 HP가 30% 이하가 되었을 때 ${[here && `${here} 있음`, gone && `${gone} 없음`].filter(Boolean).join(', ')}`);
  };
  /** variable -> value -> [it is so, it is not]. */
  const STORY: Record<number, Record<number, YesNo>> = {
    0: { 0: persuaded(206, [12]) }, 1: { 0: persuaded(53, [16]) }, 2: { 1: persuaded(56, [18]), 2: persuaded(56, [18, 20], true) },
    3: { 1: persuaded(9, [128, 57]) }, 4: { 0: joined(185, 20) }, 6: { 1: twice(186) }, 7: { 0: went(180), 1: went(179) },
    10: { 1: route('OZ ', 'OZ', 'OZ', 'OZ') }, 11: { 0: route('独立军', 'Independence Army', '独立軍', '독립군'), 1: route('完全和平', 'Complete Pacifism', '完全平和', '완전평화') },
    13: { 1: twice(32), 2: twice(32) }, 19: { 0: beaten(10, [41, 56], 4) }, 29: { 1: persuaded(58, [88]) }, 32: { 1: persuaded(65, [88]) },
    37: { 0: joined(52, 49) }, 39: { 0: beaten(127, [25]) },
  };
  STORY[23] = { 3: [...persuaded(116, [45, 61, 76])].reverse() as YesNo, 0: persuaded(116, [45, 61, 76]) };
  const WATCHED: Record<number, string> = { 0: watched([192], [187]), 1: watched([187], [192]), 2: watched([187, 192], []), 3: watched([], [187, 192]) };

  function literal(l: Literal): string | null {
    const yes = l.op === '=', p = l.of?.[0] ?? 0, v = Number(l.value);
    switch (l.on) {
      case 'event': {
        const list = [...new Set(l.events!.map(happened))].join(any);
        return yes ? say(`${list}之后`, `after ${list}`, `${list}の後`, `${list} 후`) : say(`${list}之前`, `before ${list}`, `${list}より前`, `${list} 전`);
      }
      case 'tally': {
        const list = [...new Set(l.events!.map(happened))].join(say('、', '; ', '、', ', '));
        return v === 1 ? say(`以下任意一项发生后：${list}`, `one of these has happened (${list})`, `次のいずれかの後：${list}`, `다음 중 하나가 일어난 후: ${list}`)
          : say(`以下发生 ${v} 项后：${list}`, `${v} of these have happened (${list})`, `次のうち${v}つの後：${list}`, `다음 중 ${v}가지가 일어난 후: ${list}`);
      }
      case 'state': {
        const n = who(p);
        if (v === 1) return yes ? say(`${n}在场`, `${n} is on the map`, `${n}がマップ上にいる`, `${n}이(가) 맵에 있음`) : say(`${n}不在场`, `${n} is not on the map`, `${n}がマップ上にいない`, `${n}이(가) 맵에 없음`);
        if (v === 0) return yes ? say(`${n}已被击破`, `${n} has been shot down`, `${n}が撃墜されている`, `${n}이(가) 격추됨`) : say(`${n}没有被击破`, `${n} has not been shot down`, `${n}が撃墜されていない`, `${n}이(가) 격추되지 않음`);
        return yes ? say(`${n}没有登场或已离开`, `${n} has not appeared or has left`, `${n}が未登場または離脱済み`, `${n}이(가) 미등장 또는 이탈`) : say(`${n}在场或已被击破`, `${n} is on the map or has been shot down`, `${n}がマップ上にいるか撃墜済み`, `${n}이(가) 맵에 있거나 격추됨`);
      }
      case 'other': {
        const n = who(p), b = who(v);
        return yes ? say(`${n}的对手是${b}`, `${n} was fighting ${b}`, `${n}の相手が${b}`, `${n}의 상대가 ${b}`) : say(`${n}的对手不是${b}`, `${n} was not fighting ${b}`, `${n}の相手が${b}ではない`, `${n}의 상대가 ${b}가 아님`);
      }
      case 'count': {
        const f = force((['ally', 'enemy', 'third'] as Side[])[p]);
        if (v === 0) return yes ? say(`${f}全灭`, `no ${f} units are left`, `${f}全滅`, `${f} 전멸`) : say(`${f}还有机体`, `some ${f} units are left`, `${f}が残っている`, `${f}이 남아 있음`);
        return yes ? say(`${f}正好剩 ${v} 台`, `exactly ${v} ${f} units are left`, `${f}の残りがちょうど${v}機`, `${f}이 정확히 ${v}기`) : null;
      }
      case 'turn': return l.op === '<' ? say(`第 ${v} 回合以内`, `by turn ${v}`, `${v}ターン以内`, `${v}턴 이내`) : say(`第 ${v + 1} 回合以后`, `from turn ${v + 1}`, `${v + 1}ターン目以降`, `${v + 1}턴 이후`);
      case 'choice': {
        const text = s.choices[p] && loc(s.choices[p] as any, lang) as string[] | undefined;
        if (!text) return null;
        const o = text[v];
        return yes ? say(`剧情中选“${o}”`, `you choose “${o}”`, `選択で「${o}」を選ぶ`, `선택에서 ‘${o}’을(를) 고름`) : say(`剧情中没有选“${o}”`, `you do not choose “${o}”`, `選択で「${o}」を選ばない`, `선택에서 ‘${o}’을(를) 고르지 않음`);
      }
      case 'var': {
        if (p === 42 && yes) return WATCHED[v];
        const pair = STORY[p]?.[v];
        if (pair) return pair[yes ? 0 : 1];
        // 3 is where every story variable starts: the thing never happened.
        const only = STORY[p] && Object.values(STORY[p]);
        return v === 3 && only?.length === 1 ? only[0][yes ? 1 : 0] : null;
      }
    }
    return null;
  }
  const hero = (when: Literal[]): string | null => {
    const able = heroesOf([when]);
    if (able.length === 4) return null;
    if (able.join() === 'ark,selain') return say('真实系主角', 'Real-type heroes', 'リアル系主人公', '리얼계 주인공');
    if (able.join() === 'brad,manami') return say('超级系主角', 'Super-type heroes', 'スーパー系主人公', '슈퍼계 주인공');
    const names = able.map((h) => who(HERO_PILOT[h])).join(say('、', ' or ', '・', '·'));
    return say(`主角是${names}`, `hero: ${names}`, `主人公が${names}`, `주인공: ${names}`);
  };
  const unsaid: string[] = [];
  /** The condition in words, '' if there is none. */
  function condition(when: When): string {
    if (when.length > 2) return say('还要看当时的战况', 'Also depends on how the battle stands', 'その時の戦況にもよる', '당시 전황에 따라 달라짐');
    return cap(when.map((clause) => [hero(clause), ...clause.filter((l) => l.on !== 'hero').map((l) => {
      const words = literal(l);
      if (words === null) { unsaid.push(JSON.stringify(l)); return say('条件待确认', 'condition not confirmed yet', '条件未確認', '조건 미확인'); }
      return words;
    })].filter(Boolean).join(and)).join(or));
  }
  /** A trigger that waits for the script's count of enemies down (or units arrived): all of
   * these are. null when the count is not simply all of them. */
  function counted(t: Trigger & { when: When }): string | null {
    const tallies = t.when.length === 1 ? t.when[0].filter((l) => l.on === 'tally') : [];
    if (!tallies.length) return null;
    const all = new Set<number>();
    let arrive = false;
    for (const l of tallies) {
      const seen = l.events!.flatMap((e) => ('wave' in e ? s.waves[e.wave].triggers : [e.trigger])).filter((x) => x.pilot && (x.kind === 'downed' || x.kind === 'reach'));
      const ids = new Set(seen.map((x) => x.pilot!)), own = [t.pilot, ...(t.pilots ?? [])].some((x) => x !== undefined && ids.has(x));
      // Its own event has counted already by the time it asks.
      if (ids.size !== Number(l.value) + (own ? 1 : 0)) return null;
      ids.forEach((x) => all.add(x));
      arrive ||= seen.some((x) => x.kind === 'reach');
    }
    const times = new Map<string, number>();
    for (const x of [...all].sort((a, b) => a - b)) times.set(who(x), (times.get(who(x)) ?? 0) + 1);
    const list = [...times].map(([n, c]) => (c > 1 ? say(`${c} 名${n}`, `${c} × ${n}`, `${n}${c}機`, `${n} ${c}기`) : n)).join(say('、', ', ', '、', ', '));
    const line = arrive ? say(`${list}全部进入标出的区域或被击破`, `${list}: all have entered the marked area or been shot down`, `${list}がすべて表示区域に進入または撃墜`, `${list} 모두 표시 구역 진입 또는 격추`)
      : say(`${list}全部被击破或撤退`, `${list}: all have been shot down or have retreated`, `${list}がすべて撃墜または撤退`, `${list} 모두 격추 또는 후퇴`);
    return trigger(t, line);
  }
  return { say, pilot, trigger, condition, stop, counted, unsaid };
}
