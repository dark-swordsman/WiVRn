"""The simulated headset: starts Monado, the stand-in server and the Linux version of the app in a sandbox of their own,
moves the head and the controllers, presses buttons, reads the app's log and takes pictures. See docs/simulated-headset.md.
Nothing here touches the real VR setup: private network, home folder and OpenXR runtime for every run."""
import json, math, mmap, os, pathlib, re, shutil, socket, struct, subprocess as sp, sys, tempfile, threading, time
import numpy as np
ROOT = pathlib.Path(__file__).resolve().parents[2]; OUT = ROOT/'build-sim'
FOV = (-.785, .70, .73, -.87)              # left eye of a Quest 2, in radians: left, right, up, down. The right eye is the mirror image
IPD = .063; EYE = 960, 1080                # distance between the eyes, pixels per eye


def sandbox():
    """Run this program again with its own network and processes. The app always connects to port 47600, and room-scan-recorder may be using it"""
    if os.environ.get('WIVRN_SIM_SANDBOX'): return
    os.environ['WIVRN_SIM_SANDBOX'] = '1'
    os.execvp('unshare', ['unshare', '--user', '--map-current-user', '--keep-caps', '--net', '--pid', '--fork', '--kill-child', 'sh', '-c', 'ip link set lo up; exec "$@"', 'sh', sys.executable, *sys.argv])


def quat(yaw=0., pitch=0.):
    """degrees; yaw to the left and pitch up are positive. x, y, z, w"""
    y, p = math.radians(yaw)/2, math.radians(pitch)/2; return np.array([math.cos(y)*math.sin(p), math.sin(y)*math.cos(p), -math.sin(y)*math.sin(p), math.cos(y)*math.cos(p)])
def rotate(q, v):
    q, v = np.asarray(q, float), np.asarray(v, float); t = 2*np.cross(q[:3], v); return v+q[3]*t+np.cross(q[:3], t)
def between(a, b, k):
    b = b if a@b > 0 else -b; q = a*(1-k)+b*k; return q/np.linalg.norm(q)


class Hand:
    def __init__(s, x): s.pos = np.array([x, 1.1, -.3]); s.rot = quat(); s.stick = [0., 0.]; s.trigger = s.squeeze = 0.; s.a = s.b = s.stick_click = False
    def pack(s):
        return struct.pack('<7f', *s.rot, *s.pos)+bytes(24+20)+struct.pack('<8f', s.trigger, s.squeeze, s.squeeze, *s.stick, 0, 0, 0)+struct.pack('<16?', False, True, False, False, s.a, s.a, s.b, s.b, s.trigger > .8, s.trigger > .1, s.stick_click, s.stick_click, *[False]*4)


class Picture:
    """What both eyes see. rgb: colours, alpha: 0 where the real room would show"""
    def __init__(s, raw, poses, fovs, time_ns): s.rgba, s.poses, s.fovs, s.time_ns = raw, poses, fovs, time_ns
    def eye(s, e=0): w = s.rgba.shape[1]//2; return s.rgba[:, e*w:(e+1)*w]
    def at(s, point, e=0):
        """pixel (x, y) of a point in the room, None if it is not in view"""
        q = s.poses[e][:4]*[-1, -1, -1, 1]; v = rotate(q, np.asarray(point)-s.poses[e][4:]); l, r, u, d = np.tan(s.fovs[e]); h, w = s.eye(e).shape[:2]
        if v[2] > -.05: return None
        x, y = (v[0]/-v[2]-l)/(r-l)*w, (v[1]/-v[2]-u)/(d-u)*h; return (x, y) if 0 <= x < w and 0 <= y < h else None


