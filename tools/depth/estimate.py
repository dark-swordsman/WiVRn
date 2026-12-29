# SPDX-License-Identifier: GPL-3.0-or-later
"""The estimate of the game's distance: made-up worlds with a true distance, and how much of a window is wrongly seen or wrongly hidden. For test_depth.py"""
import json, math, sys, numpy as np, cv2
T = sys.modules["__main__"] if hasattr(sys.modules["__main__"], "Scene") else None
from world import *
KEEP = None; TESTS = {}; W, H = 1832, 1920   # one eye at the size WiVRn asks for on a Quest 2
PLAIN = [('room', ((0, 1.5, -1.5), (7, 3, 9)), (.55, .5, .42), 'plain')]
HAND = [('ball', ((.05, 1.35, -.42), .045), (.8, .6, .5), 'plain'), ('stick', ((.05, 1.33, -.42), (.2, 1.05, -.2), .035), (.2, .5, .25), 'plain'), ('stick', ((.05, 1.38, -.43), (.05, 1.46, -.46), .009), (.8, .6, .5), 'plain')]
TABLE = [('box', ((0, 1.1, -1.1), (1.2, .06, .6)), (.5, .35, .2), 'rough'), ('box', ((.5, 1.3, -1.1), (.2, .35, .2)), (.2, .4, .7), 'plain')]
PAINTED = [('room', ((0, 1.5, -1.5), (7, 3, 9)), (.5, .5, .5), 'plain'), ('box', ((0, 1.5, -5.95), (2.5, 1.2, .05)), (.3, .4, .6), 'tiles'), ('box', ((-1.6, 1., -4.5), (.6, 2, .6)), (.7, .7, .65), 'plain'), *person(.1, -1.3), *person(-.9, -3.5)]
def measure(l, got, view=0):
    """percent of the window that is seen though something is in front of it; percent that is hidden though nothing is; and where it is wrong"""
    g, q = l; t = T.hit(q, g['views'][view]['pose'], FOVS[view], W, H); c, z = g['world'][view]; on = np.isfinite(t); behind = on & (z < t); front = on & ~behind; a = T.linear(c); b = np.array(q['colour'])
    shown = np.clip(((got[view][..., :3]-a)*(b-a)).sum(-1)/np.maximum(((b-a)**2).sum(-1), 1e-3), 0, 1); wrong = np.where(behind, shown, np.where(front, 1-shown, 0))
    return 100*float(wrong[behind].sum())/max(1, behind.sum()), 100*float(wrong[front].sum())/max(1, front.sum()), cv2.resize(wrong.astype('f4'), (W//4, H//4), interpolation=cv2.INTER_AREA)
def scene(**k): return T.Scene(W, H, overlays=True, game='estimate', **k)
def window(d): return dict(at=(0, 1.4, -d), size=(d*1.3, d), colour=(.95, .9, .05))
def keep(name, got):
    if KEEP: KEEP.mkdir(parents=True, exist_ok=True); im = got[0][..., :3]; cv2.imwrite(str(KEEP/f'{name}.jpg'), cv2.resize((np.where(im < .0031308, im*12.92, 1.055*np.maximum(im, 1e-6)**(1/2.4)-.055)*255).clip(0, 255).astype('u1')[..., ::-1], (W//2, H//2), interpolation=cv2.INTER_AREA))
def still(name, things, d, missed, wrong):
    def f():
        s = scene(); l = [s.game(World(things), eyes((0, 1.5, 0), (0, -5, 0))), s.quad(**window(d))]
        for i in range(4): s.frame(*l, save=i == 3)
        got = s.run()[3]; keep(name, got); m, w, _ = measure(l, got); text = f'window {d} m away: wrongly seen {m:.1f} % (at most {missed}), wrongly hidden {w:.1f} % (at most {wrong})'; assert m <= missed and w <= wrong, text; return text
    f.__doc__ = 'standing still: '+name; TESTS['estimate_'+name] = f
still('person', ROOM+person(.1, -1.3), 2., 2, 2); still('clothed', ROOM+person(-.2, -1.2, pattern='rough'), 2., 1.5, 1.5); still('far', ROOM+person(.3, -2.6)+person(-.5, -2.2, pattern='tiles'), 3.2, 30, 4)
still('behind', ROOM+person(.3, -3.), 1.2, 1, 1); still('hand', ROOM+HAND, 1.2, 1, 1.5); still('table', ROOM+TABLE, 1.8, 1.5, 1.5); still('plain_room', PLAIN+person(.1, -1.3), 2., 2, 10.4); still('painted', PAINTED, 2., 5, 8)
def moving(name, world, head, d, missed, wrong, flicker, n=12):
    def f():
        s = scene(); ls = []
        for i in range(n): ls.append([s.game(World(world(i)), eyes(*head(i))), s.quad(**window(d))]); s.frame(*ls[-1])
        got = s.run(); keep(name, got[-1]); r = [measure(l, g) for l, g in zip(ls, got)][3:]; m, w = max(x[0] for x in r), max(x[1] for x in r); part = T.hit(ls[-1][1], ls[-1][0]['views'][0]['pose'], FOVS[0], W, H); part = 100/np.isfinite(part).mean()
        jump = max(float(abs(a[2]-b[2]).mean())*part for a, b in zip(r, r[1:])); text = f'worst picture: wrongly seen {m:.1f} % (at most {missed}), wrongly hidden {w:.1f} % (at most {wrong}); changes from picture to picture {jump:.1f} % (at most {flicker})'
        assert m <= missed and w <= wrong and jump <= flicker, text; return text
    f.__doc__ = 'moving: '+name; TESTS['estimate_'+name] = f
moving('head_turns', lambda i: ROOM+person(.1, -1.3), lambda i: ((.004*i, 1.5, 0), (-10+1.5*i, -5, .3*i)), 2., 2, 2, 1.5)     # 108 degrees per second
moving('person_walks', lambda i: ROOM+person(-.3+.028*i, -1.3), lambda i: ((0, 1.5, 0), (0, -5, 0)), 2., 3, 2, 1.5)              # 2 m/s
def cost():
    """time on the graphics card for a picture of both eyes, with and without"""
    r = []
    for st in (dict(overlays=False), dict(overlays=True), dict(overlays=True, game='estimate')):
        s = T.Scene(W, H, **st); s.frame(s.game(World(ROOM+person(.1, -1.3)), eyes()), s.quad(**window(2.)), s.quad((.2, 1.5, -1.5), (.8, .5), (.1, .1, .9)), repeat=60, save=False); s.run(); r.append(s.report[0]['us']/1000)
    return f'as before {r[0]:.2f} ms, overlays {r[1]:.2f} ms, with the estimate {r[2]:.2f} ms'
TESTS['cost'] = cost
