// Which HD packs the site keeps on offer. A pack may need a program that draws what is new in
// it (`needs`, the oldest release that can); a player with an older program is offered the
// newest pack that one can use (docs/native/update-check.md). Read by /latest.json, written by
// scripts/sync-release.mjs, which node runs as it is: no imports, no enums.
export type HdPack = { version: string; content_sha256?: string; needs?: string; github: string; name: string; bytes: number; sha256: string; url: string };

// Versions as the game compares them (src/host/update_version.hpp): "0.3.10" after "0.3.9".
export function compareVersions(a: string, b: string): number {
  const parts = (text: string) => text.split('.').map(Number);
  const [x, y] = [parts(a), parts(b)];
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const by = (x[i] ?? 0) - (y[i] ?? 0);
    if (by) return by;
  }
  return 0;
}

// The list after `pack` is published, newest first: `pack`, then the earlier ones an older
// program still takes. One that needs as much as `pack` or more is offered to nobody again.
export function publishPack(pack: HdPack, listed: HdPack[]): HdPack[] {
  return [pack, ...listed.filter((p) => p.version !== pack.version && compareVersions(p.needs ?? '0', pack.needs ?? '0') < 0)];
}

// Programs up to 0.5.5.1 read only `hd` in /latest.json and know no `needs`: theirs is the
// newest pack without one.
export const packForOldPrograms = (packs: HdPack[]) => packs.find((p) => !p.needs);
