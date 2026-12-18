#!/usr/bin/env python3
"""Verify the mouse on the original's tactical map (docs/design/mouse-controls.md).

Launches the move-jump mini stage (タケル at 8,8 in open ground, a friend at 10,8, one foe
at 15,12) and drives it with real SDL mouse events through the debug interface's `mouse`
method, the path a player's mouse takes:

  the cursor follows the pointer onto a square; a click on タケル opens his menu; the
  wheel moves the highlight, two steps sent at once both count; right click closes the
  menu; 移動 by click, the wheel walks the farthest squares and lights them; right click
  cancels; the picture's right edge scrolls the map to its end and the camera stays; a
  right drag moves the map by hand without a B.

Then the mouse mini stage (config/recomp/mini-stages/mouse.json: thirteen of ours, ザンボット3
beside an enemy): a right click on a unit opens its window and on an empty square does
nothing; the two pages of weapons; whom a spirit is for; the yes/no before the turn ends,
いいえ and はい; the enemy's phase, where the mouse moves neither cursor nor camera.

Between them the picks stage (mouse-picks.json): a repair and a resupply of the unit clicked;
MAP weapons turned by the pointer (ゴラオン), aimed and asked again (GP02), around the unit and
along a line; the windows of 地面 / 変形, of the map menu's settings and of 保存.

Then the acceptance stage (mouse-acceptance.json): its opening's dialogue a click a page,
and the story choice; in the third stage the battle animation ended by the right button
and by Esc.

Screenshots and mouse-checks.json go to the run directory. Run it only with the user's
go-ahead: one run takes a few minutes and builds the host."""
import json
from pathlib import Path
import struct
import sys
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from recomp.debug.session import Session
from recomp.script_lab.mini_stage import compile_stage

ROOT = Path(__file__).resolve().parents[3]
STATE, SUB = 0x80172EB0, 0x80172EB2
CURSOR_X, CURSOR_Y = 0x80102308, 0x8010230C
SCROLL_X, SCROLL_Y = 0x8010F5D4, 0x8010F5D8
MAP_W = 0x80172EC4
MENU_INDEX = 0x80172ED6

s = Session.launch(language='zh-Hans', images='hd', mini_stage=str(ROOT / 'config/recomp/mini-stages/move-jump.json'))
print('RUN', s.run, flush=True)
checks = []


def check(name, passed, state):
    checks.append({'check': name, 'passed': bool(passed), 'state': state})
    (s.run / 'mouse-checks.json').write_text(json.dumps(checks, ensure_ascii=False, indent=2) + '\n')
    print(name, 'PASS' if passed else 'FAIL', state, flush=True)
    assert passed, (name, state)


def shot(name):
    s.client.call('screenshot', path=str(s.run / f'{name}.png'))


def mem(address, size=4):
    return bytes.fromhex(s.client.call('memory.read', address=address, size=size)['hex'])


def u8(address):
    return mem(address, 1)[0]


def s32(address):
    return struct.unpack('>i', mem(address))[0]


def f32(address):
    return struct.unpack('>f', mem(address))[0]


def mouse(action, **params):
    s.client.call('mouse', action=action, **params)


def mstate():
    return s.client.call('status')['mouse']


