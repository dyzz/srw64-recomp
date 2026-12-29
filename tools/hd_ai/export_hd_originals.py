"""Export the original (ROM) picture behind every 2D image the current HD pack replaces.

Reads the bound art manifest (content/art/stage1-hd.json) and, for each HD image in it,
renders the same picture from the player's ROM, named by what it is (pilot, unit, weapon)
and grouped by kind. The 3D textures (battle ground models, world-map surfaces, space
objects) and the maps (tactical maps, the world map's starfield, the battle viewer's
backdrops) are left out. Names come from the original-graphics export
(tools/content/export_graphics.py, assets/original-graphics) and the zh-Hans term table.

    PYTHONPATH=src:. .venv/bin/python -B -m tools.hd_ai.export_hd_originals [--output assets/hd-originals]

Output is local only (ROM-derived): one folder per group and index.csv, which pairs each
original with the HD file it is replaced by.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path
import re
import shutil
import struct

from PIL import Image

from srw64_native.battle_graphics import decode_atlas, parse_scene, read_battle_units, render_scene
from srw64_native.original_images import decode_indexed
from srw64_rom.resources import ResourceTable
from tools.hd_ai.rt64_hash import ROOT

ART = ROOT / 'content/art/stage1-hd.json'
GRAPHICS = ROOT / 'assets/original-graphics'
DEFAULT = ROOT / 'assets/hd-originals'

FACTIONS = {1010: '我方', 1011: '敌方', 1012: '第三方', 1013: '已行动'}
SPRITE_KINDS = [  # HD row 'unit' label prefix -> group folder
    ('Final Dancouga cut-in', 'cut-in特写'), ('cut-in', 'cut-in特写'), ('Final Dancouga', 'cut-in特写'),
    ('beam', '光束'), ('weapon effect', '武器特效'), ('prop', '武器道具'), ('shield', '盾牌防御'),
    ('defence', '防御特效'), ('reaction', '反应特效'), ('hit', '命中特效'), ('explosion', '击坠爆炸'),
    ('brush', '必杀技毛笔字'), ('map movie', '地图合体变形动画'), ('human battle action', '人物格斗'),
    ('follow-on', '后续特效'), ('unscripted', '未被脚本调用'),
    ('Master Asia', '人物格斗'), ('Domon', '人物格斗'), ('Alberto', '人物格斗'),
]
# The generic beams (cutin_hd.BEAM_SCENES): each base scene and the two it changes to on a hit.
BEAM_BASE = {b + step: b for b in (3650, 3587, 3558, 4375, 3709, 3624, 3627, 3612, 3661, 4809, 4807, 3649)
             for step in range(3)}
# The reaction bank's own actors (cutin_hd.reaction_registries) and the defence effects by
# reaction code (func_801C4574; docs/design/battle-animation-rendering.md).
REACTIONS = {17: '光束护盾聚光', 861: '光束护盾光球', 0: '残像', 969: '诱饵爆散', 115: '诱饵爆炸'}
DEFENCES = {4264: '黄色星芒', 4367: '蓝色星芒', 4170: '粉色三角屏障', 4723: '粉色三角屏障', 4092: '切落刀光', 4089: '击落闪电'}
INTERMISSION = range(5470, 5478)
SCROLL = {3186, 3190, 3191}
STARFIELD = 5582


def safe(text: str) -> str:
    text = text.replace('<END>', '').replace('<BR>', ' ').strip()
    return re.sub(r'[\\/:*?"<>|\s]+', '_', text).strip('_') or '未命名'


class Names:
    """Pilots, units and weapons in zh-Hans, and owners of battle scenes from the original-graphics export."""

    def __init__(self, rom: bytes):
        terms = json.loads((ROOT / 'content/locales/terms/zh-Hans.json').read_text())['sections']
        self.terms = {k: {key.strip(): v.strip() for key, v in terms[k].items()} for k in ('units', 'pilots', 'weapons')}
        manifest = json.loads((GRAPHICS / 'manifest.json').read_text())
        animations = json.loads((GRAPHICS / 'animations.json').read_text())
        self.unit_names: dict[int, str] = {}           # unit index -> jp name
        self.scene_units: dict[int, set[str]] = defaultdict(set)
        self.atlas_units: dict[int, set[str]] = defaultdict(set)
        self.icon_units: dict[int, list[str]] = defaultdict(list)
        self.scene_owner: dict[int, set[str]] = defaultdict(set)  # cut-in / movie folders
        for f in manifest['files']:
            parts = f['path'].split('/')
            if parts[0] == 'units':
                index, _, name = parts[1].partition('-')
                self.unit_names[int(index)] = name
                if f['kind'] == 'unit-map-icon':
                    self.icon_units[f['resources'][0]].append(name)
                elif len(f['resources']) == 3:
                    self.scene_units[f['resources'][0]].add(name)
                    self.atlas_units[f['resources'][1]].add(name)
            elif parts[0] in ('cutins', 'movies') and len(f['resources']) == 3:
                owner = parts[1].partition('-')[2].replace('_·_', ' · ').replace('_', ' ')
                self.scene_owner[f['resources'][0]].add(self.weapon(owner) if parts[0] == 'cutins' else self.movie(owner))
        self.scene_weapons: dict[int, set[str]] = defaultdict(set)
        self.registry_weapons: dict[int, set[str]] = defaultdict(set)
        hit_weapons: dict[int, set[str]] = defaultdict(set)
        for row in animations['weapon']:
            hit_weapons[row['hit_script']].add(row['weapon'])
            for actor in row['actors']:
                self.scene_weapons[actor['scene']].add(row['weapon'])
                self.registry_weapons[actor['registry']].add(row['weapon'])
        # A hit script's pictures belong to every weapon whose header names that script.
        for row in animations['hit']:
            for actor in row['actors']:
                self.registry_weapons.setdefault(actor['registry'], set()).update(hit_weapons.get(row['index'], ()))
                self.scene_weapons.setdefault(actor['scene'], set()).update(hit_weapons.get(row['index'], ()))
        self.battle_units = read_battle_units(rom)
        labels = [json.loads(line)['label'] for line in (ROOT / 'assets/original-data/records/actors.jsonl').open()]
        self.face_actors: dict[int, list[str]] = defaultdict(list)
        for actor in range(361):
            image, palette = struct.unpack_from('>2H', rom, 0x84220 + 4 * actor)
            if palette != 609 and actor < len(labels) and not labels[actor].strip().isdigit() and labels[actor] not in self.face_actors[image]:
                self.face_actors[image].append(labels[actor])

    def movie(self, jp: str) -> str:
        """A map movie's folder name (コン・バトラーV 合体, オーラロード · トッド, チェンジ · ゲッター1) in zh-Hans."""
        words = {'合体': '合体', 'オーラロード': '奥拉之路', 'チェンジ': '变形', '（未使用）': '（未使用）'}
        out = jp
        for key in sorted(words, key=len, reverse=True):
            out = out.replace(key, words[key])
        for part in re.split(r'[ ·（）]+', jp):
            if part and part not in words:
                out = out.replace(part, self.unit(part) if part in self.terms['units'] else self.pilot(part))
        return out.replace(' · ', '·')

    def unit(self, jp: str) -> str:
        return self.terms['units'].get(jp.strip(), jp.strip())

    def pilot(self, jp: str) -> str:
        return self.terms['pilots'].get(jp.strip(), jp.strip())

    def weapon(self, jp: str) -> str:
        return self.terms['weapons'].get(jp.strip(), jp.strip())

    @staticmethod
    def join(names, limit: int = 3) -> str:
        names = sorted(dict.fromkeys(n for n in names if n))
        if not names:
            return ''
        return '、'.join(names[:limit]) + (f'等{len(names)}个' if len(names) > limit else '')

    def owner(self, scene: int, atlas: int, base: int | None = None, registry: int | None = None) -> str:
        """Who a battle scene belongs to: the weapons whose animations put its battle_scenes entry
        (or the scene) on, else the cut-in or movie it is, else the units it is drawn from; a
        follow-on goes by the scene it follows."""
        if registry is not None and self.registry_weapons.get(registry):
            return self.join(self.weapon(w) for w in self.registry_weapons[registry])
        for s in (scene, base):
            if s is None:
                continue
            if self.scene_weapons.get(s):
                return self.join(self.weapon(w) for w in self.scene_weapons[s])
            if self.scene_owner.get(s):
                return self.join(self.scene_owner[s])
            if self.scene_units.get(s):
                return self.join(self.unit(u) for u in self.scene_units[s])
        if self.atlas_units.get(atlas):
            return self.join(self.unit(u) for u in self.atlas_units[atlas])
        return ''


