#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of the layers that hide each other by distance: the server's own code against an independent calculation. No headset, no game, nothing real is touched.
Usage: test_depth.py [NAMES]      -k FOLDER keeps pictures there. Needs numpy, opencv, and cupy to be quick; build with ./build-depth.sh squash. -j 4 takes about a minute"""
import argparse, json, math, pathlib, subprocess as sp, sys, tempfile, numpy as np
from world import *
ROOT = pathlib.Path(__file__).resolve().parents[2]; ALPHA, UNPREMULTIPLIED = 2, 4
class Scene:
    def __init__(s, w=916, h=960, **settings):
        s.t = tempfile.TemporaryDirectory(); s.dir = pathlib.Path(s.t.name); s.w, s.h, s.frames, s.n = w, h, [], 0; s.settings = s.dir/'layer-depth.json'
        if settings: s.settings.write_text(json.dumps(settings))
    def file(s, a): s.n += 1; n = f'{s.n}.raw'; (s.dir/n).write_bytes(np.ascontiguousarray(a).tobytes()); return dict(file=n, size=[a.shape[1], a.shape[0]])
    def picture(s, rgb): rgb = host(rgb); return s.file(np.dstack([np.clip(rgb*255+.5, 0, 255), np.full(rgb.shape[:2], 255)]).astype('u1'))
    def game(s, world, poses, send=None, rgb=None):
        """send: (near, far) sends the true distances along. Returns the layer and what it shows"""
        r = [world.draw(p, f, s.w, s.h) for p, f in zip(poses, FOVS)]; v = []
        for (c, z), p, f in zip(r, poses, FOVS):
            d = dict(s.picture(c), pose=[float(x) for x in p], fov=f)
            if send: near, far = send; a, b = 1/near, 1/far; d['distance'] = dict(s.file(host((1/z-a)/(b-a)).astype('f4')), near=near if math.isfinite(near) else None, far=far if math.isfinite(far) else None)
            v.append(d)
        return dict(kind='game', views=v, world=[(host(c), host(z)) for c, z in r])
    def flat(s, colour, alpha=1., size=(64, 64)): a = np.zeros((*size, 4), 'u1'); a[...] = [round(255*srgb(c*alpha)) for c in colour]+[round(255*alpha)]; return s.file(a)
    def quad(s, at, size, colour, look=(0, 0, 0), alpha=1., **k): return dict(s.flat(colour, alpha), kind='quad', pose=[*map(float, at), *quat(*look)], width=size[0], height=size[1], flags=ALPHA, colour=colour, a=alpha, **k)
    def curved(s, at, radius, angle, aspect, colour, look=(0, 0, 0), alpha=1., **k): return dict(s.flat(colour, alpha), kind='cylinder', pose=[*map(float, at), *quat(*look)], radius=radius, angle=angle, aspect=aspect, flags=ALPHA, colour=colour, a=alpha, **k)
    def frame(s, *layers, **k): s.frames.append(dict(layers=layers, **k))
    def run(s):
        """pictures of all frames: (view, y, x, rgba), linear"""
        f = [dict(f, layers=[{k: v for k, v in l.items() if k not in ('world', 'colour', 'a')} for l in f['layers']]) for f in s.frames]; (s.dir/'scene.json').write_text(json.dumps(dict(dir=str(s.dir), settings=str(s.settings), output=[s.w, s.h], frames=f)))
        r = sp.run([ROOT/'build-server/server/squash', s.dir/'scene.json'], capture_output=True, text=True); s.log = r.stderr
        if r.returncode: raise AssertionError(r.stderr[-1500:])
        s.report = json.loads(r.stdout.splitlines()[-1]); bad = [l for l in r.stderr.splitlines() if 'VUID' in l or 'ERROR' in l]; assert not bad, bad[:3]
        return [linear(np.fromfile(s.dir/f'out{i}.raw', 'u1').reshape(2, s.h, s.w, 4)/255) if x.get('save', True) else None for i, x in enumerate(s.frames)]
def srgb(v): return 12.92*v if v < .0031308 else 1.055*v**(1/2.4)-.055
def linear(a): a = a.astype('f4').copy(); c = a[..., :3]; a[..., :3] = np.where(c <= .04045, c/12.92, ((c+.055)/1.055)**2.4); return a
def hit(l, pose, fov, w, h):
    """where the rays of a view meet a layer: distance along the view axis, inf where they don't"""
    d = host(rays(fov, w, h)).astype('f8'); m = matrix(l['pose'][3:]).T@matrix(pose[3:]); o = matrix(l['pose'][3:]).T@(np.array(pose[:3])-l['pose'][:3]); d = d@m.T
    if l['kind'] == 'quad':
        with np.errstate(all='ignore'): t = np.where(d[..., 2] < 0, -o[2]/d[..., 2], np.inf); p = o+d*t[..., None]; return np.where((t > 0) & (abs(p[..., 0]) < l['width']/2) & (abs(p[..., 1]) < l['height']/2), t, np.inf)
    A = d[..., 0]**2+d[..., 2]**2; B = d[..., 0]*o[0]+d[..., 2]*o[2]; C = o[0]**2+o[2]**2-l['radius']**2; t = (-B+np.sqrt(np.maximum(B*B-A*C, 0)))/A; p = o+d*t[..., None]; high = l['radius']*l['angle']/l['aspect']
    return np.where((t > 0) & (abs(np.arctan2(p[..., 0], -p[..., 2])) < l['angle']/2) & (abs(p[..., 1]) < high/2), t, np.inf)