def until(test, timeout=8.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if test():
            return True
        time.sleep(.1)
    return test()


def cursor():
    return (int(f32(CURSOR_X) - 32) // 16, int(f32(CURSOR_Y) - 32) // 16)


# Window points to picture pixels: linear on each axis, measured from two moves.
def calibrate():
    samples = []
    for x, y in ((200, 160), (600, 460)):
        mouse('move', x=x, y=y)
        time.sleep(.3)
        samples.append(((x, y), mstate()['pointer']))
    (wx0, wy0), (px0, py0) = samples[0]
    (wx1, wy1), (px1, py1) = samples[1]
    sx, sy = (px1 - px0) / (wx1 - wx0), (py1 - py0) / (wy1 - wy0)
    return lambda px, py: (wx0 + (px - px0) / sx, wy0 + (py - py0) / sy)


def square_point(to_window, cx, cy):
    """The window point at a square's middle, the camera as it is now."""
    left = mstate()['view_left']
    return to_window(left + s32(SCROLL_X) + cx * 16 + 40, s32(SCROLL_Y) + cy * 16 + 40)


OBJECTS = 0x800FFA74   # the render objects (mouse-controls.md §8)


def state():
    return u8(STATE), u8(SUB)


def point(px, py):
    """The pointer on a point of the centred 320."""
    x, y = to_window(px + mstate()['view_extra'] / 2, py)
    mouse('move', x=x - 4, y=y)
    mouse('move', x=x, y=y)
    time.sleep(.5)
    return x, y


def click(px=None, py=None, button='left', wait=1.0):
    if px is not None:
        point(px, py)
    mouse('click', button=button)
    time.sleep(wait)


def menu_row(row, window=0x2E, bar=0x27):
    """The middle of an upright menu's row, from its window's and its bar's objects."""
    top = f32(OBJECTS + window * 0xC4 + 4)
    left, width = f32(OBJECTS + bar * 0xC4), f32(OBJECTS + bar * 0xC4 + 12)
    return left + width / 2, int(top) + 16 + row * 16


s.enter_mini_stage()
check('map-idle', until(lambda: u8(STATE) == 5, 30), {'state': u8(STATE)})
to_window = calibrate()
time.sleep(.5)

# The cursor follows the pointer.
x, y = square_point(to_window, 6, 6)
mouse('move', x=x - 20, y=y - 20)
mouse('move', x=x, y=y)
check('follow', until(lambda: cursor() == (6, 6)), {'cursor': cursor()})
shot('follow')

# A click on the unit opens its menu.
x, y = square_point(to_window, 8, 8)
mouse('click', x=x, y=y)
check('click-unit', until(lambda: u8(STATE) == 8), {'state': u8(STATE), 'cursor': cursor()})
shot('menu')

# The wheel moves the highlight; two steps at once both count.
before = u8(MENU_INDEX)
mouse('wheel', amount=-1)
check('wheel-down', until(lambda: u8(MENU_INDEX) != before), {'from': before, 'to': u8(MENU_INDEX)})
before = u8(MENU_INDEX)
mouse('wheel', amount=-1)
mouse('wheel', amount=-1)
time.sleep(1)
after = u8(MENU_INDEX)
check('two-steps', after != before, {'from': before, 'to': after, 'count': u8(0x80172ED4)})

# Right click closes the menu.
mouse('click', button='right')
check('right-closes', until(lambda: u8(STATE) == 5), {'state': u8(STATE)})

# 移動: the first item of the unit menu.
mouse('click', x=x, y=y)
until(lambda: u8(STATE) == 8)
click(*menu_row(0))
check('choose-move', until(lambda: u8(STATE) == 0xC and u8(SUB) == 0), {'state': u8(STATE), 'sub': u8(SUB)})
mouse('wheel', amount=-1)
time.sleep(.6)
mj = s.client.call('status')['move_jump']
far = mj.get('farthest') or []
size = mj.get('size') or 31
centre = size // 2
cell = (cursor()[0] - 8 + centre) + (cursor()[1] - 8 + centre) * size
check('ring-step', cell in far, {'cursor': cursor(), 'farthest': len(far)})
check('ring-lit', until(lambda: (lambda st: st['move_jump'].get('highlight_vi') and st['vi'] - st['move_jump']['highlight_vi'] < 8)(s.client.call('status')), 2),
      {'highlight_vi': s.client.call('status')['move_jump'].get('highlight_vi')})
shot('ring')
mouse('click', button='right')
check('right-cancels', until(lambda: u8(STATE) in (5, 6, 8)), {'state': u8(STATE)})
if u8(STATE) == 8:
    mouse('click', button='right')
until(lambda: u8(STATE) == 5)

# The picture's right edge scrolls the map to its end; the camera stays there.
st = mstate()
view = 320 + st['view_extra']
lowest = min(0, view - s32(MAP_W))
x, y = to_window(st['view_left'] + view - 4, 120)
mouse('move', x=x - 30, y=y)
mouse('move', x=x, y=y)
reached = until(lambda: s32(SCROLL_X) == lowest, 20)
check('edge-scroll', reached, {'scroll': s32(SCROLL_X), 'lowest': lowest})
cx, cy = cursor()
check('cursor-inner', 32 <= cx * 16 + 32 + s32(SCROLL_X) <= 272 + st['view_extra'], {'cursor': (cx, cy), 'scroll': s32(SCROLL_X)})
x, y = to_window(st['view_left'] + view / 2, 120)
mouse('move', x=x, y=y)
time.sleep(1)
check('edge-stays', s32(SCROLL_X) == lowest, {'scroll': s32(SCROLL_X)})
shot('edge')

# A right drag moves the map by hand and sends no B.
start = s32(SCROLL_X)
mouse('down', button='right', x=x, y=y)
for step in range(1, 9):
    mouse('move', x=x + step * 15, y=y)
    time.sleep(.05)
time.sleep(.4)
dragged = s32(SCROLL_X)
check('drag-moves', dragged > start, {'from': start, 'to': dragged, 'dragging': mstate()['dragging']})
mouse('up', button='right')
time.sleep(1)
check('drag-stays', s32(SCROLL_X) == dragged and u8(STATE) == 5, {'scroll': s32(SCROLL_X), 'state': u8(STATE)})
shot('drag')

PHASE, ROSTER = 0x8010F5E8, 0x8015E100
ANSWER, ANSWER_TOP = 0x802271DB, 0x8022720C
WEAPON_ROW, WEAPON_PAGE, WEAPON_PAGES = 0x802271DB, 0x802271D8, 0x802271D9


def unit(slot):
    """The unit's record of one of ours (roster +0xC) and its pilot's (+0x38 of that)."""
    record = s32(ROSTER + slot * 0x14 + 12) & 0xFFFFFFFF
    return record, s32(record + 0x38) & 0xFFFFFFFF


def write(address, data):
    s.client.call('memory.write', address=address, hex=data.hex())


def click_square(cx, cy, button='left', wait=1.2):
    x, y = square_point(to_window, cx, cy)
    mouse('move', x=x - 4, y=y)
    mouse('move', x=x, y=y)
    time.sleep(.4)
    mouse('click', button=button)
    time.sleep(wait)


def answer(row):
    bar = OBJECTS + 0x28 * 0xC4
    return f32(bar) + f32(bar + 12) / 2, s32(ANSWER_TOP) + row * 16 + 8


def home():
    for _ in range(10):
        if state()[0] == 5:
            return True
        mouse('click', button='right')
        time.sleep(1)
    return False


def load(name, last):
    """Another mini stage, from the map at rest; last is the slot of its last unit of ours."""
    global to_window
    image = s.run / f'{name}-image.json'
    image.write_text(json.dumps(compile_stage(json.loads((ROOT / f'config/recomp/mini-stages/{name}.json').read_text()))))
    s.client.call('mini_stage.load', path=str(image))
    until(lambda: u8(STATE) != 5, 10)
    if s.client.call('status')['intro'].get('title_major') == 3:
        s.client.call('ui.click', id='mini-enter')
    until(lambda: state() == (5, 0) and u8(PHASE) == 1 and u8(ROSTER + last * 0x14) != 0, 60)
    time.sleep(3)
    to_window = calibrate()
    # The opening's camera and the turn's banner are over once the cursor follows the pointer.
    followed, end = 0, time.monotonic() + 60
    while followed < 2 and time.monotonic() < end:
        target = (8 + followed, 4 + followed)
        x, y = square_point(to_window, *target)
        mouse('move', x=x - 4, y=y)
        mouse('move', x=x, y=y)
        time.sleep(.6)
        followed = followed + 1 if cursor() == target else 0
    check(name + '-ready', followed == 2, {'state': state(), 'cursor': cursor()})
    time.sleep(1)


# The second stage: whom, where, and the small windows.
load('mouse-picks', 11)
MAP_DIRECTION = 0x80223167   # 0 up, 1 right, 2 down, 3 left
ATTACK, GROUND, CHANGE, REPAIR, RESUPPLY = 3, 4, 6, 13, 14   # the unit menu's kinds, 0x80227258 + 4 n
for slot in range(12):
    record, pilot = unit(slot)
    write(pilot + 0x20, bytes([150]))
    full = struct.unpack('>4H', mem(record + 4, 8))
    write(record + 4, struct.pack('>H', full[1] // 2))
    write(record + 8, struct.pack('>H', full[3] * 3 // 4))


def unit_item(cx, cy, kind):
    home()
    click_square(cx, cy)
    kinds = [u8(0x80227258 + 4 * n) for n in range(u8(0x80172ED4))]
    if state()[0] != 8 or kind not in kinds:
        shot('no-item')
        check(f'unit-menu-{cx}-{cy}', False, {'state': state(), 'cursor': cursor(), 'kinds': kinds, 'wanted': kind, 'mouse': mstate()})
    click(*menu_row(kinds.index(kind)), wait=1.4)


def weapon(row):
    click(150, row * 16 + 0x2D + 8, wait=1.3)


def point_square(cx, cy):
    x, y = square_point(to_window, cx, cy)
    mouse('move', x=x - 4, y=y)
    mouse('move', x=x, y=y)
    time.sleep(.7)


def finish(clicks=3):
    """Through a repair's or an attack's own pages, back to the map."""
    for _ in range(clicks):
        if state()[0] != 5:
            mouse('click')
            time.sleep(1)
    return until(lambda: state() == (5, 0), 40)


hurt = unit(2)[0]
for name, at, kind, pick, offset in (('repair', (6, 6), REPAIR, 0x3C, 4), ('resupply', (7, 7), RESUPPLY, 0x3B, 8)):
    unit_item(*at, kind)
    check(name + '-pick', state() == (pick, 0), state())
    before = mem(hurt + offset, 2)
    click_square(7, 6)
    finish()
    check(name + '-target', mem(hurt + offset, 2) > before, {'before': before.hex(), 'after': mem(hurt + offset, 2).hex()})

unit_item(6, 10, ATTACK)
weapon(3)
check('map-turn', state() == (0x17, 2) and u8(MAP_DIRECTION) == 0, {'state': state(), 'direction': u8(MAP_DIRECTION)})
for square, direction in (((10, 10), 1), ((6, 13), 2), ((4, 10), 3), ((6, 7), 0)):
    point_square(*square)
    check(f'map-turn-{direction}', u8(MAP_DIRECTION) == direction and state() == (0x17, 2), {'cursor': cursor(), 'direction': u8(MAP_DIRECTION)})
shot('map-turn')
mouse('click', button='right')
check('map-turn-back', until(lambda: state() == (0x17, 0)), state())
weapon(3)
click_square(8, 10, wait=.5)
check('map-turn-fires', state()[0] != 0x17 and u8(MAP_DIRECTION) == 1, {'state': state(), 'direction': u8(MAP_DIRECTION)})
finish(0)
time.sleep(1)

unit_item(18, 6, ATTACK)
weapon(3)
check('map-aim', state() == (0x17, 5), state())
point_square(14, 8)
check('map-aim-follows', cursor() == (14, 8), cursor())
mouse('click')
check('map-aim-asks', until(lambda: state() == (0x17, 6)), state())
shot('map-aim')
mouse('click', button='right')
check('map-aim-back', until(lambda: state() == (0x17, 5)), state())

for name, at, kind, main in (('ground', (7, 6), GROUND, 0xE), ('change', (13, 10), CHANGE, 0xF)):
    unit_item(*at, kind)
    check(name + '-window', state() == (main, 0), state())
    for row in (1, 0):
        point(*answer(row))
        check(f'{name}-row-{row}', u8(ANSWER) == row, u8(ANSWER))
    mouse('click', button='right')
    check(name + '-back', until(lambda: state()[0] == 8), state())
home()

# The map menu's last items: 系统 (网格 and 声音, a bar 18 high) and 保存.
OPTIONS = 0x8015DDA8
click_square(16, 10)
click(*menu_row(5), wait=1.4)
check('settings-window', state() == (0x16, 6), state())
for row, bit in ((1, 1), (0, 2)):
    point(*answer(row))
    check(f'settings-row-{row}', u8(ANSWER) == row, u8(ANSWER))
    before = u8(OPTIONS)
    click(wait=.8)
    check(f'settings-switch-{row}', u8(OPTIONS) ^ before == bit, {'before': before, 'after': u8(OPTIONS)})
    click(wait=.8)
mouse('click', button='right')
check('settings-back', until(lambda: state() == (0x16, 0)), state())
click(*menu_row(7), wait=1.4)
check('save-window', state() == (0x16, 7), state())
point(*answer(1))
check('save-no-row', u8(ANSWER) == 1, u8(ANSWER))
click()
check('save-no', state() == (0x16, 0), state())
click(*menu_row(7), wait=1.4)
point(*answer(0))
click(wait=2.5)
check('saved-window', state() == (0x16, 8), state())
for row in (1, 0):
    point(*answer(row))
    check(f'saved-row-{row}', u8(ANSWER) == row, u8(ANSWER))
click()
check('saved-goes-on', until(lambda: state()[0] == 5), state())
home()

# The acceptance stage (mouse-acceptance.json): its opening's dialogue, every click a page
# (2026-12-18 Windows: a click, two reads, fell between the reader's looks at 120 Hz), the
# story choice by its row, then two battles ended by the right button and by Esc (both
# reached the game as a B, which the animation never reads): those two in the third stage.
image = s.run / 'mouse-acceptance-image.json'
image.write_text(json.dumps(compile_stage(json.loads((ROOT / 'config/recomp/mini-stages/mouse-acceptance.json').read_text()))))
s.client.call('mini_stage.load', path=str(image))


def reading():
    d = s.client.call('status')['dialogue']
    box = (d.get('boxes') or [{}])[0]
    return d, (box.get('text_id'), d.get('page_start'))


until(lambda: reading()[1][0] == 23320 and not reading()[0].get('pending'), 60)
mouse('move', x=640, y=300)
turns = []
for _ in range(12):
    until(lambda: reading()[0]['revealed_utf16'] >= reading()[0]['page_end'])
    time.sleep(.3)
    before = reading()[1]
    mouse('click')
    time.sleep(1.3)
    turns.append((before, reading()[1]))
    if s.client.call('status')['choice'].get('active'):
        break
check('dialogue-every-click', all(a != b for a, b in turns), turns)
CHOICE_WINDOW, CHOICE_BAR = OBJECTS + 0x21 * 0xC4, OBJECTS + 0x23 * 0xC4
choice = lambda: s.client.call('status')['choice']
until(lambda: choice().get('active'))
first = f32(CHOICE_BAR + 4) - 15 * choice()['cursor']
to_window = calibrate()
point(f32(CHOICE_WINDOW) + f32(CHOICE_WINDOW + 12) / 2, first + 15 + 7)
check('choice-hover', choice()['cursor'] == 1, choice())
click()
check('choice-click', not choice().get('active'), choice())
until(lambda: state() == (5, 0) and u8(PHASE) == 1 and u8(ROSTER + 11 * 0x14) != 0, 60)
time.sleep(6)
to_window = calibrate()
BATTLE_MODE = 0x8015DA02   # 2 while the animation plays


def press_ui(name):
    def find(node):
        if isinstance(node, dict):
            if node.get('id') == name:
                return node
            node = list(node.values())
        if isinstance(node, list):
            for child in node:
                found = find(child)
                if found:
                    return found
    x, y, w, h = find(s.client.call('ui.tree'))['frame']
    mouse('move', x=x + w / 2, y=y + h / 2)
    time.sleep(.4)
    mouse('click')


def attack(unit_at, to, foe, how):
    home()
    click_square(*unit_at, wait=1.4)
    if to:
        click(*menu_row(0), wait=1.3)
        click_square(*to)
        until(lambda: state()[0] == 0x3A, 15)
    kinds = [u8(0x80227258 + 4 * k) for k in range(u8(0x80172ED4))]
    click(*menu_row(kinds.index(ATTACK)), wait=1.3)
    click(150, 0x2D + 8, wait=1.2)
    click_square(*foe, wait=2.5)
    press_ui('battle-confirm')
    until(lambda: u8(BATTLE_MODE) == 2, 15)
    time.sleep(3)
    if how == 'right':
        click(160, 120, 'right', wait=0)
    else:
        s.client.call('keys', press='escape', hold_ms=80)
    sent = time.monotonic()
    until(lambda: u8(BATTLE_MODE) != 2, 60)
    check(f'battle-abort-{how}', time.monotonic() - sent < 6, round(time.monotonic() - sent, 1))
    check(f'battle-abort-{how}-map', until(lambda: state() == (5, 0) and u8(BATTLE_MODE) == 3, 30), state())



# The third stage.
load('mouse', 12)

click_square(6, 6, 'right')
check('right-on-empty', state()[0] == 5, state())
click_square(12, 9, 'right')
check('right-on-unit', state()[0] == 0xB, state())
shot('window')
mouse('wheel', amount=-1)
check('window-terrain', until(lambda: u8(STATE) == 9), state())
mouse('click', button='right')
check('window-closed', until(lambda: u8(STATE) == 5), state())

# ザンボット3 beside the enemy: 攻撃 and the list's second page.
click_square(12, 8)
check('menu', state()[0] == 8, state())
click(*menu_row(1))
check('weapons', state() == (0x17, 0) and u8(WEAPON_PAGES) == 1, {'state': state(), 'last page': u8(WEAPON_PAGES)})
click(312, 120)
check('weapon-page-2', u8(WEAPON_PAGE) == 1, {'page': u8(WEAPON_PAGE)})
click(8, 120)
check('weapon-page-1', u8(WEAPON_PAGE) == 0, {'page': u8(WEAPON_PAGE)})
home()

# 信頼 (8) for the third unit: the click takes the unit under the pointer.
second, third = unit(1)[0], unit(2)[0]
pilot = unit(0)[1]
write(pilot + 0xB, bytes([8, 0, 0, 0, 0, 0]))
write(pilot + 0x16, bytes([0, 200]))
for u in (second, third):
    write(u + 4, struct.pack('>H', 900))
click_square(8, 8)
click(*menu_row(2))
if state() == (0x19, 0):
    click(*menu_row(0, 0x2F, 0x28))
click(78, 192, wait=1.5)
check('spirit-pick', state() == (0x22, 0), state())
opened = cursor()
time.sleep(1)
check('spirit-pick-still', cursor() == opened, {'cursor': cursor(), 'opened': opened})
click_square(10, 8)
until(lambda: state()[0] in (5, 8, 0x19), 20)
hp = [struct.unpack('>H', mem(u + 4, 2))[0] for u in (second, third)]
check('spirit-target', hp[0] == 900 and hp[1] > 900, hp)
home()

# The battle animation ended by the right button (ザンボット3 on the foe beside it) and by Esc
# (ダンバイン moved up beside it).
attack((12, 8), None, (12, 9), 'right')
attack((10, 8), (11, 9), (12, 9), 'esc')
home()

# End the turn: いいえ goes back, はい ends it; then the mouse stays out of the enemy's phase.
click_square(6, 6)
click(*menu_row(0))
check('question', state() == (0x16, 1), state())
point(*answer(1))
check('answer-no', u8(ANSWER) == 1, u8(ANSWER))
shot('question')
mouse('click')
time.sleep(1)
check('no-goes-back', state() == (0x16, 0) and u8(PHASE) == 1, {'state': state(), 'phase': u8(PHASE)})
click(*menu_row(0))
point(*answer(0))
check('answer-yes', u8(ANSWER) == 0, u8(ANSWER))
mouse('click')
check('enemy-phase', until(lambda: u8(PHASE) == 2), u8(PHASE))
moved, waited, end = [], 0, time.monotonic() + 20
while time.monotonic() < end and u8(PHASE) == 2 and state()[0] in (5, 6, 0x39):
    before = cursor()
    x, y = to_window(4 + 60 * (waited % 2), 120)
    mouse('move', x=x, y=y)
    mouse('click')
    time.sleep(.2)
    waited += 1
    pointed = mstate()
    last = (pointed.get('last') or {}).get('scene')
    if state()[0] in (5, 6) and cursor() != before and last != 'map_wait':
        moved.append((before, cursor(), last))
check('enemy-phase-left-alone', not moved, {'reads': waited, 'moved': moved})

events, _ = s.events('mouse')
(s.run / 'mouse-events-copy.jsonl').write_text(''.join(json.dumps(e, ensure_ascii=False) + '\n' for e in events))
print('DONE', flush=True)
s.quit()
