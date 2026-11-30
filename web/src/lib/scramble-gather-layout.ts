import { captions, dictionaries, type Card, type FaceLanguage } from './scramble-gather';

export interface Region { name: string; x: number; y: number; w: number; h: number; size: number; text: string; }
const circles = ['⓪','①','②','③','④','⑤'];
function cost(value: string) { return circles[Number(value)] ?? value; }

// Positions use the original 350 × 500 card grid. Each language fills the same regions.
export function regions(card: Card, lang: FaceLanguage): Region[] {
  const copy=dictionaries[lang][card.number], t=captions[lang];
  const sep=lang==='en'||lang==='ko'?': ':'：';
  const joiner=lang==='en'||lang==='ko'?', ':'、';
  const terrainLabels: Record<string,string[]> = {'地':['Land','육'],'海':['Sea','해'],'空':['Air','공'],'宇':['Space','우'],'底':['Sub','지하']};
  const editionLabels: Record<string,string[]> = {'初版':['1st','초판'],'第2版':['2nd','2판'],'第3版':['3rd','3판'],'RV2版':['RV2','RV2'],'特典':['Promo','특전']};
  const translated=(labels:Record<string,string[]>,v:string)=>lang==='en'||lang==='ko'?labels[v]?.[lang==='ko'?1:0]??v:v;
  const {category:k, stats:s} = card;
  const fields: Region[]=[];
  function add(name:string,x:number,y:number,w:number,h:number,size:number,text?:string) {
    if(text) fields.push({name,x,y,w,h,size,text});
  }
  const unit=k==='U', upgrade=k==='LU', pilot=k==='P', spirit=k==='S';
  const serialX=upgrade?88:46, serialY=upgrade?289:318;
  add('credit',upgrade?82:16,upgrade?454:466,upgrade?246:188,16,7.1,card.credit);
  add('maker',210,474,125,10,7,'BANDAI　MADE IN JAPAN');
  add('header',21,18,305-card.terrain.length*31,32,25,card.header||copy.name);
  card.terrain.forEach((terrain,i)=>add('terrain',330-(card.terrain.length-i)*32,20,30,29,18,translated(terrainLabels,terrain)));
  add('series',74,283,127,24,16,upgrade?'':card.series.replace('SRW1 · SRW2 · SRW3 · SRW4-S','SRW1.2.3.4-S'));
  add('serial',serialX,serialY,27,13,9,card.number);
  add('name',serialX+29,serialY,upgrade?211:229,14,11,t[k]+sep+copy.name);
  add('edition',unit||upgrade?(upgrade?89:46):279,433,30,11,8,translated(editionLabels,card.edition));
  if(card.artWord) {
    const heart=card.number==='I-36';
    add('art-word',heart?50:33,heart?109:75,heart?251:282,heart?100:71,heart?58:55,card.artWord);
    if(!heart)add('pedestal-word',147,218,59,19,12,card.artWord);
  }
  if(spirit) add('spirit-name',24,105,303,126,102,copy.name);
  if(pilot) add('quote',185,177,131,66,12,copy.quote);
  if(unit||upgrade) {
    const x=upgrade?88:46;
    add('rule',x,upgrade?307:336,upgrade?241:162,upgrade?59:47,11,[copy.rule,copy.tag].filter(Boolean).join(' '));
    add('notes',x,upgrade?375:388,upgrade?146:162,upgrade?55:45,10.6,copy.weapons?.length?t.weapons+sep+copy.weapons.join(joiner):copy.lore);
    if(unit) {
      [t.cost,t.upkeep,t.move,t.range].forEach((label,i)=>{
        add('stat-label',214,336+i*15.5,i<2?66:41,15,12,label+sep);
        add('stat-value',i<2?280:255,336+i*15.5,26,15,12,i<2?cost(s[i]):s[i]);
      });
    } else {
      [lang==='en'?t.cost:t.cost.slice(0,2),lang==='en'?t.upkeep:t.upkeep.slice(0,2),lang==='en'?t.move:t.move.slice(0,2),t.range].forEach((label,i)=>
        add('stat-label',239+Math.floor(i/2)*49,375+(i%2)*15,48,15,10.5,label+sep+(i<2?cost(s[i]):s[i])));
      // The upgrade strip is printed a quarter-turn clockwise along the left edge.
      add('side-stats',72,290,85,45,10.8,t.upkeep+sep+cost(String(card.upgrade!.upkeep))+'\n'+t.move+sep+card.upgrade!.move+'\n'+t.range+sep+card.upgrade!.range);
      add('side-attack',72,379,42,43,12,t.attack+'\n'+card.upgrade!.attack);
      add('side-hp',72,424,42,43,12,'HP\n'+card.upgrade!.hp);
    }
    const x0=upgrade?238:214;
    [t.attack,t.hp].forEach((label,i)=>{
      const bx=x0+i*(upgrade?48:46);
      add('box-label',bx,404,42,14,11.5,label);
      add('box-value',bx,417,42,30,27,s[i+4]);
    });
  } else {
    add('stat-label',47,337,67,15,12,t.cost+sep);
    add('stat-value',114,337,150,15,12,cost(s[0]));
    if(pilot) {
      add('stat-label',47,353,67,15,12,t.upkeep+sep);
      add('stat-value',114,353,40,15,12,cost(s[1]));
      add('rule',47,371,256,42,11.6,copy.rule);
      add('spirits',47,418,231,27,11,t.spirits+sep+copy.spirits?.join(joiner));
    } else {
      if(!spirit) add('trait',47,351,257,15,11.5,t.tag+sep+copy.tag);
      add('rule',47,spirit?355:370,258,spirit?43:35,11.7,copy.rule);
      add('category-mark',50,spirit?396:403,247,44,spirit?35:30,spirit?'SPIRIT':'ITEM & WEAPON');
    }
  }
  return fields;
}

// Budget for full-width glyphs and Latin/numeric runs. Both thumbnails and the detail view
// use this same size, in card-relative units, so enlarging a card preserves line breaks.
export function fit(region: Region) {
  const single = !['rule','notes','spirits','quote','side-stats','side-attack','side-hp'].includes(region.name);
  const paragraphs=region.text.split('\n');
  const latinWidth = region.name === 'header' ? .79 : .67;
  const widths=paragraphs.map(line=>[...line].reduce((sum,ch)=>sum+(/[ -~]/.test(ch)?latinWidth:1),0));
  let size=region.size;
  if(single) return Math.min(size,region.w/Math.max(...widths,.1));
  if(region.name==='spirits') size-=1;
  while(size>4 && widths.reduce((n,width)=>n+Math.max(1,Math.ceil(width*size/(region.w-size*.8))),0)*size*1.1>region.h) size-=.25;
  return size;
}
