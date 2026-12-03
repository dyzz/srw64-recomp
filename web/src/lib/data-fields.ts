// The number fields the MOD makers edit (pages/[lang]/mods/data.astro, units.astro): their labels,
// ranges and the texts around them, by page language. The values are export_data_tables.py's.
import { tl, type Lang } from '../i18n';

export function dataFields(lang: Lang) {
  const L = <T,>(v: { zh: T; en: T; ja: T; ko: T }) => v[tl(lang)];
  const terrain = L({ zh: ['空', '陆', '海', '宇'], en: ['Air', 'Land', 'Sea', 'Space'], ja: ['空', '陸', '海', '宇'], ko: ['공', '육', '해', '우'] });
  const text = {
    abilityMany: L({ zh: '原版状态页的特殊能力一栏只放得下约 3 个，再多会挤（本移植版的页面会缩小字号）。', en: 'The original status screen fits about 3 abilities; more get cramped (this port’s pages shrink the text).', ja: '原作のステータス画面の特殊能力欄は 3 個ほどしか入りません。それ以上は窮屈になります（この移植版の画面は文字を縮めます）。', ko: '원작 상태 화면의 특수 능력 칸에는 3개 정도만 들어갑니다. 그보다 많으면 비좁아집니다 (이 이식판의 화면은 글자를 줄여서 표시합니다).' }),
    abilityRules: L({ zh: '分身、马赫特技、真·马赫特技、神之影、盖塔幻影、瞬幻足、超级干扰器都走同一个 50% 闪避判定，带几个都不叠加；光束涂层、I 力场、行星防御器的护罩值相加（1000、2000、2000）；奥拉屏障单独判定。HP 回复 10% 和 20% 只能选一个。', en: 'Afterimage, Mach Special, Shin Mach Special, God Shadow, Getter Vision, Phantom Step and Hyper Jammer share one 50% dodge; having several does not stack. Beam Coat, I-Field and Planet Defensor add their barriers (1000, 2000, 2000); Aura Barrier is judged on its own. Choose one of HP Regen 10% and 20%.', ja: '分身・マッハスペシャル・真マッハスペシャル・ゴッドシャドー・ゲッタービジョン・瞬幻足・ハイパージャマーは同じ 50% の回避判定で、複数あっても重なりません。ビームコート・Iフィールド・プラネイトディフェンサーはバリア値が加算されます（1000・2000・2000）。オーラバリアは別に判定されます。HP回復 10% と 20% はどちらか一つです。', ko: '분신, 마하 스페셜, 진 마하 스페셜, 갓 섀도, 겟타 비전, 순환족, 하이퍼 재머는 모두 같은 50% 회피 판정이라 여러 개가 있어도 중첩되지 않습니다. 빔 코트, I필드, 플라네이트 디펜서는 배리어 값이 더해집니다 (1000, 2000, 2000). 오라 배리어는 따로 판정합니다. HP 회복 10%와 20% 중에서는 하나만 고르세요.' }),
    terrain: L({ zh: '地形适应', en: 'Terrain', ja: '地形適応', ko: '지형 적응' }),
    abilities: L({ zh: '特殊能力', en: 'Abilities', ja: '特殊能力', ko: '특수 능력' }),
    skills: L({ zh: '技能（习得等级，用逗号分隔；空着就是没有）', en: 'Skills (levels learned, comma-separated; empty for none)', ja: '技能（習得レベルをカンマ区切り。空なら無し）', ko: '특수 기능 (습득 레벨을 쉼표로 구분, 비워 두면 없음)' }),
    skillRow: L({ zh: 'NT、强化人、圣战士、超能力、底力只能有一个', en: 'One of Newtype, Enhanced, Holy Warrior, ESP and Potential at most', ja: 'NT・強化・聖戦士・超能力・底力はどれか一つまで', ko: '뉴타입, 강화인간, 성전사, 초능력, 저력 중 하나만 가질 수 있습니다' }),
    spirits: L({ zh: '精神（最多 6 个，习得等级从小到大）', en: 'Spirits (up to 6, levels ascending)', ja: '精神（最大 6 個、習得レベルは小さい順）', ko: '정신기 (최대 6개, 습득 레벨은 낮은 순서)' }),
    size: L({ zh: '尺寸', en: 'Size', ja: 'サイズ', ko: '사이즈' }),
    moveTypes: L({ zh: '移动类型（至少一种，需要 0.5.4 或更新的版本）', en: 'Moves on (one at least; needs 0.5.4 or later)', ja: '移動タイプ（1 つ以上。0.5.4 以降が必要）', ko: '이동 유형(하나 이상, 0.5.4 이상 버전이 필요)' }),
    moveNames: L({ zh: ['陆', '空', '海', '宇', '地中'], en: ['Land', 'Air', 'Sea', 'Space', 'Underground'], ja: ['陸', '空', '海', '宇', '地中'], ko: ['육', '공', '해', '우', '지중'] }),
    moveHint: L({ zh: '加了「空」，记得把上面地形适应的「空」也改掉：原版不会飞的机体大多是 -。', en: 'Adding Air? Change the Air terrain rank above too: units that can’t fly mostly have -.', ja: '「空」を加えたら、上の地形適応の「空」も変えてください。飛べないユニットはほとんど - です。', ko: '「공」을 추가했다면 위 지형 적응의 「공」도 바꾸세요. 날지 못하는 기체는 대부분 -입니다.' }),
    equipment: L({ zh: '装备', en: 'Equipment', ja: '装備', ko: '장비' }),
    shield: L({ zh: '盾', en: 'Shield', ja: '盾', ko: '실드' }),
    sword: L({ zh: '剑', en: 'Sword', ja: '剣', ko: '검' }),
    weaponKind: L({ zh: '属性（这一组需要 0.5.3 或更新的版本）', en: 'Properties (this group needs 0.5.3 or later)', ja: '属性（この項目は 0.5.3 以降が必要）', ko: '속성 (이 항목은 0.5.3 이상 버전이 필요)' }),
    postMove: L({ zh: '移动后可用（名字后的 P）', en: 'Usable after moving (the P after the name)', ja: '移動後に使用可（名前の後ろの P）', ko: '이동 후 사용 가능 (이름 뒤의 P)' }),
    beam: L({ zh: '光束（名字后的 B，吃护罩）', en: 'Beam (the B after the name; barriers apply)', ja: 'ビーム（名前の後ろの B。バリアが効く）', ko: '빔 (이름 뒤의 B, 배리어가 적용됨)' }),
    parryable: L({ zh: '可被切落', en: 'Can be parried', ja: '切り払われる', ko: '베어내기 가능' }),
    locked: L({ zh: '剧情解禁前隐藏', en: 'Hidden until a story unlock', ja: 'イベントで解禁されるまで非表示', ko: '스토리에서 해금될 때까지 숨김' }),
    attack: L({ zh: '格斗 / 射击', en: 'Melee / ranged', ja: '格闘／射撃', ko: '격투 / 사격' }),
    terrainAt: L({ zh: '武器地形适应按哪一格判定', en: 'Weapon terrain rank judged on', ja: '武器の地形適応を判定するマス', ko: '무기 지형 적응을 판정하는 칸' }),
    requires: L({ zh: '必要技能', en: 'Requirement', ja: '必要技能', ko: '필요 조건' }),
    stats1: L({ zh: '能力值是 1 级的值，之后每级照原版成长。', en: 'Stats are level-1 values; each level adds the original growth.', ja: '能力値はレベル 1 の値で、以後は原作どおり成長します。', ko: '능력치는 레벨 1의 값이며, 이후 레벨마다 원작대로 성장합니다.' }),
    power100: L({ zh: '威力要是 100 的倍数', en: 'Power must be a multiple of 100', ja: '攻撃力は 100 の倍数です', ko: '공격력은 100의 배수여야 합니다' }),
    rangeOrder: L({ zh: '最小射程不能大于最大射程', en: 'Minimum range cannot exceed maximum range', ja: '最小射程は最大射程以下です', ko: '최소 사거리는 최대 사거리보다 클 수 없습니다' }),
    outOfRange: L({ zh: '{field} 要在 {low}–{high} 之间', en: '{field} must be {low}–{high}', ja: '{field} は {low}〜{high} です', ko: '{field}은(는) {low}~{high} 사이여야 합니다' }),
    skillBad: L({ zh: '{skill}：等级要是 1–99、从小到大、最多 9 个', en: '{skill}: levels 1–99, ascending, at most 9', ja: '{skill}：レベルは 1〜99、小さい順、最大 9 個', ko: '{skill}: 레벨은 1~99, 낮은 순서, 최대 9개' }),
    skillOne: L({ zh: 'NT、强化人、圣战士、超能力、底力只能留一个', en: 'Keep only one of Newtype, Enhanced, Holy Warrior, ESP and Potential', ja: 'NT・強化・聖戦士・超能力・底力は一つだけにしてください', ko: '뉴타입, 강화인간, 성전사, 초능력, 저력 중 하나만 남기세요' }),
    spiritBad: L({ zh: '精神的习得等级要是 1–99、从小到大', en: 'Spirit levels must be 1–99, ascending', ja: '精神の習得レベルは 1〜99、小さい順です', ko: '정신기 습득 레벨은 1~99, 낮은 순서여야 합니다' }),
    fixFirst: L({ zh: '先改正这些：', en: 'Fix these first: ', ja: '先に直してください：', ko: '먼저 이것들을 고치세요: ' }),
    level: L({ zh: '等级', en: 'Level', ja: 'レベル', ko: '레벨' }),
    terrainNames: terrain,
  };
  const fields = {
    units: [
      { key: 'hp', label: 'HP', low: 1, high: 65535 }, { key: 'en', label: 'EN', low: 0, high: 65535 },
      { key: 'move', label: L({ zh: '移动力', en: 'Move', ja: '移動力', ko: '이동력' }), low: 1, high: 30 },
      { key: 'mobility', label: L({ zh: '运动性', en: 'Mobility', ja: '運動性', ko: '운동성' }), low: 0, high: 65535 },
      { key: 'armor', label: L({ zh: '装甲', en: 'Armor', ja: '装甲', ko: '장갑' }), low: 0, high: 65535 },
      { key: 'limit', label: L({ zh: '限界', en: 'Limit', ja: '限界', ko: '한계' }), low: 0, high: 65535 },
      { key: 'repair_cost', label: L({ zh: '修理费', en: 'Repair cost', ja: '修理費', ko: '수리 비용' }), low: 0, high: 65535 },
      { key: 'upgrade_cap', label: L({ zh: '改造上限', en: 'Upgrade limit', ja: '改造上限', ko: '개조 상한' }), low: 0, high: 15 },
      { key: 'parts_slots', label: L({ zh: '部件槽', en: 'Part slots', ja: 'パーツスロット', ko: '강화파츠 슬롯' }), low: 0, high: 4 },
      { key: 'funds', label: L({ zh: '击坠资金', en: 'Funds when shot down', ja: '撃墜時の資金', ko: '격추 시 자금' }), low: 0, high: 65535 },
      { key: 'exp', label: L({ zh: '击坠经验', en: 'Exp when shot down', ja: '撃墜時の経験値', ko: '격추 시 경험치' }), low: 0, high: 255 },
    ],
    pilots: [
      { key: 'melee', label: L({ zh: '格斗', en: 'Melee', ja: '格闘', ko: '격투' }), low: 0, high: 255 },
      { key: 'ranged', label: L({ zh: '射击', en: 'Ranged', ja: '射撃', ko: '사격' }), low: 0, high: 255 },
      { key: 'evade', label: L({ zh: '回避', en: 'Evade', ja: '回避', ko: '회피' }), low: 0, high: 255 },
      { key: 'hit', label: L({ zh: '命中', en: 'Hit', ja: '命中', ko: '명중' }), low: 0, high: 255 },
      { key: 'reaction', label: L({ zh: '反应', en: 'Reaction', ja: '反応', ko: '반응' }), low: 0, high: 255 },
      { key: 'skill', label: L({ zh: '技量', en: 'Skill', ja: '技量', ko: '기량' }), low: 0, high: 255 },
      { key: 'sp', label: 'SP', low: 0, high: 255 },
      { key: 'double_move', label: L({ zh: '再动等级', en: 'Double move level', ja: '再動レベル', ko: '2회 행동 레벨' }), low: 0, high: 99 },
    ],
    weapons: [
      { key: 'power', label: L({ zh: '威力', en: 'Power', ja: '攻撃力', ko: '공격력' }), low: 0, high: 25500, step: 100 },
      { key: 'range_min', label: L({ zh: '最小射程', en: 'Min range', ja: '最小射程', ko: '최소 사거리' }), low: 0, high: 30 },
      { key: 'range_max', label: L({ zh: '最大射程', en: 'Max range', ja: '最大射程', ko: '최대 사거리' }), low: 1, high: 30 },
      { key: 'hit', label: L({ zh: '命中修正', en: 'Hit', ja: '命中補正', ko: '명중 보정' }), low: -128, high: 127 },
      { key: 'critical', label: L({ zh: '暴击修正', en: 'Critical', ja: 'クリティカル補正', ko: '크리티컬 보정' }), low: -128, high: 127 },
      { key: 'ammo', label: L({ zh: '弹数（-1 不用弹数）', en: 'Ammo (-1 none)', ja: '弾数（-1 で無し）', ko: '탄수 (-1은 탄수 없음)' }), low: -1, high: 99 },
      { key: 'en', label: L({ zh: '消耗 EN', en: 'EN cost', ja: '消費 EN', ko: '소비 EN' }), low: 0, high: 255 },
      { key: 'morale', label: L({ zh: '需要气力', en: 'Morale', ja: '必要気力', ko: '필요 기력' }), low: 0, high: 255 },
      { key: 'upgrade_type', label: L({ zh: '改造类型（0 不可改造，1–4 增量曲线；需要 0.5.3）', en: 'Upgrade type (0 none, 1–4 the growth rows; needs 0.5.3)', ja: '改造タイプ（0 不可、1–4 の上昇表。0.5.3 以降）', ko: '개조 유형 (0은 개조 불가, 1–4는 상승표; 0.5.3 필요)' }), low: 0, high: 4 },
    ],
  };
  const abilities = [
    ['beam_coat', { zh: '光束涂层', en: 'Beam Coat', ja: 'ビームコート', ko: '빔 코트' }], ['i_field', { zh: 'I 力场', en: 'I-Field', ja: 'Iフィールド', ko: 'I필드' }],
    ['planet_defensor', { zh: '行星防御器', en: 'Planet Defensor', ja: 'プラネイトディフェンサー', ko: '플라네이트 디펜서' }], ['aura_barrier', { zh: '奥拉屏障', en: 'Aura Barrier', ja: 'オーラバリア', ko: '오라 배리어' }],
    ['afterimage', { zh: '分身', en: 'Afterimage', ja: '分身', ko: '분신' }], ['mach_special', { zh: '马赫特技', en: 'Mach Special', ja: 'マッハスペシャル', ko: '마하 스페셜' }],
    ['true_mach_special', { zh: '真·马赫特技', en: 'Shin Mach Special', ja: '真マッハスペシャル', ko: '진 마하 스페셜' }], ['god_shadow', { zh: '神之影', en: 'God Shadow', ja: 'ゴッドシャドー', ko: '갓 섀도' }],
    ['getter_vision', { zh: '盖塔幻影', en: 'Getter Vision', ja: 'ゲッタービジョン', ko: '겟타 비전' }], ['shungensoku', { zh: '瞬幻足', en: 'Phantom Step', ja: '瞬幻足', ko: '순환족' }],
    ['hyper_jammer', { zh: '超级干扰器', en: 'Hyper Jammer', ja: 'ハイパージャマー', ko: '하이퍼 재머' }], ['hp_regen_10', { zh: 'HP 回复 10%', en: 'HP Regen 10%', ja: 'HP回復 10%', ko: 'HP 회복 10%' }],
    ['hp_regen_20', { zh: 'HP 回复 20%', en: 'HP Regen 20%', ja: 'HP回復 20%', ko: 'HP 회복 20%' }],
  ].map(([key, name]) => ({ key, label: L(name as any) }));
  const skills = [
    ['newtype', { zh: 'NT', en: 'Newtype', ja: 'NT', ko: '뉴타입' }], ['enhanced', { zh: '强化人', en: 'Enhanced', ja: '強化', ko: '강화인간' }],
    ['holy_warrior', { zh: '圣战士', en: 'Holy Warrior', ja: '聖戦士', ko: '성전사' }], ['esp', { zh: '超能力', en: 'ESP', ja: '超能力', ko: '초능력' }],
    ['potential', { zh: '底力', en: 'Potential', ja: '底力', ko: '저력' }], ['parry', { zh: '切落', en: 'Parry', ja: '切り払い', ko: '베어내기' }],
    ['shield_defense', { zh: '盾防', en: 'Shield Defense', ja: 'S防御', ko: '실드 방어' }],
  ].map(([key, name]) => ({ key, label: L(name as any), row: ['parry', 'shield_defense'].includes(key as string) ? 1 : 0 }));
  const spiritNames: Record<string, { zh: string; en: string; ja: string; ko: string }> = {
    self_destruct: { zh: '自爆', en: 'Self-Destruct', ja: '自爆', ko: '자폭' }, scout: { zh: '侦察', en: 'Scan', ja: '偵察', ko: '정찰' }, accel: { zh: '加速', en: 'Accel', ja: '加速', ko: '가속' },
    mercy: { zh: '手下留情', en: 'Mercy', ja: 'てかげん', ko: '힘조절' }, focus: { zh: '集中', en: 'Focus', ja: '集中', ko: '집중' }, alert: { zh: '必闪', en: 'Flash', ja: 'ひらめき', ko: '번뜩임' },
    guts: { zh: '毅力', en: 'Vigor', ja: '根性', ko: '근성' }, strike: { zh: '必中', en: 'Bullseye', ja: '必中', ko: '필중' }, trust: { zh: '信赖', en: 'Trust', ja: '信頼', ko: '신뢰' },
    wall: { zh: '铁壁', en: 'Wall', ja: '鉄壁', ko: '철벽' }, cover: { zh: '替身', en: 'Cover', ja: 'みがわり', ko: '대신 맞기' }, valor: { zh: '热血', en: 'Valor', ja: '熱血', ko: '열혈' },
    spirit: { zh: '气合', en: 'Spirit', ja: '気合', ko: '기합' }, great_guts: { zh: '大毅力', en: 'Guts', ja: 'ド根性', ko: '초근성' }, luck: { zh: '幸运', en: 'Fortune', ja: '幸運', ko: '행운' },
    drain: { zh: '脱力', en: 'Daunt', ja: '脱力', ko: '탈력' }, effort: { zh: '努力', en: 'Gain', ja: '努力', ko: '노력' }, soul: { zh: '魂', en: 'Soul', ja: '魂', ko: '혼' },
    stealth: { zh: '隐身', en: 'Stealth', ja: '隠れ身', ko: '은신' }, awaken: { zh: '觉醒', en: 'Zeal', ja: '覚醒', ko: '각성' }, refuel: { zh: '补给', en: 'Resupply', ja: '補給', ko: '보급' },
    provoke: { zh: '挑衅', en: 'Taunt', ja: '挑発', ko: '도발' }, encourage: { zh: '激励', en: 'Rouse', ja: '激励', ko: '격려' }, disrupt: { zh: '扰乱', en: 'Disrupt', ja: 'かく乱', ko: '교란' },
    friendship: { zh: '友情', en: 'Faith', ja: '友情', ko: '우정' }, love: { zh: '爱', en: 'Love', ja: '愛', ko: '사랑' }, reactivate: { zh: '再动', en: 'Enable', ja: '再動', ko: '재동' },
    miracle: { zh: '奇迹', en: 'Miracle', ja: '奇跡', ko: '기적' }, prayer: { zh: '祈祷', en: 'Prayer', ja: '祈り', ko: '기도' }, revive: { zh: '复活', en: 'Revive', ja: '復活', ko: '부활' },
  };
  const spirits = Object.entries(spiritNames).map(([key, name]) => ({ key, label: L(name) }));
  const weaponChoices = {
    attack: [['melee', { zh: '格斗', en: 'Melee', ja: '格闘', ko: '격투' }], ['ranged', { zh: '射击', en: 'Ranged', ja: '射撃', ko: '사격' }]],
    terrain_at: [['attacker', { zh: '自己所在格', en: 'The attacker’s square', ja: '自分のマス', ko: '자신이 있는 칸' }], ['target', { zh: '目标所在格', en: 'The target’s square', ja: '相手のマス', ko: '목표가 있는 칸' }]],
    requires: [
      [null, { zh: '无', en: 'None', ja: 'なし', ko: '없음' }], ['ally', { zh: '只有我方能用', en: 'Our side only', ja: '味方のみ', ko: '아군만 사용 가능' }],
      ['hyper_mode', { zh: '明镜止水', en: 'Hyper Mode', ja: '明鏡止水', ko: '명경지수' }], ['super_mode', { zh: '超级模式', en: 'Super Mode', ja: 'スーパーモード', ko: '슈퍼 모드' }],
      ['level_10', 'LV10'], ['level_15', 'LV15'], ['level_20', 'LV20'], ['level_25', 'LV25'], ['level_30', 'LV30'], ['level_35', 'LV35'], ['level_45', 'LV45'],
      ['newtype', { zh: 'NT／强化人 L1', en: 'Newtype / Enhanced L1', ja: 'NT／強化 L1', ko: '뉴타입 / 강화인간 L1' }], ['newtype_4', { zh: 'NT／强化人 L4', en: 'Newtype / Enhanced L4', ja: 'NT／強化 L4', ko: '뉴타입 / 강화인간 L4' }],
      ['holy_warrior', { zh: '圣战士 L1', en: 'Holy Warrior L1', ja: '聖戦士 L1', ko: '성전사 L1' }], ['holy_warrior_3', { zh: '圣战士 L3', en: 'Holy Warrior L3', ja: '聖戦士 L3', ko: '성전사 L3' }],
      ['v_max', 'V-MAX'], ['v_max_red', { zh: 'V-MAX 红色力量', en: 'V-MAX red power', ja: 'V-MAX レッドパワー', ko: 'V-MAX 레드 파워' }],
    ],
  } as Record<string, [string | null, string | { zh: string; en: string; ja: string; ko: string }][]>;
  const choices = Object.fromEntries(Object.entries(weaponChoices).map(([k, list]) => [k, list.map(([value, name]) => ({ value, label: typeof name === 'string' ? name : L(name) }))]));
  const labels = { fields, abilities, skills, spirits, sizes: ['SS', 'S', 'M', 'L', 'LL'], choices };
  return { text, labels };
}