class Exporter:
    def __init__(self, output: Path):
        self.rom = (ROOT / 'rom.z64').read_bytes()
        self.table = ResourceTable(self.rom)
        self.names = Names(self.rom)
        self.out = output
        self.rows: list[dict] = []
        self.atlases: dict[tuple[int, int], Image.Image] = {}
        self.scenes: dict[tuple[int, int, int], tuple] = {}

    def data(self, rid: int) -> bytes:
        return self.table.extract(rid)[0]

    def save(self, image: Image.Image, group: str, name: str, resources: str, hd: Path | str, note: str = '') -> None:
        path = self.out / group / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.exists():
            stem, n = path.stem, 2
            while (path.parent / f'{stem}~{n}.png').exists():
                n += 1
            path = path.parent / f'{stem}~{n}.png'
        image.save(path)
        hd = str(Path(hd).relative_to(ROOT)) if isinstance(hd, Path) else hd
        self.rows.append({'分组': group.split('/')[0], '文件': str(path.relative_to(self.out)), '尺寸': f'{image.width}x{image.height}',
                          '原版资源': resources, 'HD 文件': hd, '说明': note})

    def scene(self, s: int, a: int, p: int):
        """(parsed scene, rendered frames) with the battle sprites' runtime palette."""
        from tools.hd_ai.cutin_hd import runtime_palette
        key = (s, a, p)
        if key not in self.scenes:
            scene = parse_scene(self.data(s))
            atlas, _ = decode_atlas(self.data(a), runtime_palette(p, self.data(p)))
            images, _ = render_scene(scene, atlas)
            self.scenes[key] = (scene, images)
        return self.scenes[key]

    def frame(self, s: int, a: int, p: int, f: int) -> Image.Image | None:
        """The frame cropped to the parts it draws, as the HD battle sprites are."""
        scene, images = self.scene(s, a, p)
        parts = scene.frames[f] if f < len(scene.frames) else ()
        if not parts:
            return None
        x0, y0 = scene.bounds()[:2]
        box = (min(q.x for q in parts), min(q.y for q in parts), max(q.x + q.w for q in parts), max(q.y + q.h for q in parts))
        return images[f].convert('RGBA').crop((box[0] - x0, box[1] - y0, box[2] - x0, box[3] - y0))

    # --- groups -------------------------------------------------------------------------

    def portraits(self, art: dict) -> None:
        from tools.hd_ai.portrait_batch import decode
        folder = ROOT / art['portraits']['path']
        for row in json.loads((folder / 'portraits.json').read_text())['images']:
            image, palette = row['image'], row['palette']
            if 1308 <= image <= 1311:
                name = f'主角{image - 1307}（存档画面）'
            else:
                name = self.names.join((self.names.pilot(n) for n in self.names.face_actors.get(image, [])), 4) or '未登记人物'
            picture = decode(self.table, image, palette).crop((0, 0, 96, 96))
            self.save(picture, '01-人物头像', f'{safe(name)}__{image}-{palette}.png', f'图像 {image} / 调色板 {palette}', folder / row['file'])

    def unit_poses(self, art: dict) -> None:
        folder = ROOT / art['units']['path']
        for row in json.loads((folder / 'units.json').read_text())['images']:
            s, a, p = row['scene'], row['atlas'], row['palette']
            jp = [self.names.unit_names.get(u, '') for u in row['units']] or list(self.names.scene_units.get(s, []))
            name = self.names.join((self.names.unit(n) for n in jp), 4) or f'场景{s}'
            _, images = self.scene(s, a, p)
            self.save(images[0].convert('RGBA'), '02-机体立绘', f'{safe(name)}__{s}-{a}-{p}.png',
                      f'场景 {s} / 图集 {a} / 调色板 {p}', folder / row['file'])

    def unit_extras(self, art: dict) -> None:
        folder = ROOT / art['unit_extras']['path']
        for row in json.loads((folder / 'unit-extras.json').read_text())['images']:
            s, a, p, f = row['scene'], row['atlas'], row['palette'], row['frame']
            picture = self.frame(s, a, p, f)
            if picture is None:
                continue
            owner = self.names.unit(row.get('unit', '')) or self.names.owner(s, a) or '未归属'
            self.save(picture, f'03-机体额外图/{safe(owner)}', f'{s}-{a}-{p}-f{f:02d}.png',
                      f'场景 {s} / 图集 {a} / 调色板 {p} / 帧 {f}', folder / row['file'], row.get('method', ''))

    def battle_sprites(self, art: dict) -> None:
        folder = ROOT / art['battle_sprites']['path']
        for row in json.loads((folder / 'battle-sprites.json').read_text())['images']:
            s, a, p, f = row['scene'], row['atlas'], row['palette'], row['frame']
            label = row.get('unit', '')
            kind = next((g for prefix, g in SPRITE_KINDS if label.startswith(prefix)), '其他')
            base = re.search(r'follow-on of scene (\d+)', label)
            if kind == '盾牌防御':
                number = int(label.split()[-1])
                jp = self.names.unit_names.get(number) or ''
                owner = self.names.unit(jp) if jp else self.names.owner(s, a)
            elif label.split()[0] in ('Master', 'Domon', 'Alberto', 'Final'):
                owner = {'Master': 'マスターアジア', 'Domon': 'ドモン', 'Alberto': 'アルベルト',
                         'Final': 'ファイナルダンクーガ'}[label.split()[0]]
                owner = {'マスターアジア': '东方不败', 'ファイナルダンクーガ': '终极断空我'}.get(owner) or self.names.pilot(owner)
            elif kind == '光束':
                owner = f'通用光束{BEAM_BASE.get(s, s)}'
            elif kind in ('击坠爆炸',):
                owner = '通用'
            elif kind == '反应特效':
                owner = REACTIONS.get(int(label.split()[-1]), '')
            elif kind == '防御特效':
                owner = next((DEFENCES[b] for b in DEFENCES if 0 <= s - b <= 3), f'反应码{int(label.split()[-1]):#04x}')
            else:
                number = re.fullmatch(r'(?:cut-in|weapon effect|prop|hit|unscripted) (\d+)', label)
                owner = self.names.owner(s, a, int(base.group(1)) if base else None,
                                         int(number.group(1)) if number else None)
            owner = owner or re.sub(r'^(cut-in|hit|unscripted|follow-on of scene) ?', lambda m: {
                'cut-in': 'cut-in登记', 'hit': '命中登记', 'unscripted': '登记', 'follow-on of scene': '跟在场景'}[m.group(1)], label)
            picture = self.frame(s, a, p, f)
            if picture is None:
                continue
            self.save(picture, f'04-战斗演出/{kind}/{safe(owner or "未归属")}', f'{s}-{a}-{p}-f{f:02d}.png',
                      f'场景 {s} / 图集 {a} / 调色板 {p} / 帧 {f}', folder / row['file'],
                      label + (f"；变体 {'、'.join(row['variants'])}" if row.get('variants') else ''))

    def battle_sequences(self, art: dict) -> None:
        """The big explosions the pack draws as one run of whole pictures: every frame of the
        two layers each run stands for."""
        if 'battle_sequences' not in art:
            return
        folder = ROOT / art['battle_sequences']['path']
        for row in json.loads((folder / 'battle-sequences.json').read_text())['sequences']:
            files = [p['file'] for p in row['pictures']]
            for layer in row['layers']:
                s, a, p = layer['scene'], layer['atlas'], layer['palette']
                for f in range(len(self.scene(s, a, p)[0].frames)):
                    picture = self.frame(s, a, p, f)
                    if picture is not None:
                        self.save(picture, f"04-战斗演出/击坠爆炸/整图序列-{safe(row['name'])}", f'{s}-{a}-{p}-f{f:02d}.png',
                                  f'场景 {s} / 图集 {a} / 调色板 {p} / 帧 {f}', folder / files[0], f'整串 {len(files)} 张，到 {files[-1]}')

    def unit_icons(self, art: dict) -> None:
        from tools.hd_ai.unit_icon_hd import read_ci4, read_palette, render
        pack = ROOT / art['source']['path']
        bound = {t['hash'] for t in art['textures'] if t['kind'] == 'icon'}
        keys = json.loads((ROOT / 'assets/hd-ai/unit-icons/v2/pack-keys.json').read_text())['keys']
        palettes = {p: read_palette(self.data(p)) for p in FACTIONS}
        for key in keys:
            if key['hash'] not in bound:
                continue
            rid, p = key['icon'], key['palette']
            name = self.names.join((self.names.unit(n) for n in self.names.icon_units.get(rid, [])), 3) or f'图标{rid}'
            picture = render(read_ci4(self.data(rid)), palettes[p])
            self.save(picture, f'05-地图机体图标/{FACTIONS[p]}', f'{safe(name)}__{rid}.png',
                      f'图像 {rid} / 调色板 {p}', pack / f"icon-{key['hash']}.png")

    def backgrounds(self, art: dict) -> None:
        from tools.hd_ai import background_hd, battle_sky_hd
        folder = ROOT / art['backgrounds']['path']
        skies = battle_sky_hd.skies(self.rom)
        for row in json.loads((folder / 'backgrounds.json').read_text())['images']:
            image, palette = row['image'], row['palette']
            if image == STARFIELD:
                continue
            if image in INTERMISSION:
                shade = '暗' if palette >= 5486 else '亮'
                picture = background_hd.decode(self.table, image, palette)
                group, name = '06-背景/场间背景', f'场间{image - 5469}-{shade}__{image}-{palette}.png'
            elif image in SCROLL:
                picture = battle_sky_hd.decode(self.table, image, palette, any_size=True)
                group, name = '06-背景/必杀技能量背景', f'{image}-{palette}.png'
            else:
                picture = battle_sky_hd.decode(self.table, image, palette, any_size=True)
                terrains = '、'.join(sorted(skies.get((image, palette), ()))) or '未分类'
                group, name = '06-背景/战斗天空', f'{safe(terrains)}__{image}-{palette}.png'
            self.save(picture, group, name, f'图像 {image} / 调色板 {palette}', folder / row['file'])

    def title(self, art: dict) -> None:
        from tools.hd_ai.title_hd import scene_frame
        folder = ROOT / art['scene_images']['path']
        for row in json.loads((folder / 'scene-images.json').read_text())['images']:
            for f in row['frames']:
                picture = scene_frame(self.table, row, f)
                self.save(picture, '07-标题画面', Path(row['file']).stem + '.png',
                          f"场景 {row['scene']} / 图集 {row['atlas']} / 调色板 {row['palette']} / 帧 {f}", folder / row['file'])

    def frames(self, art: dict) -> None:
        """The dialogue border (resource 1296 slices in the dialogue palette, laid out as the game
        places them) and the battle HUD frame (scene 1193 on the same strip, palette 1301)."""
        from tools.hd_ai.dialogue_frame_asset import LOCATIONS, PALETTE
        strip = self.data(1296)
        hd = f"{art['source']['path']}/frame-resource1296-*.png"
        layout = Image.new('RGBA', (192, 64))
        sheet = decode_indexed(strip, struct.pack('>4H', 3, len(PALETTE), 0, 0) + PALETTE).convert('RGBA')
        for x, (dx, dy) in LOCATIONS.items():
            layout.alpha_composite(sheet.crop((x, 0, x + 16, 16)), (dx, dy))
        self.save(layout, '08-窗口边框', '对话框边框.png', '图像 1296（对话框调色板）', hd, '按游戏摆放的 13 个切片')
        self.save(sheet, '08-窗口边框', '边框切片条-对话框调色板.png', '图像 1296', hd)
        from tools.hd_ai.frame_hd import atlas_indices, compose, palette_rgba
        grid = compose(self.data(1193), atlas_indices(self.table, 1296)[0])
        colours = palette_rgba(self.table, 1301)
        hud = Image.new('RGBA', (len(grid[0]), len(grid)))
        hud.putdata([tuple(colours[n]) for row in grid for n in row])
        self.save(hud.crop(hud.getbbox()), '08-窗口边框', '战斗HUD边框.png', '场景 1193 / 图集 1296 / 调色板 1301', hd)

    def run(self) -> None:
        art = json.loads(ART.read_text())
        if self.out.exists():
            shutil.rmtree(self.out)
        self.out.mkdir(parents=True)
        for step in (self.portraits, self.unit_poses, self.unit_extras, self.battle_sprites,
                     self.battle_sequences, self.unit_icons, self.backgrounds, self.title, self.frames):
            before = len(self.rows)
            step(art)
            print(f'{step.__name__}: {len(self.rows) - before}', flush=True)
        with (self.out / 'index.csv').open('w', newline='', encoding='utf-8-sig') as f:
            writer = csv.DictWriter(f, fieldnames=list(self.rows[0]))
            writer.writeheader()
            writer.writerows(self.rows)
        (self.out / 'README.txt').write_text(
            '当前 HD 包（content/art/stage1-hd.json）里每张 2D 图对应的原版图，从 ROM 渲染。\n'
            '不含 3D 贴图（战斗地面模型、世界地图地表、宇宙物件）和地图（战术地图、世界地图星空、战斗场景底图）。\n'
            'index.csv：每个文件的原版资源号与替换它的 HD 文件。文件名末尾的数字是资源号（场景-图集-调色板-f帧）。\n'
            '由 tools/hd_ai/export_hd_originals.py 生成；ROM 派生内容，只留本地。\n', encoding='utf-8')
        print(f'{len(self.rows)} images -> {self.out}')


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--output', type=Path, default=DEFAULT)
    Exporter(parser.parse_args().output).run()


if __name__ == '__main__':
    main()