class Capture:
    """Asks Monado for pictures through a shared file, see tools/sim/monado.patch. place: 0 for tests, 1 for watching, 2 for the scanner"""
    def __init__(s, path, place=0): s.path, s.place, s.map, s.asked = path, place, None, False
    def ask(s): s.want += 1; struct.pack_into('<I', s.map, 12, s.want); s.asked = True
    def picture(s, timeout=5., ahead=False):
        """ahead: ask for the next one right away, so it is there sooner"""
        end = time.time()+timeout; m = s.header(timeout); w, h = struct.unpack_from('<2I', m, 4); s.asked or s.ask()
        while struct.unpack_from('<I', m, 16)[0] != s.want:
            if time.time() > end: raise AssertionError('no picture from the headset')
            time.sleep(.001)
        v = struct.unpack_from('<q14f8f', m, 24); p = Picture(np.frombuffer(m, 'u1', w*h*4, 4096).reshape(h, w, 4).copy(), np.array(v[1:15]).reshape(2, 7), np.array(v[15:23]).reshape(2, 4), v[0]); s.asked = False; ahead and s.ask(); return p
    def header(s, timeout=20.):
        """the shared file, as soon as Monado has made it"""
        end = time.time()+timeout
        while s.map is None:
            size = 4096+EYE[0]*EYE[1]*8
            if os.path.exists(s.path) and os.path.getsize(s.path) >= size*(s.place+1):
                with open(s.path, 'r+b') as f: m = mmap.mmap(f.fileno(), size, offset=size*s.place)
                if struct.unpack_from('<I', m, 0)[0] == 0x314d4953: s.map = m; s.want = struct.unpack_from('<I', m, 16)[0]
            if s.map is None:
                if time.time() > end: raise AssertionError('no picture from the headset')
                time.sleep(.02)
        return s.map


