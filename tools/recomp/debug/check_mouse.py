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

Screenshots and mouse-checks.json go to the run directory. Run it only with the user's
go-ahead: one run takes a few minutes and builds the host."""
import json
from pathlib import Path
import struct
import sys
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from recomp.debug.session import Session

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
while u8(MENU_INDEX) != 0:
    mouse('wheel', amount=1)
    time.sleep(.4)
mouse('click')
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

events, _ = s.events('mouse')
(s.run / 'mouse-events-copy.jsonl').write_text(''.join(json.dumps(e, ensure_ascii=False) + '\n' for e in events))
print('DONE', flush=True)
s.quit()
