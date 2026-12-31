// Saves the card on show as one picture. A card is layers (frame, art, text): a copy of it, its
// styles and its full-size pictures go into one SVG, which the browser draws on a canvas.
const WIDTH = 1050, HEIGHT = 1500;
const SVG = 'http://www.w3.org/2000/svg';

async function dataUrl(src: string): Promise<string> {
  const response = await fetch(src);
  if (!response.ok) throw new Error(`${src}: ${response.status}`);
  const blob = await response.blob();
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(reader.result as string);
    reader.onerror = () => reject(reader.error);
    reader.readAsDataURL(blob);
  });
}

function pageStyles(): string {
  // Web fonts cannot load inside the SVG; the card's text uses the system's.
  return [...document.styleSheets].flatMap(sheet => [...sheet.cssRules])
    .filter(rule => !(rule instanceof CSSFontFaceRule)).map(rule => rule.cssText).join('\n');
}

export async function cardImage(face: HTMLElement): Promise<Blob> {
  const copy = face.cloneNode(true) as HTMLElement;
  copy.querySelectorAll('source, [data-copy][hidden]').forEach(unused => unused.remove());
  copy.style.cssText = `width:${WIDTH}px;height:${HEIGHT}px;margin:0`;
  const pictures = await Promise.all([...copy.querySelectorAll('img')].map(async img => {
    img.loading = 'eager';
    img.src = await dataUrl(img.getAttribute('src')!);
    return img.src;
  }));
  const style = document.createElement('style');
  style.textContent = pageStyles();
  const svg = document.createElementNS(SVG, 'svg');
  svg.setAttribute('width', String(WIDTH));
  svg.setAttribute('height', String(HEIGHT));
  const holder = document.createElementNS(SVG, 'foreignObject');
  holder.setAttribute('width', '100%');
  holder.setAttribute('height', '100%');
  holder.append(style, copy);
  svg.append(holder);

  const image = new Image();
  image.src = 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(new XMLSerializer().serializeToString(svg));
  await Promise.all([image, ...pictures.map(src => Object.assign(new Image(), { src }))].map(img => img.decode()));
  const canvas = document.createElement('canvas');
  canvas.width = WIDTH;
  canvas.height = HEIGHT;
  const context = canvas.getContext('2d')!;
  // Safari calls the SVG ready before the pictures inside it are: the first drawing starts them.
  context.drawImage(image, 0, 0);
  await new Promise(resolve => setTimeout(resolve, 200));
  context.drawImage(image, 0, 0);
  return new Promise((resolve, reject) =>
    canvas.toBlob(blob => blob ? resolve(blob) : reject(new Error('no picture')), 'image/jpeg', .92));
}

/** `card`: the card to save at the time of the click, and its number. */
export function saveButton(button: HTMLButtonElement, card: () => { face: HTMLElement; number: string }) {
  button.addEventListener('click', async () => {
    const { face, number } = card();
    const name = `${number}-${face.dataset.language}.jpg`;
    const label = button.textContent;
    button.disabled = true;
    try {
      const url = URL.createObjectURL(await cardImage(face));
      Object.assign(document.createElement('a'), { href: url, download: name }).click();
      setTimeout(() => URL.revokeObjectURL(url), 60_000);
    } catch (error) {
      console.error(error);
      button.textContent = button.dataset.failed!;
      setTimeout(() => { button.textContent = label; }, 4000);
    } finally {
      button.disabled = false;
    }
  });
}