class Headset:
    def __init__(s, name='run', config=None, port=9757, size=640, fps=30, connect=True, keep_config=False, app=None):
        s.old = bool(app); s.direct = s.direct and not s.old; s.dir = OUT/'run'/name; s.props = s.dir/'properties'
        old = s.dir/'capture'; old.is_symlink() and pathlib.Path(os.readlink(old)).unlink(missing_ok=True); old.unlink(missing_ok=True)
        if not keep_config: shutil.rmtree(s.dir, ignore_errors=True)
        for d in ('home', 'config/monado', 'config/wivrn', 'runtime', 'cache', 'data', 'properties'): (s.dir/d).mkdir(parents=True, exist_ok=True)
        (s.dir/'runtime').chmod(0o700); (s.dir/'runtime'/'monado_comp_ipc').unlink(missing_ok=True)
        w, h = EYE; (s.dir/'config/monado/config_v0.json').write_text(json.dumps(dict(active='remote', remote=dict(version=0, port=4242, view_count=2, w_pixels=2*w, h_pixels=h, w_meters=.13, h_meters=.07))))
        if not keep_config: (s.dir/'config/wivrn/client.json').write_text(json.dumps({'servers': [], 'first_run': False, **(config or {})}))
        if os.access('/dev/shm', os.W_OK): f, path = tempfile.mkstemp(prefix='wivrn-sim-', dir='/dev/shm'); os.close(f); (s.dir/'capture').symlink_to(path)      # pictures stay in memory
        env = {k: os.environ[k] for k in ('PATH', 'LANG', 'USER', 'WIVRN_SIM_RECORDING_SECONDS') if k in os.environ}
        s.env = dict(env, HOME=str(s.dir/'home'), XDG_CONFIG_HOME=str(s.dir/'config'), XDG_CACHE_HOME=str(s.dir/'cache'), XDG_DATA_HOME=str(s.dir/'data'), XDG_RUNTIME_DIR=str(s.dir/'runtime'), LANG='C.UTF-8',
            XR_RUNTIME_JSON=str(OUT/'monado-build/openxr_monado-dev.json'), SIM_CAPTURE=str(s.dir/'capture'), SIM_FOV=' '.join(map(str, FOV)), XRT_COMPOSITOR_COMPUTE='0', XRT_COMPOSITOR_SCALE_PERCENTAGE='100', XRT_COMPOSITOR_DEFAULT_FRAMERATE='60',
            WIVRN_SIM_PROPERTIES=str(s.props), __GL_SHADER_DISK_CACHE_PATH=str(OUT/'run'))
        s.head = np.array([0, 1.6, 0.]); s.look = quat(); s.left, s.right = Hand(-.2), Hand(.2); s.lock = threading.RLock(); s.lines = []; s.news = threading.Condition(); s.procs = []; s.closed = False; s.on_line = []; s.packed = 0
        s.capture_lock = threading.Lock(); s.capture = Capture(s.dir/'capture'); (s.dir/'moves').write_bytes(bytes(168)); s.moves = np.memmap(s.dir/'moves', float, 'r+', shape=21)
        s.monado = s._start('monado', [OUT/'monado-build/src/xrt/targets/service/monado-service'], stdin=sp.PIPE); s._connect()
        s.server = s._start('server', [OUT/'client/tools/fake_server', str(port), str(size), str(fps)]); time.sleep(.2)
        s.app = s._start('app', [app or OUT/'client/bin/wivrn', *([f'wivrn+tcp://127.0.0.1:{port}'] if connect else [])], stdout=sp.PIPE); (s.dir/'pid').write_text(str(s.app.pid)); threading.Thread(target=s._read, daemon=True).start()
    def _start(s, name, args, **k):
        'stdout' in k or k.update(stdout=open(s.dir/f'{name}.log', 'w')); k.setdefault('stdin', sp.DEVNULL); k.setdefault('env', s.env); p = sp.Popen([str(a) for a in args], stderr=sp.STDOUT, cwd=s.dir, **k); s.procs.append(p); return p
    def _connect(s):
        for _ in range(100):
            if s.monado.poll() is not None: raise RuntimeError(f'Monado stopped, see {s.dir}/monado.log')
            try: s.sock = socket.create_connection(('127.0.0.1', 4242), 1); break
            except OSError: time.sleep(.1)
        else: raise RuntimeError('Monado does not answer')
        threading.Thread(target=s._send, daemon=True).start()
    def _send(s):
        l, r, u, d = FOV; eye = lambda f, x: struct.pack('<11fI', *f, 0, 0, 0, 1, x, 0, 0, 0); views = eye((l, r, u, d), -IPD/2)+eye((-r, -l, u, d), IPD/2)
        while not s.closed:
            with s.lock: s.packed += 1; b = b'mndrmt3\0'+views+struct.pack('<7f4?', *s.look, *s.head, True, False, False, False)+s.left.pack()+s.right.pack(); s.moves[:] = np.r_[s.head, s.look, s.left.pos, s.left.rot, s.right.pos, s.right.rot]
            try: s.sock.sendall(b)
            except OSError: return
            time.sleep(1/120)
    def _read(s):
        with open(s.dir/'app.log', 'a') as f:
            for l in s.app.stdout:
                l = re.sub(r'\x1b\[[0-9;]*m', '', l.decode(errors='replace')).rstrip(); f.write(f'{time.time():.3f} {l}\n'); f.flush()
                for g in s.on_line: g(l)
                with s.news: s.lines.append(l); s.news.notify_all()
        with s.news: s.lines.append('(the app stopped)'); s.news.notify_all()
    def mark(s): return len(s.lines)
    def wait(s, pattern, since=0, timeout=20.):
        """wait for a line of the app's log; returns the match"""
        end = time.time()+timeout; k = since
        with s.news:
            while True:
                while k < len(s.lines):
                    if m := re.search(pattern, s.lines[k]): return m
                    k += 1
                if s.app.poll() is not None: raise AssertionError(f'the app stopped while waiting for: {pattern}')
                if not s.news.wait(max(0, end-time.time())) and time.time() >= end: raise AssertionError(f'not in the log after {timeout:.0f} s: {pattern}')
    def seen(s, pattern, since=0): return [m for l in s.lines[since:] if (m := re.search(pattern, l))]

    def frames(s, n=4, timeout=20.):
        """wait until the app went round its loop n more times, however long that takes: then it has seen what changed before"""
        m = s.capture.header(); end = time.time()+timeout
        with s.lock: mine = s.packed+1
        while struct.unpack_from('<I', m, 120)[0] < mine:                      # first the headset must have heard of it
            if time.time() > end: raise AssertionError('the headset does not listen')
            time.sleep(.002)
        begin = struct.unpack_from('<I', m, 20)[0]
        while (struct.unpack_from('<I', m, 20)[0]-begin) & 0xffffffff < n:
            if time.time() > end or s.app.poll() is not None: raise AssertionError(f'the app did not make {n} frames in {timeout:.0f} s')
            time.sleep(.003)
    def settle(s, server=True, timeout=20.):
        """wait until everything has caught up with the head, and return the picture: the pretend game drew it from here, the app shows it from here, and nothing changes any more"""
        end = time.time()+timeout; s.frames(3); last = None
        while time.time() < end:
            p = s.picture(); here = all(np.linalg.norm((p.poses[0][4:]+p.poses[1][4:])/2-s.head) < 1e-4 and abs(abs(p.poses[e][:4]@s.look)-1) < 1e-6 for e in (0, 1))
            if here and (not server or s.still()):
                a = p.rgba.copy(); h = a.shape[0]; a[int(.79*h):int(.86*h)] = 0                 # the frame number, while scanning
                if last is not None and np.array_equal(a, last): return p
                last = a
            else: last = None
            s.frames(5)
        raise AssertionError(f'the picture did not come to rest in {timeout:.0f} s')
    def still(s):
        """has the pretend game sent a picture for where the head is now"""
        l = [x for x in (s.dir/'server.log').read_text().splitlines() if x.startswith('still ')]; v = np.array(l[-1].split()[1:], float) if l else np.zeros(7); return np.abs(v[:3]-s.head).max() < 1e-4 and abs(v[3:]@s.look) > 1-1e-6

    # movement
    def move(s, seconds=0., head=None, look=None, left=None, right=None, left_rot=None, right_rot=None):
        """glide to new positions; positions in metres in the room, look = (yaw, pitch) in degrees"""
        t = [(s, 'head', head), (s, 'look', None if look is None else quat(*look)), (s.left, 'pos', left), (s.right, 'pos', right), (s.left, 'rot', left_rot), (s.right, 'rot', right_rot)]
        t = [(o, k, np.array(getattr(o, k), float), np.asarray(v, float)) for o, k, v in t if v is not None]; T = time.time(); k = 0
        while k < 1:
            k = min(1, (time.time()-T)/seconds) if seconds else 1; e = k*k*(3-2*k)
            with s.lock:
                for o, n, a, b in t: setattr(o, n, between(a, b, e) if len(a) == 4 else a*(1-e)+b*e)
            if k < 1: time.sleep(1/120)
        s.frames(3)
    def press(s, hand, button, frames=5):
        h = getattr(s, hand)
        with s.lock: setattr(h, button, 1. if button in ('trigger', 'squeeze') else True)
        s.frames(frames)
        with s.lock: setattr(h, button, 0. if button in ('trigger', 'squeeze') else False)
        s.frames(frames)
    def push(s, hand, y, seconds=.2):
        """how far something moves depends on the number of frames: 60 a second"""
        with s.lock: getattr(s, hand).stick = [0., y]
        s.frames(round(seconds*60))
        with s.lock: getattr(s, hand).stick = [0., 0.]
        s.frames(5)
    def menu(s):
        with s.lock: s.left.stick_click = s.right.stick_click = True
        s.frames(5)
        with s.lock: s.left.stick_click = s.right.stick_click = False
        s.frames(5)

    # menus
    def ui(s):
        """pointer position and [(label, rectangle, enabled)], from the app"""
        for _ in range(20):
            try: l = (s.props/'ui').read_text().splitlines(); break
            except FileNotFoundError: time.sleep(.1)
        else: return None, []
        p = [float(x) for x in l[0].split()[1:]]; items = []
        for x in l[1:]: v = x.split(' ', 5); items.append((v[5] if len(v) > 5 else '', [float(q) for q in v[:4]], v[4] == '1'))
        return p, items
    def fresh(s):
        """wait until the app has written down its menu again, after seeing everything up to now. Not if no menu is open"""
        s.frames(3); t = time.time_ns(); end = time.time()+1
        while time.time() < end:
            try:
                if (s.props/'ui').stat().st_mtime_ns > t: return
            except FileNotFoundError: pass
            time.sleep(.004)
    def find(s, label, timeout=5., last=False):
        """rectangle of a button that is in view, by its text or its ##id. last: take the last one if there are several"""
        end = time.time()+timeout; have = s.__dict__.setdefault('labels', set())
        if label not in have: have.add(label); s.tell('labels', '\n'.join(sorted(have))); s.fresh(); s.fresh()
        while True:
            _, items = s.ui(); m = [i for i in items if i[0] == label]
            if m: return m[-1 if last else 0]
            if time.time() > end: raise AssertionError(f'no "{label}" on screen; there is: {sorted({i[0] for i in items if i[0]})}')
            time.sleep(.1)
    def point(s, x, y):
        """turn the right controller until it points at a pixel of the menu: measures how the pointer reacts, so it needs no geometry"""
        a = getattr(s, 'aim', (0., 0.)); s.move(0, left_rot=quat(0, -80), right=s.head+rotate(s.look, [.15, -.25, -.1]))
        def go(a):
            before = s.ui()[0]; s.aim = tuple(a); s.move(0, right_rot=mul(s.look, quat(*a))); s.fresh(); p = s.ui()[0]; return np.array(p) if abs(p[0]) < 1e5 and p != before else None     # past the menu, the old position stays
        def search():
            for a in [(yaw, pitch) for pitch in (10, 0, 20, -10, -20, 30) for yaw in (5, 0, 15, -5, 25, -15)]:
                p = go(a)
                if p is not None: return a, p
            raise AssertionError('the controller can not reach the menu')
        go((a[0]+1, a[1])); p = go(a)
        if p is None: a, p = search()                                        # not on the menu yet
        for k in range(36):
            e = np.array([x, y])-p; os.environ.get('SIM_DEBUG') and print('point', x, y, p, a)
            if np.abs(e).max() < 6: return
            gain = .03/(1+k//9); step = np.clip([-e[0]*gain, -e[1]*gain], -8, 8); a = (a[0]+step[0], a[1]+step[1]); q = go(a)      # smaller steps if it does not settle: the menu may be seen from the side
            if q is None: a = (a[0]-step[0]*.6, a[1]-step[1]*.6); q = go(a)
            if q is None: a, q = search()
            p = q
        raise AssertionError(f'could not point at {x:.0f}, {y:.0f}: got to {p}, turned {a}')
    direct = not os.environ.get('SIM_POINT')                                # use menu items without pointing at them: faster, and the same code of the app runs
    def do(s, verb, label, timeout=5., last=False):
        """press a menu item, or scroll to it, without the controller"""
        done = s.props/'done'; done.unlink(missing_ok=True); s.tell('do', f'{verb} {"last" if last else "first"} {label}'); end = time.time()+timeout
        while not done.exists():
            if time.time() > end or s.app.poll() is not None: (s.props/'do').unlink(missing_ok=True); raise AssertionError(f'no "{label}" in the menu')
            time.sleep(.003)
        if done.read_text().strip() != 'ok': raise AssertionError(f'"{label}" is greyed out')
        s.frames(4)
    def show(s, label, area, tries=25):
        """scroll with the right stick until a button is in view; area: a point of the page or list to scroll"""
        if s.direct: s.do('scroll', label); return s.fresh()
        for _ in range(tries):
            try:
                r = s.find(label, 0)[1]
                if r[3]-r[1] > 25: return
            except AssertionError: pass
            s.point(*area); s.push('right', -1, .12)
        raise AssertionError(f'could not scroll to "{label}"')
    def click(s, label, timeout=5., last=False):
        if s.direct: return s.do('press', label, timeout, last)
        for _ in range(6):                                                  # a list may still be scrolling
            _, r, enabled = s.find(label, timeout, last)
            if not enabled: raise AssertionError(f'"{label}" is greyed out')
            s.point((r[0]+r[2])/2, (r[1]+r[3])/2); s.fresh(); (x, y), _ = s.ui(); q = s.find(label, timeout, last)[1]
            os.environ.get('SIM_DEBUG') and print(label, (x, y), r, q)
            if q == r and r[0] < x < r[2] and r[1] < y < r[3]: return s.press('right', 'trigger')
        raise AssertionError(f'"{label}" does not keep still')

    # pictures
    def picture(s, timeout=5.):
        with s.capture_lock: return s.capture.picture(timeout)
    def tell(s, name, text): p = s.props/(name+'.new'); p.write_text(text+'\n'); p.rename(s.props/name)
    def status(s, text='ready'): s.tell('debug.roomscan', f'{int(time.time())} {text}')
    def config(s):
        for _ in range(50):                                                 # the app may be writing it right now
            try: return json.loads((s.dir/'config/wivrn/client.json').read_text())
            except json.JSONDecodeError: time.sleep(.02)
        return json.loads((s.dir/'config/wivrn/client.json').read_text())
    def watch(s, live=None, record=None):
        """pictures for people, made by a program of its own so that nothing here waits for them. See view.py"""
        s._start('view', ['nice', '-n', '10', sys.executable, pathlib.Path(__file__).with_name('view.py'), s.dir, live or '-', record or '-'], env=dict(os.environ))
    def close(s):
        s.closed = True
        for p in reversed(s.procs):
            p.terminate()
            try: p.wait(5)
            except sp.TimeoutExpired: p.kill(); p.wait()
        c = s.dir/'capture'; c.is_symlink() and pathlib.Path(os.readlink(c)).unlink(missing_ok=True)


def mul(a, b):
    x, y, z, w = a; X, Y, Z, W = b; return np.array([w*X+x*W+y*Z-z*Y, w*Y-x*Z+y*W+z*X, w*Z+x*Y-y*X+z*W, w*W-x*X-y*Y-z*Z])
