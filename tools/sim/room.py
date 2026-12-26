"""A made-up room around the simulated headset, and the headset's connection to the PC, for running the real scanner (room-scan)
against the app. Room: walls, furniture and a piano, drawn on the graphics card. Screen: what the headset would send as a screen
recording, with the lens distortion the scanner expects. Pc: a private copy of room-scan with a stand-in for adb.
Replay: a stored recording of a real headset, sent to the scanner again at the speed it was made. Only reads it.
As a command (used by the stand-in for adb): room.py screen | logcat | replay <recording>"""
import json, math, os, pathlib, re, shutil, socket, subprocess as sp, sys, threading, time
RUN = pathlib.Path(os.environ.get('SIM_RUN', '.')); LENS = [1.1847, -.0124, -.3825, -.0099, -.1071]      # of a Quest 2, only used if room-scan has no lens.json
SCANNER = pathlib.Path(os.environ.get('ROOM_SCAN', pathlib.Path.home()/'Projects/room-scan')); W, H = 1832, 1920


def screen():
    c = socket.socket(socket.AF_UNIX); c.connect(str(RUN/'runtime/screen')); out = sys.stdout.buffer
    while b := c.recv(1 << 18): out.write(b); out.flush()
def logcat(*args):
    """the app's log in the form of adb logcat, new lines only. -d -T <time>: the lines since then, and no more"""
    if '-d' in args:
        since = args[args.index('-T')+1]
        for l in open(RUN/'app.log'): t, _, l = l.rstrip('\n').partition(' '); t = float(t); t = f'{time.strftime("%m-%d %H:%M:%S", time.localtime(t))}.{int(t%1*1000):03d}'; t >= since and print(t, l)
        return
    print('--------- beginning of main', flush=True); f = open(RUN/'app.log'); f.seek(0, 2); part = ''; pid = 0
    while True:
        part += f.readline()
        if not part.endswith('\n'): time.sleep(.003); continue
        try: pid = (RUN/'pid').read_text().strip()       # another one after the app was started again
        except OSError: pass
        t, _, l = part.rstrip('\n').partition(' '); part = ''; l = re.sub(r'^\[[^]]*\] \[WiVRn\] \[(\w+)\] ', '', l); t = float(t)
        print(f'{time.strftime("%m-%d %H:%M:%S", time.localtime(t))}.{int(t%1*1000):03d}  {pid}  {pid} I WiVRn : {l}', flush=True)
def stored(folder):
    """log lines of a recording, with their times in seconds from the first head position"""
    out = []; first = None
    for l in open(pathlib.Path(folder)/'poses.txt'):
        if 'scanpose ' in l: v = l.split('scanpose ')[1].split(); t = (int(v[0])+int(v[1]))/1e9; first = first or t; out.append((t-first, l))
        elif 'scanrec st' in l or 'scanfov' in l: out.append((out[-1][0] if out else 0., l))
    return out
def replay(folder):
    """its video, at the speed it was made"""
    f = pathlib.Path(folder)/'video.h264'; size = f.stat().st_size; length = stored(folder)[-1][0]; sent = 0; T = time.time(); f = open(f, 'rb')
    while b := f.read(min(1 << 16, int(size*(time.time()-T+.05)/length)-sent)) if sent < size else b'': sent += len(b); sys.stdout.buffer.write(b); sys.stdout.flush(); time.sleep(.01)
if __name__ == '__main__' and sys.argv[1:2] in (['screen'], ['logcat'], ['replay']):
    try: globals()[sys.argv[1]](*sys.argv[2:])
    except (BrokenPipeError, KeyboardInterrupt, OSError): pass
    sys.exit()

import cv2, numpy as np
from headset import OUT, rotate


