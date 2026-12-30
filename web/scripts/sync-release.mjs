// Writes src/data/release.json (the site's download data and /latest.json)
// from a build_release.py output directory:
//
//   node scripts/sync-release.mjs ../build/release/0.3.5-cdb4020 [--quark <share url>] [--baidu <share url>]
//
// Download links point at the GitHub release for the tag; the Quark share link
// is added by hand once the files are uploaded there. The date is the tag's
// commit date. `hd` is the HD pack the build names: a new one with its own release
// (hd-<version>), or the one already listed here when the pack has not changed;
// build_release.py compares the next pack's content_sha256 with it. `hd_packs` keeps, after it,
// the earlier packs that programs too old for it are still offered (src/lib/hd-packs.ts).
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { publishPack } from '../src/lib/hd-packs.ts';

const [dir, ...rest] = process.argv.slice(2);
if (!dir) throw new Error('usage: sync-release.mjs <build/release/VERSION-COMMIT> [--quark URL] [--baidu URL]');
// Netdisk mirrors, each a share link with its passcode (?pwd=).
const option = (name) => (rest.indexOf(name) >= 0 ? rest[rest.indexOf(name) + 1] : null);
const quark = option('--quark');
const baidu = option('--baidu');

const build = JSON.parse(readFileSync(join(dir, 'release.json'), 'utf8'));
const repo = 'dyzz/srw64-recomp';
const date = execFileSync('git', ['log', '-1', '--format=%cs', build.commit], { encoding: 'utf8' }).trim();

const platformOf = (name) =>
  /macos/.test(name) ? 'macos' : /linux/.test(name) ? 'linux' : /windows/.test(name) ? 'windows' : /android|\.apk$/.test(name) ? 'android' : /switch/.test(name) ? 'switch' : 'other';

const files = Object.entries(build.artifacts).map(([name, a]) => ({
  platform: platformOf(name),
  name,
  bytes: a.bytes,
  sha256: a.sha256,
  url: `https://github.com/${repo}/releases/download/${build.tag}/${name}`,
}));

// The HD pack (build_release.py), without its build-only flag; hd.switch, when there is one,
// is the Switch's pack in the same release.
const { changed: _changed, ...hd } = build.hd;
if (!hd.version || !hd.content_sha256 || !hd.url) throw new Error('release.json has no versioned HD pack');
const target = new URL('../src/data/release.json', import.meta.url);
const listed = JSON.parse(readFileSync(target, 'utf8'));
// A new pack says which program it needs (prepare_hd_bundle.py NEEDS): without it every older
// program would offer it.
if (hd.content_sha256 !== listed.hd?.content_sha256 && !hd.needs)
  throw new Error(`HD ${hd.version} does not say which program it needs: add "needs" to hd in ${join(dir, 'release.json')}`);

const out = {
  published: true,
  version: build.version,
  tag: build.tag,
  commit: build.commit,
  date,
  github: `https://github.com/${repo}/releases/tag/${build.tag}`,
  quark,
  baidu,
  files,
  hd,
  hd_packs: publishPack(hd, listed.hd_packs ?? (listed.hd?.version ? [listed.hd] : [])),
};
writeFileSync(target, JSON.stringify(out, null, 2) + '\n');
console.log(`release.json: ${out.version} (${date}), ${files.length} files, HD ${out.hd_packs.map((p) => p.version + (p.needs ? ` (needs ${p.needs})` : '')).join(', ')}${build.hd.changed ? ' (new)' : ''}`);