def expect(s, layers, overlays=True, game=True, tolerance=.01, view=0):
    """what must be seen: (picture, how near to an edge a pixel is, which layer is in front). Everything is sorted, then painted from far to near"""
    g = layers[0]; pose, fov = g['views'][view]['pose'], g['views'][view]['fov']; c, z = g['world'][view]; out = np.dstack([linear(c), np.ones(z.shape)]); t = [hit(l, pose, fov, s.w, s.h) for l in layers[1:]]; edge = np.zeros(z.shape, bool); long = np.linalg.norm(host(rays(fov, s.w, s.h)), axis=-1)
    marks = [round(-l.get('bias', 0)*1e4) for l in layers[1:]]; key = [np.where(m == 2, 0, v*long) if overlays else np.where(np.isfinite(v), 0, np.inf) for v, m in zip(t, marks)]
    order = [i for i in range(len(t))]; below = np.zeros((len(t), *z.shape), int)
    for i in order:
        for j in order:
            if i != j: below[i] += np.isfinite(t[i]) & np.isfinite(t[j]) & ((key[j]-key[i] > tolerance) | ((abs(key[j]-key[i]) <= tolerance) & (j < i)))
    for rank in range(len(t)):
        for i in order:
            a = layers[1+i]['a']; here = np.isfinite(t[i]) & (below[i] == rank) & ~(game & (marks[i] == 0) & (z < t[i])); out[here] = out[here]*(1-a)+np.array([*(np.array(layers[1+i]['colour'])*a), a])
    near = [np.isfinite(v) for v in t]+[z < v for v in t]+[key[i] < key[j]-tolerance for i in order for j in order if i != j]
    for v in near: v = v.astype('u1'); edge |= cv2.dilate(v, np.ones((5, 5))) != cv2.erode(v, np.ones((5, 5)))
    return out, edge
def equal(s, got, layers, off=.02, view=(0, 1), **k):
    for v in view:
        want, edge = expect(s, layers, view=v, **k); d = abs(got[v][..., :3]-want[..., :3]).max(-1); bad = (d > off) & ~edge; assert bad.mean() < 2e-4, f'view {v}: {100*bad.mean():.2f} % of the picture is wrong, by {d[bad].mean():.2f}'
import cv2
RED, GREEN, BLUE = (.8, .05, .05), (.05, .7, .1), (.1, .1, .9); W = World(ROOM); STAND = eyes()
TESTS = {}
def test(f): TESTS[f.__name__] = f; return f
def windows(s): return [s.quad((0, 1.6, -1), (.5, .4), RED), s.quad((.15, 1.7, -2), (1.2, .9), GREEN), s.quad((-.1, 1.5, -1.5), (.7, .7), BLUE, (20, 0, 0))]
@test
def off_is_as_before():
    """without the file, and with everything off, Monado's own shader runs: the order of the programs counts"""
    for settings in ({}, dict(overlays=False, game='off')): s = Scene(**settings); l = [s.game(W, STAND), *windows(s)]; s.frame(*l); equal(s, s.run()[0], l, overlays=False, game=False)
@test
def nearer_in_front():
    """whatever the order they are sent in"""
    import itertools
    s = Scene(overlays=True); g = s.game(W, STAND); w = windows(s); o = [[g, *p] for p in itertools.permutations(w)]; [s.frame(*l) for l in o]
    for got, l in zip(s.run(), o): equal(s, got, l, game=False)
@test
def crossing():
    """windows that go through each other, one of them curved, looked at from the side with a tilted head"""
    p = eyes((.3, 1.5, .2), (12, -5, 15)); s = Scene(overlays=True); l = [s.game(W, p), s.quad((0, 1.6, -1.4), (1.4, .5), RED, (35, 0, 0)), s.quad((0, 1.6, -1.4), (1.4, .4), GREEN, (-35, 0, 10)), s.curved((0, 1.4, -.4), 1., 1.4, 2.5, BLUE, (0, -10, 0))]; s.frame(*l); equal(s, s.run()[0], l, game=False)
