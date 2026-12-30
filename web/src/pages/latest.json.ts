// /latest.json: what the game's update check reads (docs/design/website.md §5.3,
// docs/native/update-check.md). `hd_packs`: the HD packs, which have versions of their own,
// newest first, each with the oldest program that draws it (`needs`). `hd` is for programs up
// to 0.5.5.1, which know no `needs` and offer whatever is there: the newest pack without one.
// `text`: the newest text update list, the whole text by short hash, for every release's game
// (docs/design/text-updates.md); written by tools/release/build_text_update.py.
import { allFiles, hdPacks, published, release } from '../data/release';
import { packForOldPrograms, type HdPack } from '../lib/hd-packs';
import textUpdate from '../data/text-update.json';

const LANGS = ['zh', 'tw', 'en', 'ja', 'ko'] as const;
const install = (lang: string) => `https://srw64.dreamquest.club/${lang}/install/`;
const byLang = (url: (lang: string) => string) => Object.fromEntries(LANGS.map((l) => [l, url(l)]));

// The install page has the newest pack only; an older one is on its own release's page.
const describe = (pack: HdPack) => ({
  version: pack.version,
  ...(pack.needs && { needs: pack.needs }),
  download: byLang((l) => (pack === hdPacks[0] ? `${install(l)}#hd` : pack.github)),
  github: pack.github,
  name: pack.name,
  bytes: pack.bytes,
  sha256: pack.sha256,
  url: pack.url,
});
const oldPrograms = packForOldPrograms(hdPacks);

export const GET = () =>
  new Response(
    JSON.stringify(
      {
        schema: 'srw64.latest.v1',
        version: release.version,
        tag: release.tag,
        commit: release.commit,
        date: release.date,
        notes: byLang((l) => `https://srw64.dreamquest.club/${l}/blog/v${release.version.replaceAll('.', '-')}/`),
        download: byLang(install),
        github: release.github,
        quark: release.quark,
        baidu: release.baidu,
        files: allFiles,
        // A pack from before HD versions has none, and is offered to nobody.
        // Taken down (published false): no files and no HD pack to offer.
        ...(published && oldPrograms?.version && { hd: describe(oldPrograms) }),
        ...(published && { hd_packs: hdPacks.filter((p) => p.version).map(describe) }),
        ...(published && 'revision' in textUpdate && { text: textUpdate }),
      },
      null,
      2,
    ),
    { headers: { 'Content-Type': 'application/json; charset=utf-8' } },
  );
