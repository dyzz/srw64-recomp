# srw64.dreamquest.club

The MARCHWIND 64 website: an Astro static site in four languages (`/zh/`, `/tw/`, `/en/`, `/ja/`) plus a small API (`api/server.mjs`) for story search and translation suggestions.

Traditional Chinese (`/tw/`, zh-Hant, Taiwan) is not written: as in the game, it is the Simplified Chinese converted. Its pages are built from the zh text (`tl()` in `src/i18n.ts` picks it), and the build's last step, `scripts/zh_hant_pages.py` (run by `astro.config.mjs`, with `../.venv/bin/python` or `SRW64_PYTHON`), converts their words with the game's converter (`src/srw64_native/zh_hant.py`: OpenCC s2twp, the Taiwan names and kept words of `content/translation/zh-Hant/names.json`). Only text in zh-Hant is converted (an element with `lang="zh-Hans"`, `ja` or `en` keeps its own), Japanese words inside a Chinese sentence stay, names follow the Japanese page at the same path, and links into `/zh/` go to `/tw/` unless they carry `hreflang`. A JSON payload in a page is converted only under the keys its `data-zh-hant` attribute lists. A wrong word is fixed in `names.json` (`words`), which fixes the game's zh-Hant too; then rerun `tools/translation/make_zh_hant.py`. The `/tw/` pages take no suggestions, and their story search reads the game's zh-Hant text (`export_story.py` writes it into `search.json`). `npm run dev` does not convert: `/tw/` shows Simplified there.
The design notes stay outside the repository, since they describe the server.

```sh
npm --prefix web install
npm --prefix web run dev      # http://localhost:4321
npm --prefix web run build    # writes web/dist/
```

## Layout