def matrix(q): x, y, z, w = q; return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)], [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)], [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
def turn(a): c, s = math.cos(a), math.sin(a); return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
def pattern(seed, n=2048):
    """a surface with enough detail to recognise: 4 x 4 m, 2 mm steps, brightness around 1"""
    r = np.random.default_rng(seed); a = np.ones((n, n), 'f4')
    for size, strength in ((6, .10), (14, .10), (40, .12), (120, .12)): k = n//size+2; a *= 1+strength*cv2.resize(r.uniform(-1, 1, (k, k)).astype('f4'), (n, n), interpolation=cv2.INTER_CUBIC)
    for _ in range(420):
        x, y = r.integers(0, n, 2); s = int(r.integers(5, 26)); v = float(r.uniform(.45, 1.5)); k = r.integers(3)
        if k == 0: cv2.circle(a, (int(x), int(y)), s//2+2, v, -1, cv2.LINE_AA)
        elif k == 1: cv2.fillPoly(a, [cv2.boxPoints(((float(x), float(y)), (s*1.6, s*.8), float(r.uniform(0, 90)))).astype(int)], v, cv2.LINE_AA)
        else: cv2.line(a, (int(x), int(y)), (int(x+r.integers(-60, 60)), int(y+r.integers(-60, 60))), v, int(r.integers(2, 5)), cv2.LINE_AA)
    return cv2.GaussianBlur(a, (0, 0), .8)


def patterns():
    """six of them, kept in build-sim: drawing them takes longer than everything else at the start"""
    f = OUT/'patterns.npy'
    if not f.exists() or f.stat().st_mtime < pathlib.Path(__file__).stat().st_mtime: t = f.with_name(f'patterns.{os.getpid()}-{time.time_ns()}.npy'); np.save(t, np.stack([pattern(i) for i in range(6)])); t.replace(f)
    return np.load(f)

def RAYS(k=[]):
    """follows each direction to the nearest box or wall, and colours it"""
    import cupy
    if not k: k.append(cupy.ElementwiseKernel('raw T dirs, raw T eye, raw T M, raw T size, int32 count, raw T C, raw T Hs, raw T B, raw T col, raw T tex, T strength, int32 first, int32 keys', 'raw T out', """
        T d[3], p[3], L[3], best = 1e9f; int axis = 1, which = -1;
        for (int c = 0; c < 3; c++) { d[c] = dirs[3*i]*M[c]+dirs[3*i+1]*M[3+c]+dirs[3*i+2]*M[6+c]; if (fabsf(d[c]) < 1e-6f) d[c] = 1e-6f; }
        for (int c = 0; c < 3; c++) { T t = (size[(d[c] > 0)*3+c]-eye[c])/d[c]; if (t < best) { best = t; axis = c; } }
        for (int b = 0; b < count; b++) {
            T near = -1e9f, far = 1e9f; int ax = 0;
            for (int r = 0; r < 3 && near < far; r++) {
                T o = 0, q = 0; for (int c = 0; c < 3; c++) { T m = B[9*b+3*r+c]; o += m*(eye[c]-C[3*b+c]); q += m*d[c]; }
                if (fabsf(q) < 1e-6f) q = 1e-6f;
                T h = Hs[3*b+r], t0 = (-h-o)/q, t1 = (h-o)/q; if (t0 > t1) { T x = t0; t0 = t1; t1 = x; }
                if (t0 > near) { near = t0; ax = r; }
                if (t1 < far) far = t1;
            }
            if (near < far && near > .02f && near < best) { best = near; axis = ax; which = b; }
        }
        T light[3], turned[3], lit2 = 0; const T lamp[3] = {.4f, 2.3f, .4f};
        for (int c = 0; c < 3; c++) { p[c] = eye[c]+best*d[c]; light[c] = lamp[c]-p[c]; lit2 += light[c]*light[c]; }
        for (int r = 0; r < 3; r++) { if (which < 0) { L[r] = p[r]; turned[r] = light[r]; } else { L[r] = turned[r] = 0; for (int c = 0; c < 3; c++) { T m = B[9*which+3*r+c]; L[r] += m*(p[c]-C[3*which+c]); turned[r] += m*light[c]; } } }
        T u = axis == 0 ? L[2] : L[0], v = axis == 1 ? L[2] : L[1]; int k = which < 0 ? 0 : which, side = d[axis] > 0, face = which < 0 ? axis*2+side : (k*7+axis*3+side) % 6;
        T g = 1; if (!(which >= first && which < first+keys)) {
            T x = fabsf(fmodf((u+face*.37f+k*.61f+40)*500, 4092)-2046), y = fabsf(fmodf((v+k*.43f+42)*500, 4092)-2046); int xi = x, yi = y; x -= xi; y -= yi; long a = ((long)face*2048+yi)*2048+xi; g = (tex[a]*(1-x)+tex[a+1]*x)*(1-y)+(tex[a+2048]*(1-x)+tex[a+2049]*x)*y; g = 1+(g-1)*strength; }
        const T walls[6][3] = {{.72f, .70f, .64f}, {.72f, .70f, .64f}, {.50f, .38f, .27f}, {.85f, .85f, .83f}, {.62f, .68f, .70f}, {.72f, .70f, .64f}};
        T e[3]; for (int c = 0; c < 3; c++) e[c] = fminf(p[c]-size[c], size[3+c]-p[c]);
        T mid = fmaxf(fminf(e[0], e[1]), fminf(fmaxf(e[0], e[1]), e[2])), facing = fabsf(turned[axis])/sqrtf(lit2), shade = (.42f+.75f*facing/(1+.12f*lit2))*(.72f+.28f*fminf(1, fmaxf(mid, 0)/.35f));
        for (int c = 0; c < 3; c++) out[4*i+c] = fminf(1, fmaxf(0, (which < 0 ? walls[face][c] : col[3*which+c])*g*shade));
        out[4*i+3] = best;""", 'sim_rays'))
    run = k[0]; return lambda n, d, *a: run(d.ravel(), *[x.ravel() if hasattr(x, 'ravel') and getattr(x, 'ndim', 0) else x for x in a[:-1]], a[-1].ravel(), size=n)


class Room:
    """x to the right, z backwards, y up, floor at 0. The piano stands where `piano` says: the same numbers as the app's box"""
    def __init__(s, piano, yaw=0., shift=(0, 0, 0), note=None):
        import cupy; s.note = note; s.texture = 1; s.cp = cp = cupy; s.piano = piano; s.place(yaw, shift); p = piano; px = lambda x, y, z: turn(p['yaw'])@[x, y, z]+[p['x'], p['y'], p['z']]; w, d = p['width'], p['depth']; dark, wood, white = (.10, .09, .10), (.50, .33, .20), (.86, .85, .80)
        B = [(px(0, -.05, -d/2), (w, .10, d), p['yaw'], dark), (px(0, .06, -d+.04), (w, .14, .05), p['yaw'], dark), (px(-w/2+.05, -.42, -d/2), (.05, .66, d*.8), p['yaw'], dark), (px(w/2-.05, -.42, -d/2), (.05, .66, d*.8), p['yaw'], dark), (px(0, .2, -d+.05), (.42, .26, .015), p['yaw'], white)]
        n = max(8, round((w-.12)/.0235)); keys = [(px((i-(n-1)/2)*.0235, .004, -.075), (.0215, .018, .14), p['yaw'], white) for i in range(n)]+[(px((i-n/2)*.0235, .012, -.105), (.011, .022, .085), p['yaw'], (.05, .05, .05)) for i in range(1, n) if i % 7 not in (0, 3)]
        s.keys = len(B), len(keys); B += keys
        B += [((-1.7, .37, .6), (.8, .74, 1.5), 0, wood), ((-1.72, 1.02, .5), (.06, .42, .72), .1, (.12, .13, .16)), ((-1.55, .77, 1.0), (.28, .05, .2), .3, (.7, .25, .2)), ((1.75, .22, .9), (.85, .44, 1.9), 0, (.25, .38, .45)), ((2.08, .55, .9), (.22, .7, 1.9), 0, (.25, .38, .45)), ((1.7, .5, .35), (.4, .16, .4), .4, (.80, .55, .25))]
        B += [((1.55, .95, -2.2), (1.1, 1.9, .30), 0, wood)]; r = np.random.default_rng(5)
        for y in (.35, .75, 1.15, 1.55):
            x = 1.08
            while x < 2.0: b = r.uniform(.025, .06); t = r.uniform(.18, .27); B.append(((x+b/2, y+t/2, -2.03), (b*.92, t, .06), 0, tuple(r.uniform(.15, .85, 3)))); x += b
        B += [((-1.0, 1.55, -2.385), (.7, .95, .03), 0, (.75, .62, .35)), ((.35, 1.75, -2.385), (.55, .55, .03), 0, (.35, .55, .60)), ((-2.185, 1.6, -.9), (.03, .8, 1.1), 0, (.62, .40, .45)), ((.1, .006, .4), (1.9, .012, 1.4), .05, (.55, .25, .22)), ((-.35, .23, -.05), (.42, .46, .32), .25, (.22, .20, .20)), ((-1.9, .5, -1.9), (.34, 1.0, .34), .5, (.30, .50, .30)), ((-1.9, 1.15, -1.9), (.55, .35, .55), .2, (.22, .48, .22))]
        s.boxes = B; s.size = np.array([-2.2, 0, -2.4]), np.array([2.2, 2.5, 2.0]); f = lambda x: cp.asarray(np.array(x), 'f4'); s.c, s.h, s.col = f([b[0] for b in B]), f([b[1] for b in B])/2, f([b[3] for b in B]); s.m = f([turn(b[2]).T for b in B]); s.tex = cp.asarray(patterns())
    def place(s, yaw=0., shift=(0, 0, 0)):
        """where the room is in the headset's coordinates: turned, then shifted"""
        s.yaw, s.shift = yaw, np.array(shift, float)
        if s.note: s.note.with_suffix('.new').write_text(json.dumps([yaw, *map(float, shift)])); s.note.with_suffix('.new').rename(s.note)       # for view.py
    def to_headset(s, p): return np.asarray(p, float)@turn(s.yaw).T+s.shift
    def to_room(s, p): return (np.asarray(p, float)-s.shift)@turn(s.yaw)
    def box(s): v = s.to_headset([s.piano[k] for k in 'xyz']); return dict(s.piano, x=v[0], y=v[1], z=v[2], yaw=s.piano['yaw']+s.yaw)
    def draw(s, eye, dirs):
        """colours (0..1) seen from a point along directions, both in the headset's coordinates; dirs: cupy array (..., 3)"""
        cp = s.cp; f = lambda x: cp.asarray(np.ascontiguousarray(x), 'f4'); d = cp.ascontiguousarray(dirs.astype('f4')); n = d.size//3; out = cp.empty((*d.shape[:-1], 4), 'f4'); RAYS()(n, d, f(s.to_room(eye)), f(turn(s.yaw)), f(s.size), len(s.boxes), s.c, s.h, s.m, s.col, s.tex, np.float32(s.texture), *map(np.int32, s.keys), out); return out[..., :3], out[..., 3]
    def off(s, p):
        """distance in metres of points (in the headset's coordinates) from the nearest surface"""
        p = s.to_room(p); lo, hi = s.size; best = np.abs(np.concatenate([p-lo, hi-p], 1)).min(1)
        for c, size, yaw, _ in s.boxes: q = np.abs((p-c)@turn(yaw))-np.array(size)/2; out = np.linalg.norm(np.maximum(q, 0), axis=1); best = np.minimum(best, np.where(out > 0, out, -q.max(1)))
        return best


def see(room, p, e, step=1, pose=None, app=None):
    """What an eye sees, in colour: the app's picture on top of the room. A quest shows the real room in black and white.
    app: the app's picture in another size"""
    cp = room.cp; a = cp.asarray(p.eye(e)[step//2::step, step//2::step] if app is None else app, 'f4')/255; h, w = a.shape[:2]; l, r, u, d = np.tan(p.fovs[e]); y, x = cp.mgrid[:h, :w]; v = cp.stack([l+(r-l)*(x+.5)/w, u+(d-u)*(y+.5)/h, -cp.ones(x.shape)], -1); q = p.poses[e] if pose is None else pose[e]
    back, _ = room.draw(q[4:], v@cp.asarray(matrix(q[:4]).T)); return cp.clip(a[..., :3]+back*(1-a[..., 3:]), 0, 1)


class Screen:
    """The headset's screen as H.264, for the scanner: both eyes side by side through the lens, at half size"""
    def __init__(s, headset, room, fps=45, camera='clean', seed=1):
        import cupy as cp; from test import strip; from headset import Capture; s.capture = Capture(headset.dir/'capture', 2); s.camera = camera; s.h, s.room, s.fps, s.strip = headset, room, fps, strip; sys.path.append(str(SCANNER)); from core import project, ray; from feed import Camera
        lens = SCANNER/'lens.json'; lens = json.loads(lens.read_text())['lens'] if lens.exists() else LENS; w, h = W//2, H//2; y, x = np.mgrid[:h, :w]; s.rays = []
        for e in (0, 1): v = ray([*lens, e], x*2+.5, y*2+.5); a, b = project(np, [*lens, e], v); v[~(np.hypot(a-x*2-.5, b-y*2-.5) < 1)] = 0, 0, -1; s.rays.append(cp.asarray(v*[1, -1, -1], 'f4'))      # image axes -> OpenXR axes; the corners see nothing
        s.eye = Camera(room, s.rays, lens, camera, seed); s.poses = {}; s.newest = (0, 0); s.frames = 0; s.off = []; headset.on_line.append(s.line); path = headset.dir/'runtime/screen'; path.unlink(missing_ok=True); s.server = socket.socket(socket.AF_UNIX); s.server.bind(str(path)); s.server.listen(); threading.Thread(target=s.serve, daemon=True).start()
    def line(s, l):
        if 'scanpose ' in l: v = [float(x) for x in l.split('scanpose ')[1].split()]; q = lambda k: np.array([*v[k+3:k+7], *v[k:k+3]]); n = int(v[17]) % 4096; s.poses[n] = (v[0]+v[1])/1e9, (q(3), q(10)); s.newest = n, s.newest[0]
    def at(s, e, n, p):
        """where an eye is as a function of time, close to picture n"""
        if n not in s.poses: q = p.poses[e]; m = matrix(q[:4]); return 0, lambda t: (q[4:], m)
        t0, q = s.poses[n]; a = q[e]; back = s.poses.get((n-2) % 4096); m = matrix(a[:4])
        if back is None or not 0 < t0-back[0] < .3: return t0, lambda t: (a[4:], m)
        b = back[1][e]; gap = t0-back[0]; b = b if a[:4]@b[:4] > 0 else np.r_[-b[:4], b[4:]]
        def pose(t):
            if t == t0: return a[4:], m
            k = (t-t0)/gap; c = a+(a-b)*k; return c[4:], matrix(c[:4]/np.linalg.norm(c[:4]))
        return t0, pose
    def picture(s):
        """one picture in black and white, as numbers from 0 to 255 for each colour: the app adds blue"""
        cp = s.room.cp; p = s.capture.picture(ahead=True); n = s.strip(p); out = []
        if n in s.poses: s.off.append(np.linalg.norm(s.poses[n][1][0][4:]-p.poses[0][4:]))
        for e in (0, 1):
            t, pose = s.at(e, n, p); g = s.eye(e, t, pose)[..., None]; r = s.rays[e]; a = cp.asarray(p.eye(e), 'f4')/255; h, w = a.shape[:2]; l, R, u, d = np.tan(p.fovs[e]); z = cp.maximum(-r[..., 2], 1e-3)
            x, y = (r[..., 0]/z-l)/(R-l)*w-.5, (r[..., 1]/z-u)/(d-u)*h-.5; inside = (x > 0)&(y > 0)&(x < w-1)&(y < h-1)&(r[..., 2] < 0); xi, yi = cp.clip(x, 0, w-2).astype(int), cp.clip(y, 0, h-2).astype(int); fx, fy = cp.clip(x-xi, 0, 1)[..., None], cp.clip(y-yi, 0, 1)[..., None]
            v = (a[yi, xi]*(1-fx)+a[yi, xi+1]*fx)*(1-fy)+(a[yi+1, xi]*(1-fx)+a[yi+1, xi+1]*fx)*fy; out.append(cp.where(inside[..., None], v[..., :3]+g*(1-v[..., 3:]), 0))
        return (cp.clip(cp.concatenate(out, 1), 0, 1)*255).astype('u1').get()
    def serve(s):
        while not s.h.closed:
            c, _ = s.server.accept(); s.encoder = enc = sp.Popen(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{W}x{H//2}', '-r', str(s.fps), '-i', '-', '-vf', *(('format=nv12,hwupload_cuda,scale_cuda=3664:1920', '-b:v', '40M', '-maxrate', '40M', '-bufsize', '40M') if 'compression' in s.eye.on else ('format=yuv420p', '-b:v', '60M')), '-c:v', 'h264_nvenc', '-preset', 'p1', '-tune', 'ull', '-bf', '0', '-g', '900', '-flush_packets', '1', '-f', 'h264', '-'], stdin=sp.PIPE, stdout=c.fileno(), stderr=open(s.h.dir/'screen.log', 'w')); c.close(); t = time.time()
            try:
                while not s.h.closed: enc.stdin.write(s.picture().tobytes()); enc.stdin.flush(); s.frames += 1; t = max(t+1/s.fps, time.time()-.1); time.sleep(max(0, t-time.time()))
            except (BrokenPipeError, AssertionError): pass
            enc.kill(); enc.wait()


class Pc:
    """The real recorder (room-scan/recorder.py), run from a private copy: its scans and its saved room stay in the test's folder"""
    def __init__(s, headset, room=None):
        s.h = headset; s.dir = headset.dir/'pc'; s.dir.mkdir(); tools = pathlib.Path(__file__).resolve().parent
        for f in [*SCANNER.glob('*.py'), SCANNER/'lens.json', SCANNER/'viewer.html']: shutil.copy(f, s.dir)
        if (SCANNER/'shared').exists(): shutil.copytree(SCANNER/'shared', s.dir/'shared', ignore=shutil.ignore_patterns('__pycache__'))
        (s.dir/'.venv').symlink_to(SCANNER/'.venv'); (s.dir/'bin').mkdir(); shutil.copy(tools/'adb', s.dir/'bin/adb')
        if room: (s.dir/'room').mkdir(); [shutil.copy(pathlib.Path(room)/f, s.dir/'room') for f in ('room.ply', 'spots.npz', 'things.json')]
        s.env = dict(headset.env, PATH=f'{s.dir}/bin:{headset.env["PATH"]}', SIM_RUN=str(headset.dir), SIM_TOOLS=str(tools), SIM_PYTHON=sys.executable, CUPY_CACHE_DIR=str(pathlib.Path.home()/'.cupy/kernel_cache'), PYTHONDONTWRITEBYTECODE='1')
    def start(s): s.p = s.h.procs.append(p := sp.Popen([SCANNER/'.venv/bin/python', s.dir/'recorder.py', '--no-open'], env=s.env, cwd=s.dir, stdin=sp.DEVNULL, stdout=open(s.dir/'recorder.log', 'w'), stderr=sp.STDOUT)) or p; s.wait('ready')
    def text(s): return (s.dir/'recorder.log').read_text()
    def mark(s): return len(s.text())
    def wait(s, pattern, since=0, timeout=30.):
        """wait for a status of the recorder"""
        end = time.time()+timeout
        while True:
            t = s.text()[since:]
            if m := re.search(r'status: (.*(?:'+pattern+').*)' if pattern != 'ready' else 'connected to', t): return m
            if (m := re.search(r'status: (failed.*)|(error:.*)', t)) and 'failed' not in pattern: raise AssertionError(f'the recorder says: {m[0]}')
            if time.time() > end: raise AssertionError(f'the recorder did not say "{pattern}" in {timeout:.0f} s; it said: {t[-300:]}')
            time.sleep(.05)
    def replay(s, mode, folder, *args, seconds=1e9, follow=None):
        """live.py on a stored recording. follow: called with the head position of every line, so the simulated headset can go the same way"""
        out = s.dir/'replayed'; shutil.rmtree(out, ignore_errors=True); out.mkdir(); p = sp.Popen([SCANNER/'.venv/bin/python', s.dir/'live.py', mode, out, 'x', *map(str, args)], env=dict(s.env, SIM_REPLAY=str(folder)), cwd=s.dir, stdin=sp.PIPE, stdout=sp.PIPE, stderr=open(out/'error.log', 'w'), text=True); s.h.procs.append(p); T = time.time()
        def feed():
            try:
                for t, l in stored(folder):
                    if t > seconds: v = l.split('scanpose ')[1].split(); p.stdin.write(f'scanrec stop {int(v[0])+int(v[1])}\n'); break
                    time.sleep(max(0, T+t-time.time())); p.stdin.write(l); p.stdin.flush(); follow and 'scanpose ' in l and follow([float(x) for x in l.split('scanpose ')[1].split()])
                p.stdin.close()
            except (BrokenPipeError, ValueError): pass
        threading.Thread(target=feed, daemon=True).start(); text = p.stdout.read(); p.wait(60); lines = text.strip().splitlines()
        if not lines: raise AssertionError(f'the scanner stopped, see {out}/error.log')
        return json.loads(lines[-1])
    def scans(s): return sorted((s.dir/'scans').glob('*'))
