// Every Scramble Gather card as one flat picture, 1050 × 1500, in one zip per language.
// The site draws a card from layers (frame, art, text); this photographs the finished card
// with Chrome. The zips go to a GitHub release, not to the site.
//
//   npm --prefix web run dev -- --port 59151      (in another terminal)
//   node web/scripts/export_card_images.mjs OUT [--base URL] [--only U-691,P-152]
//
// CHROME names another Chrome or Chromium than the one installed on a Mac.
import { spawn } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { zipSync } from 'fflate';

const args = process.argv.slice(2);
const option = (name, fallback) => {
  const at = args.indexOf(name);
  return at < 0 ? fallback : args.splice(at, 2)[1];
};
const base = option('--base', 'http://127.0.0.1:59151');
const only = option('--only', '');
const out = args[0];
if (!out) throw new Error('usage: export_card_images.mjs OUT [--base URL] [--only NUMBERS]');
const chromePath = process.env.CHROME ?? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const languages = ['zh', 'tw', 'ja', 'en', 'ko'];
const facts = JSON.parse(readFileSync(new URL('../src/data/scramble-gather/cards.json', import.meta.url)));
const numbers = only ? only.split(',') : Object.keys(facts);

const profile = mkdtempSync(join(tmpdir(), 'card-images-'));
const chrome = spawn(chromePath, ['--headless=new', '--remote-debugging-port=0', '--no-first-run',
  '--hide-scrollbars', '--user-data-dir=' + profile, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
const endpoint = await new Promise((resolve, reject) => {
  let text = '';
  chrome.stderr.on('data', chunk => {
    text += chunk;
    const found = text.match(/ws:\/\/\S+/);
    if (found) resolve(found[0]);
  });
  chrome.on('error', reject);
  chrome.on('exit', () => reject(new Error('Chrome did not start: ' + text)));
});
const socket = new WebSocket(endpoint);
await new Promise((resolve, reject) => { socket.onopen = resolve; socket.onerror = reject; });
const waiting = new Map();
let serial = 0;
socket.onmessage = ({ data }) => {
  const message = JSON.parse(data);
  const call = waiting.get(message.id);
  if (!call) return;
  waiting.delete(message.id);
  message.error ? call.reject(new Error(message.error.message)) : call.resolve(message.result);
};
const send = (method, params = {}, sessionId) => new Promise((resolve, reject) => {
  waiting.set(++serial, { resolve, reject });
  socket.send(JSON.stringify({ id: serial, method, params, sessionId }));
});

// The card alone on the page, from its full-size pictures, with every language's layer there.
const prepare = `(async () => {
  while (document.readyState !== 'complete') await new Promise(r => setTimeout(r, 30));
  const face = document.querySelector('[data-composed-card]');
  if (!face) throw new Error('no card on ' + location.href);
  face.querySelectorAll('source').forEach(source => source.remove());
  document.body.replaceChildren(face);
  document.documentElement.style.background = document.body.style.background = '#10111b';
  face.style.cssText = 'position:fixed;left:0;top:0;width:525px;height:750px;margin:0';
  await Promise.all([...face.querySelectorAll('img')].map(img => img.decode()));
  await document.fonts.ready;
  return location.href;
})()`;
const choose = language => `(async () => {
  const face = document.querySelector('[data-composed-card]');
  for (const layer of face.querySelectorAll('[data-copy]')) layer.hidden = layer.dataset.copy !== ${JSON.stringify(language)};
  await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
})()`;

const files = Object.fromEntries(languages.map(language => [language, {}]));
const queue = [...numbers];
async function worker() {
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const page = (method, params) => send(method, params, sessionId);
  const run = async expression => {
    const { result, exceptionDetails } = await page('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  };
  await page('Emulation.setDeviceMetricsOverride', { width: 525, height: 750, deviceScaleFactor: 2, mobile: false });
  await page('Emulation.setFocusEmulationEnabled', { enabled: true });
  for (let number; (number = queue.shift());) {
    const url = `${base}/ja/library/scramble-gather/${number}/`;
    await page('Page.navigate', { url });
    if (await run(prepare) !== url) throw new Error('left ' + url);
    for (const language of languages) {
      await run(choose(language));
      const { data } = await page('Page.captureScreenshot', { format: 'jpeg', quality: 92 });
      files[language][number + '.jpg'] = new Uint8Array(Buffer.from(data, 'base64'));
    }
  }
}
try {
  await Promise.all([worker(), worker(), worker()]);
} finally {
  const gone = new Promise(resolve => chrome.on('exit', resolve));
  chrome.kill();
  await gone;
  rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}
mkdirSync(out, { recursive: true });
for (const language of languages) {
  const folder = 'scramble-gather-' + language;
  const sorted = Object.keys(files[language]).sort((a, b) => a.localeCompare(b, 'en', { numeric: true }));
  // JPEGs do not get smaller in a zip: stored, not compressed.
  const zip = zipSync({ [folder]: Object.fromEntries(sorted.map(name => [name, files[language][name]])) },
    { level: 0, mtime: new Date('2026-01-01T00:00:00') });
  writeFileSync(join(out, folder + '.zip'), zip);
  console.log(`${folder}.zip  ${sorted.length} cards  ${(zip.length / 1e6).toFixed(1)} MB`);
}