- `src/i18n.ts`: languages and shared strings. Page copy lives in `src/copy/` (home, install) and in Markdown under `src/content/` (FAQ, blog posts), one file per language.
- Release notes (`/<lang>/releases/`) are built from the release posts, blog posts with `version`: each shows its opening paragraphs and the section under `## 本版更新` / `## What's new` / `## 更新内容`, so a release post needs that heading.
- The Android compatibility list (`/<lang>/android/`) comes from `src/data/android.ts`: one row per chip tested on a real phone, plus unconfirmed reports, known issues and what is untested. Update it (and `asOf`/`updated`) with each release that changes anything for Android.
- `src/data/release.json`: the current release (version, date, files, sizes, SHA-256, links). Regenerate it from a `build_release.py` output with `node web/scripts/sync-release.mjs build/release/<version>-<commit> [--quark <share link>]`. The download page and `/latest.json` (read by the game's update check) both come from it.
- Technical docs (`/docs/`): Markdown in `src/content/docs/<lang>/<slug>.md`, the same slug in each language. `script-commands.md` is generated from the layout lock's `stage_scripts` table by `python3 web/scripts/build_script_reference.py` (names and operands translated in `web/scripts/script-reference-i18n.json`; `--check` fails when a page is stale or a string untranslated). The same script writes `public/docs/mini-stage/llms.txt`, the mini stage usage and full reference in one file for AI agents, linked from the mini stage page. Every page is also served as Markdown at `/<lang>/docs/<slug>.md`.
- Guide pages (`/guide/`) render `guide/data/<language>/` the way `tools/content/build_guide.py` renders the offline guide; the offline file is served as `/downloads/marchwind64-guide.html`.
- `public/brand/`: the M64 mark (`m64-icon.png`, favicons `icon-*.png`) and the title logo for each language (`title-<lang>.webp`, `-small` for the footer), trimmed from the logo set; `title-tw` is the zh-Hant master in `tools/release/brand`, trimmed to its outline and scaled to 1400 and 480 wide.
- `public/media/`: screenshots, as WebP (1280 wide, hero 1600), most in three languages (`*-zh`, `*-en`, `*-ja`; the Traditional pages show the zh ones). Taken 2026-10-05 from debug runs of 0.3.5 at a 1280×720 window with the HD pack: the Battle Viewer (hero, finishing moves), the `battle-ui` mini stage (pre-battle page, map, settings, Library) and the `scene8` mini stage (dialogue, history, original/HD pair). In mini stages the protagonist has no portrait (no protagonist was chosen), so avoid lines spoken by the protagonist or partner.
- Scramble Gather cards: the gallery draws each card from layers. `node web/scripts/export_card_images.mjs OUT` (with the dev server running) makes the flat pictures, one zip per language, for the GitHub release that `setZip` in `src/lib/scramble-gather.ts` links to; after a change to the cards, publish them under a new tag and change it there. A single card is saved in the browser (`src/scripts/save-card-image.ts`).
- Visual style: the palette and slanted shapes of the game's modern UI (`src/native/ui/frontend.cpp`); dark only. The Latin display font is Chakra Petch (OFL, from `@fontsource`); CJK text uses system fonts.

## Game data

The story, Library and image pages need data derived from the ROM, which is not in git:

```sh
.venv/bin/python web/scripts/export_story.py      # web/.data/story, web/public/gen/portraits
.venv/bin/python web/scripts/export_history.py    # web/.data/history (after export_story.py)
.venv/bin/python web/scripts/export_library.py --check   # web/.data/library.json
.venv/bin/python web/scripts/export_images.py     # web/public/gen/units and the Library portraits
```

The story export also compares every line with the latest game release (the tag in `src/data/release.json`, or `--baseline TAG`): the stage list counts the lines changed since then, and each stage marks them, with "only changed" comparing old and new text. It records the last commit that changed the translations and whether `content/` had uncommitted edits. The Library export does the same for every name and term of each entry. `export_history.py` lists every commit since that release that changed a translation, with its changed lines (story, battle quotes, terms), for the history pages under `/<lang>/story/history/`; it reads committed files only.

In development run the API beside the dev server (`.claude/launch.json` has `web` and `web-api`); the dev server proxies `/api`.

## Deploy

`bash web/deploy/deploy.sh` is the one command for every site change: it runs `npm ci` when `package-lock.json` changed, exports the story, Library and history data again when the committed translations or the release tag in `src/data/release.json` moved on (and the Library images every time; they only redo changed ones), builds, uploads a release, switches to it (nginx config, systemd units and the daily database backup are in `web/deploy/`), has the origin refresh the CDN through its RAM role (`cdn:RefreshObjectCaches` on the domain) and checks that the CDN serves the new `deploy-id.txt` (`SRW64_DEPLOY_NO_CDN=1` skips that). Visitor statistics: Nginx forwards `/analytics/script.js` and `/analytics/api/send` to Umami on the server (set up apart); the build takes the public website ID from `PUBLIC_UMAMI_WEBSITE_ID` or `~/.config/srw64/site-analytics-id`, and without one the pages send nothing. A read-only share link made in Umami (website > share, views chosen there) is served at `/share/<code>` on the site: Nginx forwards only what that page reads, GET only, and keeps logins, visitor sessions, exports and writes closed; the link itself is kept out of the repository. A board share (several websites on one page) also reads `/api/boards/<id>` with its token. Maintainers answer suggestions with `node web/api/admin.mjs`.

A site release after handling suggestions: change the translations, commit them, then `deploy.sh` (it exports again by itself). The suggestions answered by the new text show as accepted or as the final wording once the site has it. `deploy.sh` stops when an export is due while `content/` has uncommitted translations (`SRW64_DEPLOY_DIRTY=1` exports them anyway).


Visibility: every suggestion is public as soon as it is sent, in every state (pending, needs clarification, done, declined), except a hidden one (user, 2026-10-26; until then only handled ones were public). Moderation: `admin.mjs hide <id…>` keeps a suggestion's words off every list but its author's; `ban <id…>` stops those suggestions' authors from writing, and since an identity is only a cookie, also the address each came from for 30 days (a salted hash kept on a suggestion for 30 days, the salt only in the database); `unhide` and `unban` undo them. Nicknames that read as the site's own voice (管理, 维护, admin, MARCHWIND…) are refused.

Security, as deployed: pages carry a Content-Security-Policy `<meta>` with hashes (`security.csp` in `astro.config.mjs`: scripts only from the site or hashed inline ones; `is:inline` scripts would be blocked, so none are used), and Nginx adds `deploy/nginx-srw64-headers.conf` (no framing, nosniff, referrer policy). A suggestion's link back is kept only as a path on the site. Only the CDN reaches the origin: `web/deploy/origin-secret.sh` makes a secret on the server (`/etc/srw64-origin-secret`, root only), has the CDN send it as the back-to-origin header `X-Srw64-Origin`, and writes `/etc/nginx/srw64-cdn.conf`, which answers 403 to requests without it (but the server's own) and then trusts the visitor's address the CDN passes in `Ali-Cdn-Real-Ip`; the API rate-limits and bans by that (`X-Real-IP`). If the server's RAM role may not change the CDN, the script stops before touching Nginx: add the header in the CDN console (read the value on the server yourself) and run it again with `--cdn-done`. The secret is never printed and never enters the repository. HSTS is set on the CDN. The CDN fetches from the origin over HTTPS on 443 (back-to-origin protocol and SNI set on the CDN): its overseas nodes cross the border, and plain HTTP there was cut whenever a URL named a blocked site. The 443 listener lives in `/etc/nginx/srw64-tls.conf` on the server, written by hand and included by `nginx-srw64.conf`: `listen 443 ssl` with the `*.dreamquest.club` certificate that `srw64-cert-renew` renews (a drop-in on that service reloads Nginx after it runs). The ECS security group must let TCP 443 in.

The maintainers' API is not public (`/api/admin/` answers 404): `admin.mjs` opens an ssh tunnel to the API on the server for each command and closes it after.

The origin is a server behind the CDN; Nginx serves `/srv/srw64/public` for `srw64.dreamquest.club`. `deploy.sh` reaches it by an ssh host name from `SRW64_DEPLOY_HOST` or `~/.config/srw64/site-deploy-host`, so the repository never names it.