@test
def see_through():
    """half transparent windows show what is behind them, in the right order"""
    s = Scene(overlays=True); l = [s.game(W, STAND), s.quad((0, 1.6, -1), (.5, .4), RED, alpha=.4), s.quad((.15, 1.7, -2), (1.2, .9), GREEN, alpha=.6), s.quad((-.1, 1.5, -1.5), (.7, .7), BLUE, alpha=.5)]; s.frame(*l); equal(s, s.run()[0], l, game=False)
@test
def close_together():
    """less than 1 cm apart, the order of the programs counts, as for a pointer's dot on a window"""
    s = Scene(overlays=True); l = [s.game(W, STAND), s.quad((0, 1.6, -1.496), (.8, .6), RED), s.quad((0, 1.6, -1.5), (.1, .1), GREEN), s.quad((0, 1.9, -1.53), (.3, .3), BLUE)]; s.frame(*l); equal(s, s.run()[0], l, game=False)
@test
def many():
    """more windows behind each other than the shader keeps in mind"""
    r = np.random.default_rng(1); s = Scene(overlays=True); l = [s.game(W, STAND)]+[s.quad((r.uniform(-.2, .2), 1.6+r.uniform(-.2, .2), -.8-.1*i), (.6, .5), tuple(r.uniform(.05, .9, 3))) for i in range(20)]; s.frame(*l); equal(s, s.run()[0], l, game=False)
@test
def always_in_front():
    """windows WayVR marks"""
    s = Scene(overlays=True, game='exact'); w = World(ROOM+person(.1, -1.2)); l = [s.game(w, STAND, (.1, math.inf)), s.quad((0, 1.3, -2), (1, .5), RED, bias=-2e-4), s.quad((0, 1.5, -1.6), (1, .5), GREEN, bias=-1e-4), s.quad((0, 1.7, -1.5), (1, .5), BLUE, bias=-0.)]; s.frame(*l); equal(s, s.run()[0], l)
@test
def game_sends_distance():
    """as programs do it: normal, turned round, and turned round without an end"""
    w = World(ROOM+person(.1, -1.2)+person(-.7, -2.5))
    for near, far in ((.1, 50), (50, .1), (math.inf, .1)):
        s = Scene(overlays=True, game='exact'); l = [s.game(w, STAND, (near, far)), s.quad((0, 1.4, -1.5), (1.2, .8), RED), s.quad((-.6, 1.3, -3), (1., .8), GREEN), s.quad((.2, 1., -1), (.3, .3), BLUE)]; s.frame(*l); equal(s, s.run()[0], l)
@test
def exact_only():
    """without a distance from the game, "exact" shows all windows"""
    s = Scene(overlays=True, game='exact'); l = [s.game(World(ROOM+person(.1, -1.2)), STAND), *windows(s)]; s.frame(*l); equal(s, s.run()[0], l, game=False)
@test
def broken_file():
    """a file with a mistake changes nothing"""
    s = Scene(); s.settings.write_text('{"overlays": tru'); l = [s.game(W, STAND), *windows(s)]; s.frame(*l); equal(s, s.run()[0], l, overlays=False, game=False); assert 'layer-depth.json' in s.log, s.log
if __name__ == '__main__':
    import estimate
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); a.add_argument('names', nargs='*'); a.add_argument('-k', '--keep', type=pathlib.Path); a.add_argument('-j', type=int, default=1, help='tests at the same time'); o = a.parse_args(); estimate.KEEP = o.keep; TESTS.update(estimate.TESTS); wrong = 0
    todo = [n for n in TESTS if not o.names or n in o.names or any(n.startswith(x.rstrip('*')) for x in o.names if x.endswith('*'))]
    for x in o.names:
        if not any(n == x or x.endswith('*') and n.startswith(x[:-1]) for n in TESTS): a.error(f'no test {x!r}. There are: {" ".join(TESTS)}')
    if o.j > 1:
        from concurrent.futures import ThreadPoolExecutor
        def one(n): r = sp.run([sys.executable, __file__, n, *(['-k', o.keep] if o.keep else [])], capture_output=True, text=True); print(r.stdout or f'FAIL {n} {r.stderr[-800:]}', end='', flush=True); return r.returncode
        with ThreadPoolExecutor(o.j) as e: wrong = sum(map(bool, e.map(one, [n for n in todo if n != 'cost'])))
        todo = [n for n in todo if n == 'cost']    # needs the graphics card for itself
    for n in todo:
        try: r = TESTS[n](); print('ok  ', n, r or '', flush=True)
        except AssertionError as e: wrong += 1; print('FAIL', n, e, flush=True)
    print('ALL OK' if not wrong else f'{wrong} FAILED') if len(o.names) != 1 or o.j > 1 else None; sys.exit(bool(wrong))
