// The smaller AVIF copies of a picture under public/ (scripts/export_pictures.py), as a srcset.
// No copies (an export not run, a picture replaced since): null, and the page shows the original.
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, readdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

const PUBLIC = join(process.cwd(), 'public'), PIC = join(PUBLIC, 'gen/pic');
let copies = new Map<string, number[]>(), stamp = -1;
function index() {
  const now = existsSync(PIC) ? statSync(PIC).mtimeMs : 0;
  if (now === stamp) return copies;       // the dev server sees a later export
  stamp = now; copies = new Map(); sets.clear();
  for (const f of now ? readdirSync(PIC) : []) {
    const m = f.match(/^(.+)\.(\d+)\.avif$/);
    if (m) copies.set(m[1], [...(copies.get(m[1]) ?? []), Number(m[2])].sort((a, b) => a - b));
  }
  return copies;
}
const sets = new Map<string, string | null>();
export function srcset(src: string): string | null {
  const path = src.split('?')[0], all = index();
  let set = sets.get(path);
  if (set === undefined) {
    const file = join(PUBLIC, path);
    const stem = existsSync(file) ? `${path.slice(1).replaceAll('/', '-')}.${createHash('sha256').update(readFileSync(file)).digest('hex').slice(0, 8)}` : '';
    set = all.get(stem)?.map((w) => `/gen/pic/${stem}.${w}.avif ${w}w`).join(', ') ?? null;
    sets.set(path, set);
  }
  return set;
}
/** `auto` is the size the picture has on the page, where a browser knows it (lazy pictures only). */
export const sizesOf = (sizes: string, lazy: boolean) => (lazy ? `auto, ${sizes}` : sizes);

/** The <img>s of rendered Markdown, each with its copies. Without a width of its own a picture's
 * `auto` size changes as it loads, and the browser would fetch two copies. */
export const withPictures = (html: string, sizes: string) => html.replace(/<img\b[^>]*?\bsrc="(\/[^"]+)"[^>]*>/g, (img, src) => {
  const set = srcset(src);
  return set ? `<picture><source type="image/avif" srcset="${set}" sizes="${sizesOf(sizes, /\bloading="lazy"/.test(img) && /\bwidth="/.test(img))}">${img}</picture>` : img;
});
