import catalog from '../../public/media/scramble-gather/catalog.json';
import facts from '../data/scramble-gather/cards.json';
import zh from '../data/scramble-gather/zh.json';
import ja from '../data/scramble-gather/ja.json';

import tw from '../data/scramble-gather/tw.json';
import en from '../data/scramble-gather/en.json';
import ko from '../data/scramble-gather/ko.json';

export const faceLabels = { zh:'简体中文', tw:'繁體中文', ja:'日本語', en:'English', ko:'한국어' } as const;
export type FaceLanguage = keyof typeof faceLabels;
export const faceLanguages = Object.keys(faceLabels) as FaceLanguage[];
// The whole set as flat pictures, made by scripts/export_card_images.mjs.
export const setZip = (lang: FaceLanguage) =>
  `https://github.com/dyzz/srw64-recomp/releases/download/scramble-gather-cards-1/scramble-gather-${lang}.zip`;
export const saveLabels = {
  zh: { save:'保存图片', failed:'保存失败', set:'下载全套卡图（整张 JPG，每种语言一个 zip，各约 75 MB）' },
  ja: { save:'画像を保存', failed:'保存できませんでした', set:'全カード画像をダウンロード（1枚ずつのJPG、言語別zip、各約75 MB）' },
  en: { save:'Save image', failed:'Could not save', set:'Download every card as a whole image (JPG, one zip per language, about 75 MB each)' },
  ko: { save:'이미지 저장', failed:'저장하지 못했습니다', set:'전체 카드 이미지 다운로드(카드별 JPG, 언어별 zip, 각 약 75 MB)' },
};
export type Category = 'U' | 'LU' | 'P' | 'I' | 'S';
interface Copy {
  name: string; rule: string; tag?: string; weapons?: string[]; spirits?: string[];
  quote?: string; lore?: string;
}
export const dictionaries: Record<FaceLanguage, Record<string, Copy>> = { zh, tw, ja, en, ko };
export const captions = {
  zh: { U:'机体', LU:'机体', P:'驾驶员', I:'道具', S:'精神指令', cost:'配置费用', upkeep:'维持费用', move:'移动力', range:'射程', attack:'攻击力', hp:'HP', weapons:'武器名', spirits:'精神指令', tag:'特性' },
  tw: { U:'機體', LU:'機體', P:'駕駛員', I:'道具', S:'精神指令', cost:'配置費用', upkeep:'維持費用', move:'移動力', range:'射程', attack:'攻擊力', hp:'HP', weapons:'武器名', spirits:'精神指令', tag:'特性' },
  en: { U:'Unit', LU:'Unit', P:'Pilot', I:'Item', S:'Spirit Command', cost:'Deploy', upkeep:'Upkeep', move:'Move', range:'Range', attack:'ATK', hp:'HP', weapons:'Weapons', spirits:'Spirits', tag:'Trait' },
  ko: { U:'기체', LU:'기체', P:'파일럿', I:'아이템', S:'정신 커맨드', cost:'배치 비용', upkeep:'유지 비용', move:'이동력', range:'사거리', attack:'공격력', hp:'HP', weapons:'무기', spirits:'정신 커맨드', tag:'특성' },
  ja: { U:'ユニット', LU:'ユニット', P:'パイロット', I:'アイテム', S:'精神コマンド', cost:'配置コスト', upkeep:'維持コスト', move:'移動力', range:'射程', attack:'攻撃力', hp:'HP', weapons:'武器名', spirits:'精神コマンド', tag:'特性' },
};
const dir = '/media/scramble-gather/';
const heroSources: Record<string,string> = {
  'U-691':'https://www.northerncross-cs.com/product/64710',
  'U-693':'https://kunio929292kunio.blog.jp/archives/1079105212.html',
  'U-695':'https://kunio929292kunio.blog.jp/archives/1079105221.html',
  'U-697':'https://kunio929292kunio.blog.jp/archives/1079105227.html',
};
const scans = new Map(catalog.map(c => [c.number, { scan: dir+'catalog/'+c.image.split('/').pop(), source:('source' in c && c.source) || c.image }]));
for (const [id,source] of Object.entries(heroSources)) scans.set(id,{scan:dir+id+'.jpg',source});
export const cards = Object.entries(facts).map(([number, data]) => ({
  ...data, ...scans.get(number)!, artWord:'artWord' in data ? data.artWord : undefined, upgrade:'upgrade' in data ? data.upgrade : undefined, number, category:number.split('-')[0] as Category,
  art:dir+'art/'+number+'.webp',
}));
export type Card = typeof cards[number];
const byId = new Map(cards.map(c => [c.number,c]));
export const featured = ['U-691','U-692','U-693','U-694','U-695','U-696','U-697','U-698','P-152','P-153','P-154','P-155','U-739','U-740','U-741','I-43'].map(id=>byId.get(id)!);
export const groups = [...new Set(catalog.map(c=>c.set))].map(set=>{
  const entries = catalog.filter(c=>c.set===set).map(c=>byId.get(c.number)!);
  if (set==='鋼鉄の拳編') {
    for (const card of featured) if (!entries.includes(card)) entries.push(card);
    entries.sort((a,b)=>a.number.localeCompare(b.number,'en',{numeric:true}));
  }
  return {set,cards:entries};
});
