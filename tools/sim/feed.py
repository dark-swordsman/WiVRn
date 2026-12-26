#!/usr/bin/env python3
"""The camera picture. Measures what the headset's camera feed is like in recordings, stored or simulated: feed.py <scan folder> ...
Only reads them. Numbers are for the left eye at half size, red channel (the app draws in blue only).
Camera: gives the made-up room the flaws of that feed, each with a switch of its own. See docs/simulated-headset.md"""
import json, os, pathlib, subprocess as sp, sys
import cv2, numpy as np
STEPS = (.01, .02, .04, .08, .16, .32, .5)            # detail sizes, in cycles per pixel at half size


def frames(folder, count=240, skip=100):
    """pictures, head positions and times. The number in each picture says which head position belongs to it"""
    import find, live; from core import W, H; folder = pathlib.Path(folder); w, h = W//2, H//2; rows = {}; fov = None
    for l in open(folder/'poses.txt'):
        if 'scanpose ' in l: r = np.array(l.split('scanpose ')[1].split(), float); rows[int(r[17])] = r
        elif 'scanfov ' in l: fov = [float(x) for x in l.split('scanfov ')[1].split()[:4]]
    strip = live.Strip(json.loads((find.HERE/'lens.json').read_text())['lens'], fov); size = 3*h*2*w; out = []; last = min(rows); k = 0; p = sp.Popen(['ffmpeg', '-v', 'quiet', '-i', folder/'video.h264', '-vf', f'scale={2*w}:{h}:flags=area,format=gbrp', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'], stdout=sp.PIPE)
    while len(out) < count and len(b := p.stdout.read(size)) == size:
        k += 1; G, B, R = np.frombuffer(b, 'u1').reshape(3, h, 2*w)
        n = strip.read(cv2.resize(B[:, :w], (w//2, h//2), interpolation=cv2.INTER_AREA), cv2.resize(R[:, :w], (w//2, h//2), interpolation=cv2.INTER_AREA))
        if k <= skip or n is None: continue
        q = last+((n-last) % 4096)
        if q in rows and q-last < 600: last = q; r = rows[q]; out.append((R[:, :w].copy(), (r[0]+r[1])/1e9, *(x[0] for x in live.rows_to_pose(r))))
    p.kill(); im, t, O, R = zip(*out); return np.stack(im), np.array(t), np.stack(O), np.stack(R)
def measure(folder):
    import find; from core import project, ray; L = [*json.loads((find.HERE/'lens.json').read_text())['lens'], 0]; im, t, O, R = frames(folder); dt = np.diff(t); speed = np.degrees(np.arccos(np.clip((np.einsum('nij,nij->n', R[1:], R[:-1])-1)/2, -1, 1)))/np.maximum(dt, .004)
    c = np.s_[180:660, 230:690]; yy, xx = np.mgrid[c]; f = im[:, c[0], c[1]].astype('f4'); rays = ray(L, xx*2+.5, yy*2+.5); high = lambda x, s=2: x-cv2.GaussianBlur(x, (0, 0), s)
    def flat(a): s = cv2.GaussianBlur(a, (0, 0), 3); return s, np.hypot(cv2.Sobel(s, cv2.CV_32F, 1, 0), cv2.Sobel(s, cv2.CV_32F, 0, 1)) < 8
    q = dict(name=pathlib.Path(folder).name, gap_ms=np.median(dt)*1000, brightness=np.percentile(f[::8], [1, 10, 50, 90, 99]), speed=np.percentile(speed, [10, 50, 90])); grain, like = {}, []
    for k in np.argsort(speed)[:16]+1:
        s, ok = flat(f[k]); g = high(f[k])
        for b in range(25, 225, 50):
            m = ok&(s >= b)&(s < b+50)
            if m.sum() > 1500: grain.setdefault(b+25, []).append(1.4826*np.median(np.abs(g[m]-np.median(g[m]))))
        like.append([np.corrcoef(g[:, :-n][ok[:, :-n]], g[:, n:][ok[:, :-n]])[0, 1] for n in (1, 2, 3)])
    q['grain'] = {b: float(np.mean(v)) for b, v in grain.items()}; q['grain_size'] = np.mean(like, 0); same = []
    for k in range(1, len(f)):
        u, v = project(np, L, rays@(R[k-1].T@R[k]).T); before = cv2.remap(im[k-1].astype('f4'), ((u-.5)/2).astype('f4'), ((v-.5)/2).astype('f4'), cv2.INTER_CUBIC); a, b = high(f[k]), high(before); m = flat(f[k])[1]; same.append(np.corrcoef(a[m], b[m])[0, 1])
    q['same_grain'] = np.percentile(same, [10, 50, 90]); fy, fx = np.meshgrid(np.fft.fftfreq(480), np.fft.fftfreq(460), indexing='ij'); r = np.hypot(fy, fx); win = np.outer(np.hanning(480), np.hanning(460))
    def spectrum(ks): p = np.mean([np.abs(np.fft.fft2(high(f[k], 20)*win))**2 for k in ks], 0); v = 10*np.log10([p[(r >= a)&(r < b)].mean() for a, b in zip(STEPS, STEPS[1:])]); return v-v[0]
    order = np.argsort(speed)+1; q['detail_calm'], q['detail_fast'] = spectrum(order[:12]), spectrum(order[-12:]); q['fast'] = speed[order[-12:]-1].mean()
    row = np.abs(np.diff(f[order[:12]], axis=2)).mean((0, 1)); at = (np.arange(len(row))+231) % 8 == 0; q['blocks'] = row[at].mean()/row[~at].mean(); return q       # edges of the encoder's 16 pixel blocks


# clean: nothing. real: set so that measure() gives about the same as for the recordings of 2026-12-25; jitter and warp can't be measured
# there one by one, together they are set to the misfit of recognised details. bad: a dim room, and quick turns of the head.
FLAWS = dict(tone=1, plain=1, blur=1, noise=1, repeats=1, compression=1, jitter=1, warp=1, motion=1, dim=0, fast=0)
def flaws(spec):
    """'real', 'bad', 'clean', and changes to them: 'clean+noise', 'real-warp'"""
    import re; base, *change = re.split(r'(?=[+-])', spec); on = {'clean': set(), 'real': {k for k, v in FLAWS.items() if v}, 'bad': set(FLAWS)}[base]
    for c in change:
        if c[1:] not in FLAWS: raise ValueError(f'no such flaw: {c[1:]}. There are: {", ".join(FLAWS)}')
        on = on | {c[1:]} if c[0] == '+' else on-{c[1:]}
    return on
TURN = [None]
class Camera:
    RATE = 30; GRAIN = 1.35, .95; GRAIN_SIZE = 1.35; OPTICS = .75; EXPOSURE = .0045; TONE = .10, 1.30, 1.6; JITTER = .0024; WARP = .0026      # grain: at black and at white, in levels of 255; sizes in pixels at half size; warp in radians
    def __init__(s, room, rays, lens, spec='clean', seed=1):
        from cupyx.scipy.ndimage import gaussian_filter, map_coordinates; s.blur, s.sample = gaussian_filter, map_coordinates
        s.room, s.rays, s.lens, s.on, s.seed = room, rays, lens, flaws(spec), seed; s.cp = cp = room.cp; s.number = -1; s.kept = {}; s.still = {}; s.h, s.w = rays[0].shape[:2]; room.texture = .1 if 'plain' in s.on else 1; r = np.random.default_rng(seed); s.waves = r.uniform(-1, 1, (6, 2)), r.uniform(1.5, 4, (6, 3))*r.choice([-1, 1], (6, 3)), r.uniform(0, 6.3, (6, 2)), r.uniform(.3, 1.2, 6)
        if 'noise' in s.on: z = s.GRAIN_SIZE; y, x = cp.mgrid[:s.h+64, :s.w+64]/z; cp.random.seed(seed); s.grain = cp.stack([s.sample(cp.random.standard_normal((int(s.h/z)+60, int(s.w/z)+60), 'f4'), cp.stack([y, x]), order=1)*1.35 for _ in range(12)]).astype('f4')      # prepared, because making it takes long
    def bend(s, e, t):
        """passthrough is put together from two cameras elsewhere on the headset, so it is never quite right: directions off by a fraction of a degree, slowly changing"""
        cp = s.cp; d = s.rays[e]
        if 'warp' not in s.on: return d
        amount, freq, phase, slow = s.waves
        if e not in s.still: x = cp.stack([d@cp.asarray(f, 'f4') for f in freq]); s.still[e] = cp.concatenate([cp.sin(x), cp.cos(x)]).reshape(12, -1)
        w = np.array([amount[:, c]*g(t*slow+phase[:, c]) for c in (0, 1) for g in (np.cos, np.sin)]).reshape(2, 12); q = (cp.asarray(w, 'f4')@s.still[e]).reshape(2, *d.shape[:2]); return d+s.WARP*cp.stack([q[0], q[1], 0*q[0]], -1)
    def turned(s, e, im, was, now):
        """a picture taken with the head turned one way, as seen with the head turned another way"""
        import cupy; f, cx, cy, k1, k2 = map(float, s.lens); out = cupy.empty_like(im)
        if TURN[0] is None: TURN[0] = cupy.ElementwiseKernel('raw T d, raw T im, raw T M, int32 h, int32 w, T f, T cx, T cy, T k1, T k2', 'raw T out', """
            T q[3]; for (int c = 0; c < 3; c++) q[c] = d[3*i]*M[c]+d[3*i+1]*M[3+c]+d[3*i+2]*M[6+c];
            T r = hypotf(q[0], q[1])+1e-9f, a = atan2f(r, -q[2]), s = 1000*f*a*(1+k1*a*a+k2*a*a*a*a)/r;
            T x = fminf(fmaxf((s*q[0]+916+cx-.5f)/2, 0), w-1.01f), y = fminf(fmaxf((-s*q[1]+960+cy-.5f)/2, 0), h-1.01f); int j = x, k = y; x -= j; y -= k; k = k*w+j;
            out[i] = (im[k]*(1-x)+im[k+1]*x)*(1-y)+(im[k+w]*(1-x)+im[k+w+1]*x)*y;""", 'sim_turn')
        TURN[0](s.rays[e].ravel(), im.ravel(), cupy.asarray(now.T@was, 'f4').ravel(), s.h, s.w, *map(np.float32, (f, 100*cx*(1-2*e), 100*cy, k1, k2)), out.ravel(), size=im.size); return out
    def __call__(s, e, t, pose):
        """grey picture (0..1) of the room for one eye at time t. pose(t): position and rotation matrix"""
        cp, on = s.cp, s.on; k = int(t*s.RATE) if 'repeats' in on else None; last = s.kept.get(e); at, m = pose(t)
        if last and k is not None and last[0] == k: return s.turned(e, last[1], last[2], m)      # no new picture from the camera: the last one, turned to where the head looks now
        r = np.random.default_rng([s.seed, int(t*1000) if k is None else k]); late = r.normal(0, s.JITTER) if 'jitter' in on else 0; o, n = pose(t+late); g = (s.room.draw(o, s.bend(e, t)@cp.asarray(n.T, 'f4'))[0]@cp.asarray([.3, .59, .11], 'f4')).astype('f4')
        if 'blur' in on:                                                       # the picture is taken while the head turns
            open_ = s.EXPOSURE*(2.5 if 'dim' in on else 1); steps = np.linspace(-.5, .5, 9 if 'fast' in on else 5)*open_; g = sum(s.turned(e, g, n, pose(t+late+u)[1]) for u in steps)/len(steps); g = s.blur(g, s.OPTICS)
        if 'tone' in on: a, b, y = s.TONE; g = a+b*cp.maximum(g, 0)**y
        if 'dim' in on: g = .06+.38*g
        if 'noise' in on: j, a, b = r.integers(12), *r.integers(64, size=2); black, white = s.GRAIN; g = g+s.grain[(j+6*e) % 12, a:a+s.h, b:b+s.w]*(black+(white-black)*cp.clip(g, 0, 1))/255*(3 if 'dim' in on else 1)
        g = cp.clip(g, 0, 1).astype('f4'); s.kept[e] = k, g, m; return g
def show(q): return ' | '.join(f'{k} '+(' '.join(f'{x:.2f}' if abs(x) < 10 else f'{x:.0f}' for x in v) if isinstance(v, np.ndarray) else ' '.join(f'{b}:{x:.2f}' for b, x in v.items()) if isinstance(v, dict) else v if isinstance(v, str) else f'{v:.2f}') for k, v in q.items())
if __name__ == '__main__':
    import room; sys.path.append(str(room.SCANNER)); sys.dont_write_bytecode = True
    for d in sys.argv[1:]: print(show(measure(d)), flush=True)
