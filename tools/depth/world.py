# SPDX-License-Identifier: GPL-3.0-or-later
"""A made-up game world, drawn for both eyes with the true distances. For test_depth.py"""
import math, numpy as np
try: import cupy as xp
except ImportError: xp = np
host = lambda a: a.get() if hasattr(a, 'get') else a
FOV = (-.785, .70, .73, -.87)              # left eye of a Quest 2: left, right, up, down. The right eye is the mirror image
FOVS = FOV, (-FOV[1], -FOV[0], FOV[2], FOV[3]); IPD = .063
def quat(yaw=0., pitch=0., roll=0.):
    y, p, r = (math.radians(v)/2 for v in (yaw, pitch, roll)); return mul(mul((0, math.sin(y), 0, math.cos(y)), (math.sin(p), 0, 0, math.cos(p))), (0, 0, math.sin(r), math.cos(r)))
def mul(a, b): (x, y, z, w), (X, Y, Z, W) = a, b; return (w*X+x*W+y*Z-z*Y, w*Y-x*Z+y*W+z*X, w*Z+x*Y-y*X+z*W, w*W-x*X-y*Y-z*Z)
def matrix(q): x, y, z, w = q; return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)], [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)], [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
def eyes(head=(0, 1.6, 0), look=(0, 0, 0)):
    """poses of both eyes: position, orientation"""
    q = quat(*look); m = matrix(q); return [[*(np.array(head)+m@[s*IPD/2, 0, 0]), *q] for s in (-1, 1)]
def rays(fov, w, h, sub=(0.5, .5)):
    """directions in the view, one for each pixel. z = -1, so distances along them are along the view axis"""
    l, r, u, d = np.tan(fov); x = l+(xp.arange(w, dtype='f4')+sub[0])/w*(r-l); y = u+(xp.arange(h, dtype='f4')+sub[1])/h*(d-u); return xp.stack([*xp.meshgrid(x, y), xp.full((h, w), -1, 'f4')], -1)
def noise(p, seed=0):
    """smooth 3D noise, 0 to 1"""
    i = xp.floor(p).astype('i4'); f = p-i; f = f*f*(3-2*f); out = 0
    for c in range(8):
        o = [(c >> k) & 1 for k in range(3)]; q = [i[..., k]+o[k] for k in range(3)]; n = (q[0]*374761393+q[1]*668265263+q[2]*1440662683+seed*974711).astype('u4'); n = (n ^ (n >> 13))*np.uint32(1274126177); n ^= n >> 16
        w = 1
        for k in range(3): w = w*(f[..., k] if o[k] else 1-f[..., k])
        out = out+w*(n & 0xffff)/65535
    return out
PATTERNS = dict(plain=lambda p, s: xp.full(p.shape[:-1], .5, 'f4'), rough=lambda p, s: .5*noise(p*9, s)+.3*noise(p*30, s+1)+.2*noise(p*90, s+2),
                soft=lambda p, s: .5+.12*(noise(p*3, s)-.5)+.05*(noise(p*25, s+1)-.5), tiles=lambda p, s: .35+.3*((xp.floor(p*2.5).sum(-1) % 2))+.1*noise(p*20, s), stripes=lambda p, s: .3+.4*(xp.sin(p[..., 0]*40) > 0))
class World:
    """things: (kind, numbers, colour, pattern). box: middle, size. ball: middle, radius. stick: from, to, radius. room: middle, size, seen from inside"""
    def __init__(s, things): s.things = things
    def hit(s, o, d):
        best = xp.full(d.shape[:-1], xp.inf, 'f4'); which = xp.full(d.shape[:-1], -1, 'i4')
        for n, (kind, v, *_) in enumerate(s.things):
            if kind in ('box', 'room'):
                c, z = (xp.asarray(a, 'f4') for a in v); i = 1/xp.where(xp.abs(d) < 1e-9, 1e-9, d); a = (c-z/2-o)*i; b = (c+z/2-o)*i; near = xp.minimum(a, b).max(-1); far = xp.maximum(a, b).min(-1); t = xp.where((near < far) & (far > 0), far if kind == 'room' else near, xp.inf)
            elif kind == 'ball': c, r = xp.asarray(v[0], 'f4'), v[1]; q = o-c; A = (d*d).sum(-1); B = (d*q).sum(-1); C = (q*q).sum()-r*r; D = B*B-A*C; t = xp.where(D > 0, (-B-xp.sqrt(xp.maximum(D, 0)))/A, xp.inf)
            else:
                a, b, r = xp.asarray(v[0], 'f4'), xp.asarray(v[1], 'f4'), v[2]; ba = b-a; oa = o-a; l = (d*d).sum(-1); baba = ba@ba; bard = d@ba; baoa = ba@oa; rdoa = d@oa; oaoa = oa@oa; A = baba*l-bard*bard; B = baba*rdoa-baoa*bard; C = baba*oaoa-baoa*baoa-r*r*baba; D = B*B-A*C; t = (-B-xp.sqrt(xp.maximum(D, 0)))/A; y = baoa+t*bard
                side = (D > 0) & (y > 0) & (y < baba); q = xp.where((y <= 0)[..., None], oa, o-b); B = (d*q).sum(-1); C = (q*q).sum(-1)-r*r; E = B*B-l*C; t = xp.where(side, t, xp.where(E > 0, (-B-xp.sqrt(xp.maximum(E, 0)))/l, xp.inf))
            new = (t > .05) & (t < best); best = xp.where(new, t, best); which = xp.where(new, n, which)
        return best, which
    def draw(s, pose, fov, w, h):
        """(picture as float 0 to 1 in sRGB steps, distance along the view axis)"""
        m = xp.asarray(matrix(pose[3:]), 'f4'); o = xp.asarray(pose[:3], 'f4'); total = 0
        for a in ((.25, .25), (.75, .25), (.25, .75), (.75, .75)):
            d = rays(fov, w, h, a)@m.T; t, n = s.hit(o, d); p = o+d*xp.where(xp.isfinite(t), t, 50)[..., None]; c = xp.full((h, w, 3), .5, 'f4')
            for i, (kind, v, colour, pattern) in enumerate(s.things):
                here = n == i
                if not here.any(): continue
                q = p[here]; k = PATTERNS[pattern](q, i)
                if kind in ('ball',): k = k*(.65+.35*(q[..., 1]-v[0][1])/v[1])
                elif kind == 'stick': k = k*(.8+.4*xp.clip((q[..., 1]-min(v[0][1], v[1][1]))/max(.1, abs(v[0][1]-v[1][1])), 0, 1)-.2)
                c[here] = xp.clip(k[..., None]*2*xp.asarray(colour, 'f4'), 0, 1)
            total = total+c*c
        t, _ = s.hit(o, rays(fov, w, h)@m.T); return xp.sqrt(total/4), t
def person(x, z, colours=((.2, .5, .25), (.35, .25, .5), (.8, .6, .5)), pattern='plain', h=1.65):
    a, b, c = colours; return [('stick', ((x-.09, .1, z), (x-.1, .8, z), .085), b, pattern), ('stick', ((x+.09, .1, z), (x+.1, .8, z), .085), b, pattern), ('stick', ((x, .85, z), (x, 1.3, z), .16), a, pattern), ('stick', ((x-.2, 1.35, z), (x-.42, 1., z+.12), .05), a, pattern), ('stick', ((x+.2, 1.35, z), (x+.45, 1.15, z+.2), .05), a, pattern), ('ball', ((x, h, z), .15), c, pattern)]
ROOM = [('room', ((0, 1.5, -1.5), (7, 3, 9)), (.55, .5, .42), 'soft'), ('box', ((-2.2, .45, -4), (1.4, .9, .8)), (.5, .3, .2), 'rough'), ('box', ((2.4, 1, -4.6), (1, 2, .5)), (.25, .35, .5), 'tiles'), ('ball', ((1.1, .5, -3.4), .5), (.7, .3, .2), 'rough')]
