#!/usr/bin/env python3
"""Tests of the headset app in the simulated headset. Usage: test.py [-j jobs] [-l] [--record] [--live folder] [name ...]
Each test starts its own headset. Pictures and logs of the last run: build-sim/run/<test>/"""
import argparse, pathlib, re, shutil, json, math, os, socket, struct, subprocess as sp, sys, threading, time, traceback
from headset import *
TESTS = {}
def test(f): TESTS[f.__name__] = f; return f
def check(ok, what):
    print(('  ok    ' if ok else '  WRONG ')+what, flush=True)
    if not ok: raise AssertionError(what)
def near(a, b, tolerance, what): d = float(np.max(np.abs(np.asarray(a, float)-np.asarray(b, float)))); check(d <= tolerance, f'{what} (off by {d:.4f}, allowed {tolerance})')


class Pc:
    """Stands in for the PC's side of the paint connection"""
    def __init__(s): s.sock = socket.create_server(('127.0.0.1', 47600)); s.cells = []; s.connections = 0; s.current = None; threading.Thread(target=s._serve, daemon=True).start()
    def _serve(s):
        while True:
            c, _ = s.sock.accept(); s.connections += 1; s.current = c; sent = 0
            try:
                while True:
                    new = s.cells[sent:]; sent += len(new)
                    if new: c.sendall(np.array(new, '<i2').tobytes())
                    c.settimeout(.02)
                    try:
                        if c.recv(1) == b'': break
                    except TimeoutError: pass
            except OSError: pass
            c.close(); s.current = None
    def drop(s): s.current and s.current.shutdown(socket.SHUT_RDWR)
    def paint(s, points, kind): s.cells += [(*(round(float(x)*100) for x in p), kind) for p in points]


def ready(config=None, real=False, **k):
    """real: a scan of a real home will be shown. Boxes show from 3 m, unless a test sets its own distance"""
    if config and 'box_enabled' in config: config = {'room_guard': dict(show=3.), **config}
    h = Headset(sys.argv[-1], config, **k); real and (h.dir/'real').touch(); h.wait('Stream scene ready', timeout=60); h.status(); h.settle(timeout=60); HEADSETS.append(h); watch(h); return h
def watch(h):
    """pictures for people: WIVRN_SIM_LIVE names a folder for live pictures, WIVRN_SIM_RECORD one for videos"""
    l, r = (os.environ.get(k) for k in ('WIVRN_SIM_LIVE', 'WIVRN_SIM_RECORD')); (l or r) and h.watch(l, r)
HEADSETS = []
def page(h, name):
    m = h.mark(); h.menu(); q = h.wait(r'Switch tab from hidden to (\w+)', m)
    if not h.old: check(q[1] != 'foveation_settings', 'the menu opens on its own page')
    elif q[1] == 'foveation_settings': print('  note: the menu opened on the foveation screen, a known mistake of piano11'); h.press('right', 'b'); h.wait('to settings', m)
    h.show(name, (200, 400)); h.click(name); h.fresh()
def until(ok, what, timeout=20.):
    """wait for something to happen"""
    end = time.time()+timeout
    while not ok():
        if time.time() > end: raise AssertionError(f'not after {timeout:.0f} s: {what}')
        time.sleep(.02)
def recording(h, m):
    """wait until the countdown is over and pictures carry their number"""
    begin = int(h.wait(r'scanrec start \d+ (\d+)', m)[1]); until(lambda: any(int(x[1]) > begin for x in h.seen(r'scanpose (\d+)', m)[-1:]), 'the end of the countdown'); h.frames(5); until(lambda: strip(h.picture()) is not None, 'a frame number in the picture')
def save(h, name, p=None): import cv2; p = p or h.picture(); a = p.rgba.astype(float); cv2.imwrite(str(h.dir/f'{name}.png'), (a[..., [2, 1, 0]]+(255-a[..., 3:])*[.35, .45, .4]).clip(0, 255).astype('u1')); return p
def rays(p, e, n=8):
    """eye position and the direction of every nth pixel"""
    h, w = p.eye(e).shape[:2]; l, r, u, d = np.tan(p.fovs[e]); y, x = np.mgrid[n//2:h:n, n//2:w:n]; v = np.stack([l+(r-l)*(x+.5)/w, u+(d-u)*(y+.5)/h, -np.ones(x.shape)], -1); q = p.poses[e]
    a, b, c, s = q[:4]; m = np.array([[1-2*(b*b+c*c), 2*(a*b-c*s), 2*(a*c+b*s)], [2*(a*b+c*s), 1-2*(a*a+c*c), 2*(b*c-a*s)], [2*(a*c-b*s), 2*(b*c+a*s), 1-2*(a*a+b*b)]]); return q[4:], v@m.T, y, x
def in_box(p, e, box, n=8):
    """which pixels should show the real room, worked out separately from the app"""
    o, d, y, x = rays(p, e, n); t = -box['yaw']; m = np.array([[math.cos(t), 0, math.sin(t)], [0, 1, 0], [-math.sin(t), 0, math.cos(t)]]); o = m@(o-[box['x'], box['y'], box['z']]); d = d@m.T
    lo = np.array([-box['width']/2-box['sides'], -box['below'], -box['depth']]); hi = np.array([box['width']/2+box['sides'], box['above'], box['front']])
    with np.errstate(divide='ignore'): a, b = (lo-o)/d, (hi-o)/d
    near_, far = np.minimum(a, b).max(-1), np.maximum(a, b).min(-1); return (far > np.maximum(near_, 0)), y, x
def saved_box(h): return {k[4:]: v for k, v in h.config().items() if k.startswith('box_') and k != 'box_enabled'}
def cutout_error(p, e, box, around=2000):
    """parts of the picture that wrongly show the real room or wrongly hide it. The app fades over the first pixels inside the box on purpose: judge from 11 pixels inside, and from 2 pixels outside. The compositor blends the outermost pixels of the picture: skip those.
    around: how far outside to look. In a turn, the side of the view that the video does not cover yet also shows the real room"""
    import cv2; want, _, _ = in_box(p, e, box, 1); got = p.eye(e)[..., 3]; inside, outside = (cv2.distanceTransform(m.astype('u1'), cv2.DIST_L2, 5) for m in (want, ~want)); c = np.s_[4:-4, 4:-4]
    return want.mean(), ((outside > 2) & (outside < around) & (got < 250))[c].mean(), ((inside > 11) & (got > 5))[c].mean()
def check_cutout(h, name, box=None):
    p = save(h, name, h.settle()); box = box or saved_box(h)
    for e in (0, 1): size, open_, hidden = cutout_error(p, e, box); check(size > .01, f'{name}, eye {e}: the box is in view ({size*100:.0f} %)'); check(open_ < 2e-4 and hidden < 2e-4, f'{name}, eye {e}: the real room shows inside the box and nowhere else (wrong: {open_*100:.3f} % outside, {hidden*100:.3f} % inside)')
def strip(p, e=0):
    """frame number in the picture, None if there is none"""
    a = p.eye(e); h, w = a.shape[:2]; y = int((.65+1)/2*h); x = [int((-.5+(k+.5)/20+1)/2*w) for k in range(20)]; v = a[y, x, 2] > 90; n = int(''.join('1' if b else '0' for b in v), 2); m = n >> 5 & 4095
    return m if n == (0b101 << 17 | m << 5 | ((m ^ m >> 4 ^ m >> 8 ^ 5) & 15) << 1 | 1) else None
BOX = dict(box_enabled=True, box_x=0., box_y=.75, box_z=-.8, box_yaw=0.3, box_width=1.3, box_depth=.3, box_above=.25, box_below=.05, box_front=.1, box_sides=.03)


@test
def lobby():
    """the app starts and shows its first screen, without a server"""
    h = Headset(sys.argv[-1], connect=False); HEADSETS.append(h); h.wait('SYNCHRONIZED => XR_SESSION_STATE_VISIBLE', timeout=60); until(lambda: len(h.ui()[1]) > 3, 'a menu'); until(lambda: h.picture().rgba[..., :3].std() > 5, 'a picture that is not empty'); h.frames(30); p = save(h, 'lobby'); check(p.rgba[..., :3].std() > 5, 'the picture is not empty'); labels = [i[0] for i in h.ui()[1]]; check(len(labels) > 3, f'the menu is there ({len(labels)} items)')
    check(not h.seen(r'Caught|terminate called|\[error\]'), 'no errors in the log')

@test
def stream():
    """the picture from the server stays in place when the head turns"""
    h = ready(); ball = [0, 1.2, -6]                 # blue ball of the made-up place, see fake_server.cpp
    for look, pos in (((0, 0), (0, 1.6, 0)), ((20, -10), (.4, 1.3, .5)), ((-15, 5), (-.5, 1.7, -.3))):
        h.move(.3, head=pos, look=look); p = save(h, f'look{look[0]}', h.settle())
        for e in (0, 1): x, y = p.at(ball, e); c = p.eye(e)[int(y), int(x)].astype(int); check(c[2] > c[0]+25 and c[3] == 255, f'looking {look}, eye {e}: the ball is where it should be, colour {c[:3].tolist()}')

@test
def box_marking():
    """mark the piano with three touches, adjust, save; the cut-out must be exactly there"""
    h = ready(); h.direct = False; page(h, 'Room'); h.show('Mark a cutout', (900, 600)); h.click('Mark a cutout'); h.wait('to foveation_settings'); yaw = .25; c, s = math.cos(yaw), math.sin(yaw); at = lambda x, z: np.array([x*c+z*s, .74, -.75-x*s+z*c]); corners = [at(-.65, 0), at(.65, 0), at(.1, -.3)]
    h.move(.3, head=[0, 1.5, .1], look=(0, -35))
    for k, q in enumerate(corners): h.move(.4, right=q, right_rot=quat(0, -30)); k == 1 and save(h, 'marking'); h.press('right', 'a')
    h.frames(5); h.push('right', 1, .4); h.push('left', -1, .3); save(h, 'adjusting'); h.move(.2, right=[.3, .9, .2]); mark = h.mark(); h.press('right', 'a'); h.wait('Passthrough box saved', mark); h.wait('to hidden', mark); b = saved_box(h)
    near([b['x'], b['y'], b['z']], at(0, 0), .002, 'position of the front edge'); near(b['yaw'], yaw, .003, 'direction'); near([b['width'], b['depth']], [1.3, .3], .003, 'size'); check(b['above'] > .3 and b['front'] > .13, f'the sticks made room: {b["above"]:.2f} m above, {b["front"]:.2f} m in front')
    for name, pos, look in (('front', (0, 1.5, .1), (0, -35)), ('side', (.7, 1.4, 0), (40, -30)), ('low', (-.4, 1., .2), (-15, -10))): h.move(.3, head=pos, look=look); check_cutout(h, name)

@test
def box_cancel():
    """B while marking keeps the old box"""
    h = ready(BOX); old = saved_box(h); page(h, 'Room'); h.show('Mark it again', (900, 600)); h.click('Mark it again'); h.wait('to foveation_settings'); h.move(.2, right=[1, 1, -1]); h.press('right', 'a'); m = h.mark(); h.press('right', 'b'); h.wait('to settings', m); check(saved_box(h) == old, 'the box is unchanged')
    # too small: the second corner on top of the first is refused
    time.sleep(.3); h.show('Mark it again', (900, 600)); h.click('Mark it again'); h.wait('to foveation_settings', m); h.press('right', 'a'); h.press('right', 'a'); h.press('right', 'a'); h.press('right', 'a'); h.frames(20); check(saved_box(h) == old and not h.seen('box saved'), 'a box without a size is refused')

@test
def box_shown():
    """a saved box is cut out right after the start, also while the head moves"""
    h = ready(BOX); h.move(.3, head=[0, 1.5, .3], look=(0, -30)); check_cutout(h, 'still')
    t = threading.Thread(target=lambda: [h.move(.6, look=(8, -25)), h.move(1.2, look=(-8, -35))]); t.start(); worst = 0
    while t.is_alive():
        p = h.picture()
        for e in (0, 1): worst = max(worst, *cutout_error(p, e, {k[4:]: v for k, v in BOX.items()}, 40)[1:])
    save(h, 'moving', p); check(worst < .002, f'while turning, at most {worst*100:.1f} % of the picture differs')

def start_scan(h, button='Record'): page(h, 'Debug'); m = h.mark(); h.click(button); q = h.wait(r'scanrec start (\d+) (\d+) (\d+) (\d+) (\d+) (\w+)', m); return m, q

@test
def scan_record():
    """recording: countdown, frame numbers and head positions, and only A ends it"""
    h = ready(BOX); m, q = start_scan(h); check(q[6] == 'scan' and int(q[1]) == 1800, 'recording with a limit of 30 minutes'); time.sleep(1); check(not h.seen('scanrec stop', m), 'counting down'); save(h, 'countdown'); recording(h, m); h.move(.5, head=[.2, 1.5, .1], look=(10, -5)); h.settle(); seen = 0
    for _ in range(10):
        p = h.picture(); n = [strip(p, e) for e in (0, 1)]; check(n[0] is not None and n[0] == n[1], f'the frame number can be read in both eyes: {n}'); r = [x for x in h.seen(r'scanpose (.*)', m) if int(x[1].split()[-1]) % 4096 == n[0]]
        if r: v = [float(x) for x in r[-1][1].split()]; near(v[3:6], p.poses[0][4:], .001, 'the log has the head position for that picture'); near(np.abs(np.dot(v[6:10], p.poses[0][:4])), 1, 1e-4, 'and its direction'); seen += 1
        h.frames(12)
    check(seen >= 8, f'{seen} of 10 pictures belong to a logged position'); save(h, 'recording'); check((p.eye(0)[100, 100, 3]) == 0, 'the real room is visible everywhere')
    h.status('recording until you press A'); time.sleep(12); h.status('failed: something'); time.sleep(8); check(not h.seen('scanrec (stop|cancel)', m), 'still recording after 25 seconds and a failure message from the PC')
    h.press('left', 'a'); h.press('right', 'trigger'); h.frames(20); check(not h.seen('scanrec (stop|cancel)', m), 'other buttons do not end it'); h.press('right', 'a'); stop = h.wait(r'scanrec stop (\d+)', m); last = int(h.seen(r'scanpose (\d+)', m)[-1][1]); d = (int(stop[1])-int(q[2]))/1e9; check(d > 20 and abs(last-int(stop[1]))/1e9 < 1, f'A ends it, after {d:.1f} s'); h.wait('to settings', m); check(not h.seen('scanrec cancel', m), 'not cancelled')

@test
def scan_cancel():
    """B cancels during the countdown and during the recording, and so does opening the menu"""
    h = ready(BOX); m, _ = start_scan(h); time.sleep(.5); h.press('right', 'b'); h.wait('scanrec cancel', m); h.wait('to settings', m); check(True, 'B during the countdown')
    m = h.mark(); h.click('Record'); recording(h, m); h.press('right', 'b'); h.wait('scanrec cancel', m); check(not h.seen('scanrec stop', m), 'B while recording')
    h.wait('to settings', m); m = h.mark(); h.click('Record'); recording(h, m); h.menu(); h.wait('scanrec cancel', m); check(not h.seen('scanrec stop', m), 'both thumbsticks while recording'); h.frames(20); check(strip(h.settle()) is None, 'the frame number is gone')

@test
def paint():
    """paint from the PC lands on the right spots, brighter where better measured, also after the connection drops"""
    pc = Pc(); wall = lambda x: [(x+i*.06, 1.2+j*.06, -2.) for i in range(4) for j in range(4)]; groups = [wall(-.9+.5*k) for k in range(4)]
    for k, g in enumerate(groups): pc.paint(g, k)
    h = ready(BOX); m, _ = start_scan(h); recording(h, m); h.move(.3, head=[0, 1.5, 0], look=(0, -10)); check(pc.connections == 1, 'the app connected once')
    def blue(p, k, e=0): x, y = p.at(np.mean(groups[k], 0), e); return p.eye(e)[int(y)-4:int(y)+5, int(x)-4:int(x)+5].reshape(-1, 4).mean(0)
    until(lambda: all(blue(h.picture(), k)[2] > 20 for k in range(4)), 'four blue patches'); p = save(h, 'paint', h.settle()); v = [blue(p, k) for k in range(4)]; check(all(c[2] > 20 and c[0] < 8 for c in v), f'four patches of pure blue: {[c[:3].round().tolist() for c in v]}'); check(all(a[2] < b[2]-5 for a, b in zip(v, v[1:])), 'each step in quality is brighter'); check(not p.eye(0)[650, 500].any(), 'the rest stays clear')
    near(blue(p, 3, 1), v[3], 12, 'the other eye sees it in the same place'); pc.paint(groups[0], 3); until(lambda: blue(h.picture(), 0)[2] > v[0][2]+5, 'a brighter patch'); near(blue(h.settle(), 0)[2], v[3][2], 12, 'a patch that is sent again gets its new brightness')
    pc.drop(); until(lambda: pc.connections == 2, 'a new connection'); check(True, 'the app connects again by itself'); near(blue(save(h, 'reconnected', h.settle()), 3), v[3], 12, 'the paint is still there'); check(not h.seen('scanrec (stop|cancel)', m), 'and the recording goes on')
    h.press('right', 'a'); h.wait('scanrec stop', m)

@test
def find_room():
    """Find my room: only the right answer from the PC moves the box"""
    h = ready(BOX); m, q = start_scan(h, 'Find'); check(q[6] == 'find', 'a short recording to find the room'); ident = int(q[2])//1000000; recording(h, m); old = saved_box(h)
    for what, text in (('an answer to another question', f'{ident-1} 1 1 1 0 1.3 0.3'), ('a position that is not a number', f'{ident} nan 1 1 0 1.3 0.3')): h.tell('debug.roomscan.box', text); time.sleep(.5); h.frames(40); check(saved_box(h) == old, f'{what} is ignored')
    h.press('right', 'b'); h.wait('scanrec cancel', m); h.wait('to settings', m); m = h.mark(); h.click('Find'); q = h.wait(r'scanrec start \d+ (\d+)', m); ident = int(q[1])//1000000; recording(h, m); h.tell('debug.roomscan.box', f'{ident} 0.3 0.8 -1.1 -0.4 1.31 0.32'); h.wait('Room found', m); h.wait('scanrec stop', m); h.wait('to hidden', m); b = saved_box(h)
    near([b[k] for k in ('x', 'y', 'z', 'yaw', 'width', 'depth')], [.3, .8, -1.1, -.4, 1.31, .32], 1e-4, 'the box moved to the answer'); h.move(.3, head=[0, 1.5, .3], look=(-10, -30)); check_cutout(h, 'found')

@test
def saved_room():
    """the saved room shows as dots, and can be moved together with the box"""
    pc = Pc(); details = [(-.6+.1*k, 1.1, -1.5) for k in range(4)]; surface = [(.3+.1*k, 1.1, -1.5) for k in range(4)]; pc.paint(details, 4); pc.paint(surface, 5); h = ready(BOX); page(h, 'Debug'); m = h.mark(); h.click('Show'); h.wait('scanview start', m); h.move(.2, head=[0, 1.5, 0], look=(0, -10), right=[.3, 1, -.3])
    def dots(p, pts, shift=(0, 0, 0)):
        c = []
        for q in pts: x, y = p.at(np.add(q, shift)); c.append(p.eye(0)[int(y)-1:int(y)+2, int(x)-1:int(x)+2, :3].reshape(-1, 3).mean(0))
        return np.array(c)
    shown = lambda p: (lambda d: (d[:, 2] > d[:, 0]+20).all())(dots(p, details)) and (lambda s: (s[:, 0] > s[:, 2]+20).all())(dots(p, surface)); until(lambda: shown(h.picture()), 'the dots'); p = save(h, 'dots', h.settle()); d, s = dots(p, details), dots(p, surface); check((d[:, 2] > d[:, 0]+20).all() and (d[:, 1] > 40).all(), f'details are blue-green {d.mean(0).round().tolist()}'); check((s[:, 0] > s[:, 2]+20).all(), f'surfaces are orange {s.mean(0).round().tolist()}')
    with h.lock: h.right.a = True
    h.frames(5); h.move(1, right=[.7, 1.2, -.3])
    with h.lock: h.right.a = False
    h.frames(5); p = save(h, 'moved', h.settle()); d = dots(p, details, (.1, 0, 0)); check((d[:, 2] > d[:, 0]+20).all(), 'the dots followed at a quarter of the speed'); h.press('right', 'b'); v = [float(x) for x in h.wait(r'scanshift (.*)', m)[1].split()]; near(v, [0, .1, 0, 0], .003, 'the PC hears how far, and the height stays'); h.wait('scanadjust', m); h.wait('scanview stop', m); b = saved_box(h); near([b['x'], b['y'], b['z']], [.1, .75, -.8], .003, 'the box moved along')

@test
def find_meter():
    """Find my room shows how well the room lines up, and A takes it from 5 cm on"""
    def bar(name):
        """length, from 0 to 1, and colour of the meter in both eyes"""
        p = save(h, name); out = []
        for e in (0, 1):
            a = p.eye(e).astype(float); hh, ww = a.shape[:2]
            for y in (.58, .72): row = a[int((y+1)/2*hh), int(.25*ww)+2:int(.75*ww)-2, :3]; on = (row.max(1) > 90) & (row.min(1) < 90); out.append([on.mean(), *(row[on].mean(0) if on.any() else (0, 0, 0))])
        check(np.ptp([o[0] for o in out]) < .04, f'{name}: above and below, in both eyes'); return np.mean(out, 0)
    def tell(mm): h.tell('debug.roomscan.match', f'{ident} {mm}'); time.sleep(.5); h.frames(5)
    def start(): m = h.mark(); h.click('Find'); q = h.wait(r'scanrec start \d+ (\d+)', m); recording(h, m); return m, int(q[1])//1000000
    h = ready(BOX); m, q = start_scan(h, 'Find'); check('find meter 10' in h.wait('scanrec start .*', m)[0], 'the PC knows that there is a meter, and to look until 1 cm'); ident = int(q[2])//1000000; recording(h, m)
    check(bar('nothing-heard')[0] == 0, 'no bar for a PC that sends nothing'); h.tell('debug.roomscan.match', f'{ident-1} 20'); time.sleep(.5); h.frames(5); check(bar('old')[0] == 0, 'an old number does not count')
    tell(-1); a = bar('not-recognised'); check(a[0] < .08 and a[1] > a[2]+80, f'not recognised: short and red {a.round(2)}'); tell(150); b = bar('15cm'); check(a[0]+.1 < b[0] < .4 and b[1] > b[2]+50, f'15 cm: longer, still red {b.round(2)}')
    h.press('right', 'a'); time.sleep(.5); check(not h.seen('scanrec stop', m), '15 cm is not taken'); check(strip(h.picture()) is not None, 'and it keeps looking')
    tell(40); h.wait('good enough', m); c = bar('4cm'); check(.53 < c[0] < .7 and c[2] > c[1]+10, f'4 cm: past the mark, greenish {c.round(2)}'); tell(20); d = bar('2cm'); check(.75 < d[0] < .85 and d[2] > d[1]+50, f'2 cm: green, not full {d.round(2)}'); tell(10); d = bar('1cm'); check(d[0] > .95 and d[2] > d[1]+100, f'1 cm: full {d.round(2)}'); check(len(h.seen('good enough', m)) == 1, 'the buzz comes once')
    h.press('right', 'a'); h.wait(r'scanrec stop \d+', m); time.sleep(.5); check(strip(h.picture()) is not None, 'pictures go on until the answer'); h.tell('debug.roomscan.box', f'{ident} 0.3 0.8 -1.1 -0.4 1.31 0.32'); h.wait('Room found', m); h.wait('to hidden', m); near(saved_box(h)['x'], .3, 1e-4, 'taken')
    page(h, 'Debug'); m, ident = start(); tell(120); h.tell('debug.roomscan.box', f'{ident} 0.4 0.8 -1.1 -0.4 1.31 0.32'); h.wait('Room found', m); h.wait('to hidden', m); time.sleep(.5); save(h, 'far-off'); m = h.mark(); h.menu(); h.wait('to settings', m); h.show('Find my room', (900, 600)); check(True, 'too far off: the menu opens where it can be found again')
    h.menu(); page(h, 'Debug'); m, ident = start(); tell(30); h.press('right', 'a'); h.wait('scanrec stop', m); h.wait('to hidden', m, timeout=20); save(h, 'no-answer'); check(not h.seen('Room found', m) and len(h.seen('scanrec stop', m)) == 1, 'no answer: it ends, and says so')
    for name, mm in (('2 cm', 20), ('0.5 cm', 5)): h.status(); page(h, 'Room'); h.show('##find_match', (900, 600)); segment(h, '##find_match', {20: 0, 5: 2}[mm], 3); time.sleep(.3); save(h, f'set-{mm}'); check(h.config()['find_room_match'] == mm, f'{name} is saved'); h.menu(); page(h, 'Debug'); m = h.mark(); h.click('Find'); h.wait(f'scanrec start .* find meter {mm}$', m); h.press('right', 'b'); h.wait('to settings', m); h.menu()

@test
def adjust_room():
    """the whole room is moved by touching two known corners, with undo, by hand and with the stick"""
    h, g = with_guard([dict(name='Wall', x=0, y=1, z=-2, width=2.)]); old = np.array([g.yaw, *g.shift]); page(h, 'Room'); h.show('Adjust', (900, 600)); save(h, 'page'); m = h.mark(); h.click('Adjust'); h.wait('scanview start', m); h.wait('Floor plan of made-up')
    turn, shift = math.radians(4), np.array([.12, 0, .07]); real = lambda x, y, z: g.turned(turn)@[x, y, z]+shift; a, b = real(-1, 1, -2), real(1, 1, -2); h.move(.3, head=[0, 1.6, .3], look=(0, -8)); time.sleep(.5); start = save(h, 'start')
    top = lambda where: [where(x, y, -2) for x in (-1, 1) for y in (.35, .6, .85, 1.1, 1.35)]
    def yellow(p, q): a = p.eye(0).astype(float); return np.mean([(lambda b: (b[:, 0]-b[:, 2]).max())(a[int(y)-2:int(y)+3, int(x)-3:int(x)+4].reshape(-1, a.shape[2])) for x, y in (p.at(i) for i in q)])
    same = lambda x, y, z: np.array([x, y, z]); check(yellow(start, top(same)) > 60, 'the wall is drawn where the app believes it is'); floor = [(x, .03, -2) for x in (-.7, -.3, .1, .5)]; grey = lambda p, q: np.mean([p.eye(0)[int(y)-2:int(y)+3, int(x), :3].max() for x, y in (p.at(i) for i in q)]); check(grey(start, floor) > grey(start, [np.add(q, [0, 0, .25]) for q in floor])+15, 'the floor plan shows, without its switch')
    h.move(.3, right=[0, 1, -1.2]); h.press('right', 'trigger'); time.sleep(.3); check(not h.seen('adjusted by a touch', m), 'nothing near: nothing happens')
    h.move(.3, right=a); time.sleep(.2); save(h, 'corner'); h.press('right', 'trigger'); h.wait('by a touch, 1 so far', m); h.move(.3, right=b); time.sleep(.2); h.press('right', 'trigger'); h.wait('by a touch, 2 so far', m); time.sleep(.3); p = save(h, 'touched'); check(yellow(p, top(real)) > 60, 'two touches: drawn where it really is'); check(yellow(p, top(same)) < yellow(p, top(real))-30, 'and no longer at the old place')
    def hold(**k):
        with h.lock:
            for n, v in k.items(): setattr(h.right, n, v)
    hold(b=True); h.wait('adjustment: undone', m); time.sleep(.3); hold(b=False); time.sleep(.3); check(not h.seen('to settings', m), 'holding B takes one touch back and does not close'); check(len(h.seen('undone', m)) == 1, 'one step'); h.press('right', 'trigger'); time.sleep(.3); check(len(h.seen('by a touch, 2 so far', m)) == 2, 'and it can be touched again')
    h.press('right', 'b'); v = [float(x) for x in h.wait('scanshift (.*)', m)[1].split()]; near(v[0], turn, .003, 'the turn'); near(v[1:], shift, .005, 'the shift'); h.wait('to settings', m); time.sleep(.3); c = h.config(); near(c['room_yaw'] if 'room_yaw' in c else v[0]+old[0], old[0]+turn, .003, 'saved')
    m = h.mark(); h.show('Adjust', (900, 600)); h.click('Adjust'); h.wait('scanview start', m); h.move(.2, right=[0, 1, -.5], right_rot=quat()); hold(squeeze=1.); time.sleep(.2); h.move(.8, right=[.4, 1.4, -.5]); time.sleep(.2); hold(squeeze=0.); time.sleep(.2); hold(stick=[0., 1.]); time.sleep(1); hold(stick=[0., 0.]); time.sleep(.2); h.press('right', 'b'); v = [float(x) for x in h.wait('scanshift (.*)', m)[1].split()]; near([v[0], v[1], v[3]], [0, .1, 0], .004, 'the grip drags at a quarter of the speed'); check(.02 < v[2] < .07, f'only the stick changes the height ({v[2]:.3f})'); h.wait('to settings', m)
    m = h.mark(); h.click('Adjust'); h.wait('scanview start', m); time.sleep(.3); h.press('right', 'b'); h.wait('to settings', m); check(not h.seen('scanshift', m), 'nothing moved, nothing written')

@test
def check_points():
    """choosing point numbers and touching points"""
    h = ready(BOX); page(h, 'Debug'); h.click('Touch points'); h.wait('to foveation_settings'); m = h.mark(); spots = [([.2, .9, -.5], 0), ([-.3, 1.2, -.4], 2), ([.1, 1., -.6], -1)]; n = 1
    for q, steps in spots:
        for _ in range(abs(steps)): h.push('right', math.copysign(1, steps)); n += int(math.copysign(1, steps))
        h.move(.3, right=q); k = h.mark(); h.press('right', 'a'); r = h.wait(r'scanpoint (\d+) (\S+) (\S+) (\S+)', k); check(int(r[1]) == n, f'point {n}'); near([float(r[i]) for i in (2, 3, 4)], q, .001, 'where the tip of the controller is')
    for _ in range(4): h.push('right', -1)
    k = h.mark(); h.press('right', 'a'); check(h.wait(r'scanpoint (\d+)', k)[1] == '1', 'the lowest number is 1'); save(h, 'points')
    for _ in range(22): h.push('right', 1, .1)
    k = h.mark(); h.press('right', 'a'); check(h.wait(r'scanpoint (\d+)', k)[1] == '20', 'the highest number is 20'); check(len(h.seen('scanpoint', m)) == 5, 'one line for each touch'); h.press('right', 'b'); h.wait('to settings', k)

@test
def fine_tune():
    """moving the box by hand, and leaving without a change"""
    h = ready(BOX); page(h, 'Room'); h.show('Move it by hand', (900, 600)); h.click('Move it by hand'); h.wait('to foveation_settings'); m = h.mark(); h.press('right', 'b'); h.wait('to settings', m); check(not h.seen('scanadjust', m), 'no change, nothing written'); h.click('Move it by hand'); h.wait('to foveation_settings', m); h.move(.2, right=[0, 1, -.4], right_rot=quat())
    with h.lock: h.right.a = True
    h.frames(5); h.move(1, right=[-.2, 1, -.6], right_rot=quat(40))
    with h.lock: h.right.a = False
    h.frames(5); h.press('right', 'b'); v = [float(x) for x in h.wait('scanadjust (.*)', m)[1].split()]; near(v[:4], [0, .75, -.8, .3], 1e-3, 'the old place'); near(v[4:], [-.05, .75, -.85, .3+math.radians(10)], .003, 'a quarter of the movement and of the turn'); h.frames(10); near([saved_box(h)[k] for k in ('x', 'y', 'z', 'yaw')], v[4:], 1e-3, 'saved')



class Guard:
    """Stands in for guard.py on the PC, with a small made-up room. Places are given in the headset's coordinates, the app gets them in those of the saved room"""
    def __init__(s, h, yaw=.4, shift=(.3, -.585, -.2)):
        s.h, s.yaw, s.shift, s.sent = h, yaw, np.array(shift), 0; g = lambda *r: np.stack(np.meshgrid(*(np.arange(a, b+1e-6, .1) for a, b in r)), -1).reshape(-1, 3)
        s.wall, s.stool, s.lamp = g((-1.9, 1.9), (.1, 2.4), (-2, -2)), g((1.1, 1.4), (.1, .3), (-.2, .1)), g((-.1, .1), (2.1, 2.2), (-.1, .1)); s.dots = np.concatenate([s.wall, s.stool, s.lamp])
        s.edge = np.array([[x*.4-2, .03, -2, x*.4-1.6, .03, -2] for x in range(10)]); s.table = dict(name='Furniture 1', kind='box', width=.8, depth=.5, height=.7); s.table.update(zip('xz', s.room([-1, 0, -.6])[[0, 2]]), yaw=.2-yaw)
        s.more = []; s.sock = socket.create_server(('127.0.0.1', 47601)); threading.Thread(target=s._serve, daemon=True).start()
    def _serve(s):
        while True:
            c, _ = s.sock.accept(); head = dict(version=1, room='made-up', floor=.585, dots=len(s.dots), lines=len(s.edge), suggestions=[s.table, *s.more]); mm = lambda a: np.rint(a*1000).astype('<i2').tobytes(); b = json.dumps(head).encode()+b'\n'+mm(s.room(s.dots))+mm(s.room(s.edge.reshape(-1, 3)))
            c.sendall(b); c.shutdown(socket.SHUT_WR); c.recv(1); c.close(); s.sent += 1
    def turned(s, a): c, n = math.cos(a), math.sin(a); return np.array([[c, 0, n], [0, 1, 0], [-n, 0, c]])
    def room(s, p): return (np.asarray(p, float)-s.shift)@s.turned(s.yaw)
    def find(s):
        """answers a Find my room that was just started"""
        q = s.h.wait(r'scanrec start \d+ (\d+)', s.m); i = int(q[1])//1000000; time.sleep(.3); s.h.tell('debug.roomscan.place', f'{i} made-up {s.yaw} {s.shift[0]} {s.shift[1]} {s.shift[2]}'); s.h.tell('debug.roomscan.box', f'{i} 0 .75 9 0 1.3 .3'); s.h.wait('Room found', s.m); s.h.wait('to hidden', s.m); time.sleep(.3)
def with_guard(walls=None, **on):
    """walls: boundaries that are there already, places in the headset's coordinates"""
    h = ready(dict(room_guard=on, **({} if walls is None else dict(room_boundaries_version=2, room_boundaries=[to_room(**w) for w in walls])))); g = Guard(h); m = h.mark(); page(h, 'Room'); save(h, 'page-start'); h.click('Find my room'); g.m = m; g.find(); any(on.get(k) for k in ('dots', 'outline')) and h.wait('Floor plan of made-up', m); return h, g
def to_room(name, x, y, z, yaw=0., kind='wall', yaw0=.4, shift=(.3, -.585, -.2), **k):
    c, n = math.cos(yaw0), math.sin(yaw0); q = (np.array([x, y, z])-shift)@np.array([[c, 0, n], [0, 1, 0], [-n, 0, c]]); return dict(dict(name=name, room='made-up', kind=kind, enabled=True, x=q[0], y=q[1], z=q[2], yaw=yaw-yaw0, width=1., depth=.05, above=1., below=1.), **k)
def stand(h, x, z, look=(0, 0), y=1.6, left=None, right=None): h.move(.3, head=[x, y, z], look=look, left=left or [x-.15, 1, z+.1], right=right or [x+.15, 1, z+.1]); time.sleep(.8)
def tint(p, points, channel=0, e=0, r=4):
    """how much stronger a colour is than the other two, on average over those points that are in view"""
    a = p.eye(e).astype(float); out = []
    for q in points:
        if (at := p.at(q, e)) is None: continue
        x, y = (int(round(float(v))) for v in at); 16 < x < a.shape[1]-16 and 16 < y < a.shape[0]-16 and out.append(max(a[j, i, channel]-max(a[j, i, c] for c in range(3) if c != channel) for j in range(y-r, y+r+1) for i in range(x-r, x+r+1)))
    assert out, 'nothing in view'; return float(np.mean(out))
def boundaries(h): return h.config().get('room_boundaries', [])

@test
def guard_dots():
    """red dots on real surfaces near the head or a hand: far, near, low, overhead, and none when the place of the room is lost"""
    h, g = with_guard(dots=True); red = lambda name, points: [round(tint(save(h, name), points, 0, e, 14)) for e in (0, 1)]; near_ = [q for q in g.wall if abs(q[0]) < .3 and 1.3 < q[1] < 1.9]
    stand(h, 0, 0); v0 = red('far', near_); check(max(v0) < 40, f'2 m from the wall: no dots {v0}')
    stand(h, 0, -1.6); v = red('near', near_); check(min(v) > 110, f'40 cm: red in both eyes {v}'); p = h.picture(); off = [q+[.05, .05, 0] for q in near_]; w = tint(p, off); check(w < v[0]-60, f'and only at the dots, not between them ({w:.0f})')
    stand(h, 0, -1.45); w = red('further', near_); check(max(w) < min(v)-20 and min(w) > 20, f'55 cm: weaker {w}')
    stand(h, 0, -.9, right=[0, 1.2, -1.7]); w = red('hand', near_); check(min(w) > 40, f'a hand near the wall counts too {w}')
    stand(h, 1.25, .45, look=(0, -65)); w = red('low', [q for q in g.stool if q[1] > .25]); check(min(w) > 40, f'a low stool, seen from standing next to it {w}')
    stand(h, 0, .35, look=(0, 48), left=[-.2, 1, .4], right=[.2, 1, .4]); lamp = [q for q in g.lamp if q[1] < 2.15]; w = red('under-lamp', lamp); check(max(w) < 40, f'below the lamp, hands down: nothing {w}'); h.move(.3, right=[0, 1.95, .15]); time.sleep(.5); w = red('reach-lamp', lamp); check(min(w) > 40, f'reaching for it: red {w}')
    stand(h, 0, -1.6); check(min(red('before-loss', near_)) > 110, 'the dots are there'); m = h.mark()
    for x in (h.head, h.left.pos, h.right.pos): x += [4, 0, 0]
    h.wait('Room warnings hidden', m); time.sleep(.5); save(h, 'lost'); h.move(0, head=[0, 1.6, -1.6]); time.sleep(.8); w = red('lost-back', near_); check(max(w) < 40, f'after a jump of the coordinates: nothing, also when it jumps back {w}')
    page(h, 'Room'); save(h, 'lost-page'); h.click('It is right'); time.sleep(.3); h.menu(); time.sleep(.6); check(min(red('confirmed', near_)) > 110, 'after "It is right" they are back'); check(g.sent == 1, 'the floor plan was sent once')

@test
def guard_moving():
    """only while the user moves: nothing in a seat, everything when they walk, and for a while after"""
    h, g = with_guard([dict(name='Wall', x=0, y=1, z=-.5, width=2.)], boundaries=True, outline=True, outline_strength=.8, moving_only=True, moving_hold=3., show=2.); m = h.mark()
    def seen(name): a = save(h, name).eye(0).astype(int); a = a[int(len(a)*.6):]; return int(((a[..., 0] > a[..., 2]+40) & (a[..., 0] > a[..., 1]+20)).sum())      # orange pixels in the lower part
    h.move(1, head=[0, 1.6, .6], look=(0, -5), left=[-.2, 1, .7], right=[.2, 1, .7]); time.sleep(.3); a = seen('walked'); check(a > 1000, f'walking shows the wall ({a})'); time.sleep(1.5); a = seen('holds'); check(a > 1000, f'it stays after a stop ({a})')
    h.wait('has not moved for a while', m); time.sleep(1.3); a = seen('still'); check(a < 50, f'then it goes ({a})'); k = h.mark()
    for x, yaw in ((.05, 30), (-.04, -30), (.03, 10), (0, 0)): h.move(.8, head=[x, 1.6, .6], look=(yaw, -5))
    check(not h.seen('the user moves', k), 'looking around in one place does not count'); a = seen('looked'); check(a < 50, f'and shows nothing ({a})')
    h.move(.8, head=[.5, 1.6, .7]); h.wait('the user moves', k); time.sleep(.3); a = seen('again'); check(a > 1000, f'a step brings it back at once ({a})')
    page(h, 'Room'); h.show('##guard_moving', (900, 600)); save(h, 'page'); time.sleep(4); [h.show(l, (900, 600)) for l in ('##guard_moving_speed', '##guard_moving_hold')]; h.show('##guard_moving', (900, 600)); h.click('##guard_moving'); time.sleep(.3); check(not h.config()['room_guard']['moving_only'], 'switched off'); h.menu(); time.sleep(4); a = seen('off'); check(a > 1000, f'then it always shows ({a})')

@test
def guard_outline():
    """a faint outline of the floor plan around the user"""
    h, g = with_guard(outline=True, outline_strength=.6); stand(h, 0, 0, look=(0, -35)); spots = [(x, .03, -2) for x in (-.5, -.3, .1, .3, .5)]; on = save(h, 'outline'); page(h, 'Room'); m = h.mark(); h.show('##guard_outline', (900, 600)); h.click('##guard_outline'); time.sleep(.2); h.menu(); time.sleep(.6); off = save(h, 'off')
    d = [np.mean([on.eye(e)[int(y), int(x), :3].astype(float)-off.eye(e)[int(y), int(x), :3] for x, y in (on.at(q, e) for q in spots)]) for e in (0, 1)]; check(min(d) > 15, f'the line on the floor is brighter in both eyes {np.round(d)}'); check(not h.config()['room_guard']['outline'], 'the switch is saved')
    stand(h, 0, 3.4, look=(0, -15)); page(h, 'Room'); h.show('##guard_outline', (900, 600)); h.click('##guard_outline'); time.sleep(.2); h.menu(); time.sleep(.6); a = save(h, 'far'); q = [a.eye(0)[int(y)-4:int(y)+5, int(x), :3].astype(float) for x, y in (a.at(q) for q in spots)]; check(np.ptp(np.mean(q, 0), 0).max() < 25, 'nothing 5 m away')

@test
def guard_boundaries():
    """mark a wall and a box, see them come and go, name, move, switch off and delete them"""
    h, g = with_guard(); page(h, 'Room'); h.show('Mark walls', (900, 600)); save(h, 'page-mark'); h.click('Mark walls'); h.wait('to foveation_settings'); h.move(.3, head=[0, 1.6, .6], look=(0, -10)); m = h.mark()
    for x in (-.6, .6): h.move(.3, right=[x, 1.1, -.5]); time.sleep(.2); x > 0 and save(h, 'marking'); h.press('right', 'a')
    h.wait('Boundary saved: Wall', m); time.sleep(.3); save(h, 'next-corner'); h.press('right', 'b'); h.wait('to settings', m); time.sleep(.3); save(h, 'page-wall'); b, = boundaries(h); at = lambda b: np.array([b['x'], b['y'], b['z']])@g.turned(g.yaw).T+g.shift
    near(at(b), [0, 1.1, -.5], .004, 'the middle of the wall, in the coordinates of the room'); near([b['width'], b['yaw']+g.yaw, at(b)[1]-b['below'], at(b)[1]+b['above']], [1.2, 0, 0, 2], .01, 'width, direction, floor and top'); check(b['room'] == 'made-up' and b['kind'] == 'wall', 'it belongs to the saved room')
    h.menu(); front = [(x, y, -.52) for x in (-.12, .12) for y in (1.3, 1.5, 1.7)]; orange = lambda name, q=front: round(tint(save(h, name), q)); stand(h, 0, .8); v = orange('wall-far'); check(v < 40, f'1.3 m away: not visible ({v})'); stand(h, 0, .05); w = orange('wall-visible'); stand(h, 0, -.15); v = orange('wall-near'); check(v > 90 and v > w > 25, f'55 cm: faint ({w}), 35 cm: strong ({v})')
    stand(h, 0, 1.2); page(h, 'Room'); h.show('Mark a solid box', (900, 600)); h.click('Mark a solid box'); m = h.mark(); h.move(.3, look=(0, -20))
    for q in ((.9, .45, .3), (1.4, .45, .3), (1.2, .45, -.1)): h.move(.3, right=q); time.sleep(.2); h.press('right', 'a')
    time.sleep(.3); h.press('right', 'a'); h.wait('Boundary saved: Box', m); h.wait('to settings', m); time.sleep(.3); b = boundaries(h)[1]; near(at(b), [1.15, .45, .3], .004, 'the box'); near([b['width'], b['depth'], b['below']], [.5, .4, .45], .006, 'its size, down to the floor')
    h.menu(); stand(h, 1.15, .75, look=(0, -55)); q = [(x, .47, z) for x in (.9, 1.4) for z in (.2, .1)]; v = orange('box-low', q); check(v > 60, f'the low box shows to somebody who stands next to it ({v})')
    stand(h, 0, 1.4); page(h, 'Room'); h.show('Move it by hand', (900, 600)); save(h, 'page-one'); m = h.mark(); h.click('Move it by hand'); h.wait('to foveation_settings', m); h.move(.2, right=[0, 1, .9], right_rot=quat()); time.sleep(.2)
    with h.lock: h.right.a = True
    time.sleep(.3); h.move(.8, right=[-.4, 1, .9]); time.sleep(.2)
    with h.lock: h.right.a = False
    save(h, 'moving'); h.press('right', 'b'); h.wait('to settings', m); time.sleep(.3); near(at(boundaries(h)[1]), [1.05, .45, .3], .006, 'moved by a quarter of the movement'); h.show('##object_on', (900, 600)); h.click('##object_on'); time.sleep(.3); check(not boundaries(h)[1]['enabled'], 'switched off')
    h.menu(); stand(h, 1.05, .75, look=(0, -55)); v = orange('box-off', q); check(v < 40, f'then it does not show ({v})'); stand(h, 0, 1.4); page(h, 'Room'); h.show('Delete it', (900, 600)); h.click('Delete it'); time.sleep(.2); check(len(boundaries(h)) == 2, 'one press deletes nothing'); h.click('Press again to delete'); time.sleep(.3); check([b['name'] for b in boundaries(h)] == ['Wall'], 'the second one does')

@test
def guard_wall_row():
    """walls in a row: each corner continues from the last, holding B takes one back, the first corner closes the row"""
    h, g = with_guard(); page(h, 'Room'); h.show('Mark walls', (900, 600)); h.click('Mark walls'); h.wait('to foveation_settings'); h.move(.3, head=[0, 1.6, .6], look=(0, -10)); at = lambda b: np.array([b['x'], b['y'], b['z']])@g.turned(g.yaw).T+g.shift
    def corner(x, y, z, walls): h.move(.3, right=[x, y, z]); time.sleep(.2); h.press('right', 'a'); time.sleep(.3); check(len(boundaries(h)) == walls, f'{walls} walls after the corner at {x}, {z}')
    def hold(seconds):
        with h.lock: h.right.b = True
        time.sleep(seconds)
        with h.lock: h.right.b = False
        time.sleep(.3)
    m = h.mark(); corner(-.6, 1.1, -.5, 0); corner(.6, 1.3, -.5, 1); corner(.6, 1.31, -.49, 1); corner(.3, 1, .1, 2); save(h, 'row'); hold(1.2); check(len(boundaries(h)) == 1 and not h.seen('to settings', m), 'holding B takes one wall back, and only one'); corner(.6, .9, .2, 2); corner(-.6, 1.2, .2, 3); save(h, 'closing'); corner(-.55, 1, -.45, 4); h.wait('to settings', m); time.sleep(.3)
    b = boundaries(h); check([x['name'] for x in b] == ['Wall', 'Wall 2', 'Wall 3', 'Wall 4'], f"names {[x['name'] for x in b]}")
    for x, middle, width in zip(b, ((0, -.5), (.6, -.15), (0, .2), (-.6, -.15)), (1.2, .7, 1.2, .7)): near(at(x)[[0, 2]], middle, .005, x['name']+' lies between its corners'); near([x['width'], at(x)[1]-x['below'], at(x)[1]+x['above']], [width, 0, 2], .01, 'its width, floor and top')
    h.show('Mark walls', (900, 600)); m = h.mark(); h.click('Mark walls'); h.wait('to foveation_settings', m); h.move(.3, right=[1, 1.1, 0]); h.press('right', 'a'); time.sleep(.3); h.press('right', 'b'); h.wait('to settings', m); time.sleep(.3); check(len(boundaries(h)) == 4, 'one corner alone makes no wall')

def looking(a, b):
    """rotation of something at a that points at b"""
    d = np.subtract(b, a); d = d/np.linalg.norm(d); return quat(math.degrees(math.atan2(-d[0], -d[2])), math.degrees(math.asin(d[1])))
def edit(h, name='Room'): page(h, name); h.show('Edit by pointing', (900, 600)); m = h.mark(); h.click('Edit by pointing'); h.wait('Room editor opened', m); h.wait('to foveation_settings', m); h.frames(5)
def aim_at(h, p, hand=(.2, 1.2, .5), seconds=.3): h.move(seconds, right=hand, right_rot=looking(hand, p)); h.frames(4)
def trigger(h, down):
    with h.lock: h.right.trigger = 1. if down else 0.
    h.frames(6)
def choose(h, p, name, **k): m = h.mark(); aim_at(h, p, **k); trigger(h, 1); trigger(h, 0); h.wait(f'Room editor: chose {name}$', m)
def pull(h, a, b, **k):
    """drag from a to b: the ray turns, the hand stays"""
    aim_at(h, a, **k); trigger(h, 1); aim_at(h, b, **k); trigger(h, 0); h.frames(6)
def make_wall(h, corners):
    h.show('Mark walls', (900, 600)); h.click('Mark walls'); h.wait('to foveation_settings')
    for q in corners: h.move(.25, right=q, right_rot=quat()); h.frames(3); h.press('right', 'a')
    m = h.mark(); h.press('right', 'b'); h.wait('to settings', m); time.sleep(.2)
def wall_ends(g, b): c = np.array([b['x'], b['y'], b['z']])@g.turned(g.yaw).T+g.shift; d = g.turned(b['yaw']+g.yaw)@[b['width']/2, 0, 0]; return c-d, c+d

@test
def edit_walls():
    """point at walls and drag them: ends, corners that stay together, height, undo, cancel, and a click that moves nothing"""
    h, g = with_guard(); page(h, 'Room'); h.move(.2, head=[0, 1.6, 1.4], look=(0, -10)); make_wall(h, [(-.7, 1.1, -.5), (.5, 1.1, -.5), (.9, 1.1, .3)]); check(len(boundaries(h)) == 2, 'two walls with a common corner'); h.menu(); h.wait('to hidden'); time.sleep(.2); h.move(.2, head=[0, 1.6, 1.4], look=(0, -10))
    edit(h); near_ = lambda a, b, what, t=.012: near(np.asarray(a)[[0, 2]], np.asarray(b)[[0, 2]], t, what); w = lambda k: sorted(wall_ends(g, boundaries(h)[k]), key=lambda p: p[0]); hand = (.2, 1.4, 1.2); start = [w(0), w(1)]; save(h, 'open')
    choose(h, (-.1, 1.3, -.5), 'Wall', hand=hand); save(h, 'chosen'); old = boundaries(h); aim_at(h, (-.1, 1.3, -.5), hand); trigger(h, 1); trigger(h, 0); check(boundaries(h) == old, 'a click moves nothing')
    # the free end: turning the ray moves it on a circle around the hand
    def carried(p, q): a, b = np.subtract(p, hand), np.subtract(q, hand); return np.add(hand, b/np.linalg.norm(b)*np.linalg.norm(a))
    end, to = (-.7, 1, -.5), (-.8, 1, -.1); m = h.mark(); pull(h, end, to, hand=hand); h.wait('Room editor: changed Wall$', m); save(h, 'end'); near_(w(0)[0], carried(end, to), 'the free end follows'); near_(w(0)[1], start[0][1], 'the other one stays'); near_(w(1)[0], start[1][0], 'and so does the next wall')
    end, to = (.5, 1, -.5), (.45, 1, -.9); pull(h, end, to, hand=hand); near_(w(0)[1], carried(end, to), 'the corner follows'); near_(w(1)[0], w(0)[1], 'both walls stay joined', .002); near_(w(1)[1], start[1][1], 'the far end of the second one stays')
    m = h.mark(); h.click('Undo'); h.wait('undone', m); time.sleep(.2); near_(w(0)[1], start[0][1], 'undo puts the corner back', .001); near_(w(1)[0], start[1][0], 'on both walls', .001)
    mid = np.mean(wall_ends(g, boundaries(h)[0]), 0); top = [mid[0], 2, mid[2]]; b = boundaries(h)[0]; pull(h, top, np.add(top, [0, -.5, 0]), hand=hand); c = boundaries(h)[0]; near(b['above']-c['above'], .5, .02, 'the top came down'); near(b['below'], c['below'], .001, 'the bottom did not move')
    old = boundaries(h); aim_at(h, mid+[0, .2, 0], hand); trigger(h, 1); aim_at(h, mid+[.4, .2, 0], hand); m = h.mark(); h.press('right', 'b'); trigger(h, 0); check(boundaries(h) == old and not h.seen('to settings', m), 'B while dragging puts it back, and stays in the editor')
    h.click('Delete it'); time.sleep(.2); check([x['name'] for x in boundaries(h)] == ['Wall 2'], 'deleted'); h.click('Undo'); time.sleep(.2); check(len(boundaries(h)) == 2, 'and back')
    aim_at(h, (0, 3, -3), hand); trigger(h, 1); trigger(h, 0); m = h.mark(); h.click('Mark an edge'); h.frames(6)
    for q in ((-.2, .8, .4), (.2, .8, .4)): h.move(.25, right=q, right_rot=quat()); h.press('right', 'a')
    h.press('right', 'a'); h.wait('Boundary saved: Edge', m); h.wait('Room editor opened', m); check(True, 'after marking an edge, the editor is there again'); h.frames(10); m = h.mark(); h.press('right', 'b'); h.wait('Room editor closed', m); h.wait('to settings', m); h.frames(5); h.show('Mark walls', (900, 600)); check(True, 'B ends it'); h.menu(); h.wait('to hidden', m); h.move(.2, head=[0, 1.6, 1.4], look=(0, -10))
    # walls must not be moved while the room may be somewhere else
    edit(h); m = h.mark()
    for x in (h.head, h.left.pos, h.right.pos): x += [4, 0, 0]
    h.wait('Room warnings hidden', m); h.move(0, head=[0, 1.6, 1.4]); time.sleep(.5); old = boundaries(h); m = h.mark(); pull(h, w(1)[1]*[1, 0, 1]+[0, 1, 0], (1.3, 1, .3), hand=hand); save(h, 'lost'); check(boundaries(h) == old and not h.seen('Room editor: cho', m), 'nothing can be chosen or moved while the place of the room is not known')

@test
def edit_boxes():
    """point at the cutout box: choose, drag, resize, and the window takes its own clicks"""
    h = ready(BOX); page(h, 'Room'); h.move(.2, head=[0, 1.5, .6], look=(0, -25)); m = h.mark(); h.show('Edit by pointing', (900, 600)); h.click('Edit by pointing'); h.wait('Room editor opened', m); h.wait('to foveation_settings', m); h.frames(8); hand = (.1, 1.4, .4); one = lambda: h.config()['box_layouts'][0]['boxes'][0] if 'box_layouts' in h.config() else saved_box(h); b = one(); p = save(h, 'open'); check(p.eye(0)[-60, 300, 3] < 10, 'the real room is visible everywhere')
    c, s = math.cos(b['yaw']), math.sin(b['yaw']); at = lambda x, y, z: np.array([b['x']+x*c+z*s, b['y']+y, b['z']-x*s+z*c]); middle = (b['above']-b['below'])/2; depth = (b['front']-b['depth'])/2; body = at(.15, middle, depth)
    choose(h, body, 'Piano', hand=hand); save(h, 'chosen'); right = at(b['width']/2+b['sides'], middle, depth); m = h.mark(); pull(h, right, right+[.2*c, 0, -.2*s], hand=hand); h.wait('changed Piano', m); d = one(); near(d['width'], b['width']+.2, .01, 'wider by what the side was dragged'); near(d['x']-d['width']/2*c, b['x']-b['width']/2*c, .006, 'the left side stays')
    h.click('Undo'); time.sleep(.2); near([one()[k] for k in ('x', 'z', 'width')], [b[k] for k in ('x', 'z', 'width')], 1e-4, 'undone')
    # moving the hand moves the box with it
    aim_at(h, body, hand); trigger(h, 1); h.move(.4, right=np.add(hand, [.15, .1, -.1])); trigger(h, 0); d = one(); near([d[k]-b[k] for k in 'xyz'], [.15, .1, -.1], .008, 'the box follows the hand, up as well')
    # the window: a press on it changes nothing in the room, and works on the window
    old = one(); h.move(.3, look=(38, -5)); h.direct = False; h.click('Delete it'); time.sleep(.3); check(not h.config()['box_layouts'][0]['boxes'], 'a press on the window with the trigger'); h.direct = True; h.click('Undo'); time.sleep(.2); check(all(one()[k] == old[k] for k in 'xyz'), 'undone'); m = h.mark(); h.click('Done'); h.wait('Room editor closed', m); h.wait('to settings', m)

def segment(h, label, k, n):
    """press the kth of n parts of an item"""
    h.show(label, (900, 600)); h.fresh(); r = h.find(label)[1]; h.point(r[0]+(r[2]-r[0])*(k+.5)/n, (r[1]+r[3])/2); h.fresh(); h.press('right', 'trigger'); time.sleep(.3)
def tap(h, label, x, y):
    """point at a place in an item, from its middle in pixels, and pull the trigger"""
    r = h.find(label)[1]; h.point((r[0]+r[2])/2+x, (r[1]+r[3])/2+y); h.fresh(); h.press('right', 'trigger'); time.sleep(.2)
HOUSE = [dict(name='Wall', x=0, y=1, z=-1.2), dict(name='Wall 2', x=-1, y=1, z=-.2, yaw=math.pi/2, width=2.), dict(name='Desk', kind='box', x=1.2, y=.7, z=-.5, width=.8, depth=.5, above=0, below=.7), dict(name='Step', kind='edge', x=.5, y=.02, z=1.4, above=.01, below=.01), dict(name='Upstairs', x=0, y=3.8, z=-.8), *(dict(name=f'Stair {k+1}', kind='box', x=2.4, y=.2*k+.2, z=-.3*k, width=.9, depth=.3, above=0, below=.2) for k in range(8))]

@test
def room_page():
    """one page for everything: map, list, the same settings for all kinds, and turning one kind into another"""
    h, g = with_guard(HOUSE); stand(h, 0, 0); m = h.mark(); page(h, 'Room'); save(h, 'top'); get = lambda n: next(b for b in boundaries(h) if b['name'] == n); height = lambda b: (b['y']-b['below'], b['y']+b['above'])
    h.show('##room_map', (900, 600)); time.sleep(.3); save(h, 'map'); r = h.find('##room_map')[1]; print('  map', r)
    h.show('Edit by pointing', (900, 600)); h.fresh(); save(h, 'list'); h.find('##boundary Wall'); h.click('Further'); h.fresh(); h.find('Nearer'); save(h, 'list2'); h.click('Nearer')
    # the map: up is where the user looks, 80 pixels for a metre
    h.show('##room_map', (900, 600)); h.fresh(); tap(h, '##room_map', 1.2*80, -.5*80); h.show('##object_top', (900, 600)); h.fresh(); save(h, 'one'); h.click('##object_on'); time.sleep(.3); check(not get('Desk')['enabled'] and get('Wall')['enabled'], 'chosen on the map: the desk')
    h.show('##room_map', (900, 600)); h.show('Edit by pointing', (900, 600)); h.click('##boundary Wall 2'); h.show('##object_on', (900, 600)); h.click('##object_on'); time.sleep(.3); check(not get('Wall 2')['enabled'], 'chosen in the list'); h.show('Edit by pointing', (900, 600)); h.click('##on boundary Desk'); time.sleep(.3); check(get('Desk')['enabled'], 'switched on again in the list')
    # another kind
    before = get('Wall 2'); segment(h, '##object_type', 3, 4); c = h.config(); check(len(boundaries(h)) == len(HOUSE)-1 and [b['name'] for b in c['box_layouts'][0]['boxes']] == ['Piano', 'Wall 2'], 'the wall is a cutout now'); save(h, 'cutout'); h.show('##object_one_sided', (900, 600)); check(True, 'and is still the chosen one')
    segment(h, '##object_type', 0, 4); after = get('Wall 2'); near([after[k] for k in ('x', 'z', 'yaw', 'width')], [before[k] for k in ('x', 'z', 'yaw', 'width')], .001, 'and a wall again, in the same place'); near(height(after), height(before), .001, 'with the same height'); check(len(h.config()['box_layouts'][0]['boxes']) == 1, 'without the cutout')
    h.menu()

@test
def edit_grip():
    """the grip takes hold of anything at once; walls get another height by their upper edge, or are lifted; sliders for the exact height"""
    h, g = with_guard([HOUSE[0], HOUSE[2]]); h.move(.3, head=[0, 1.6, 1.4], look=(0, -10)); edit(h); hand = np.array([.2, 1.4, 1.2]); get = lambda n: next(b for b in boundaries(h) if b['name'] == n); height = lambda b: np.array([b['y']-b['below'], b['y']+b['above']])+g.shift[1]
    def grip(down):
        with h.lock: h.right.squeeze = 1. if down else 0.
        h.frames(6)
    start = get('Wall'); m = h.mark(); aim_at(h, (0, 1.2, -1.2), hand); grip(1); h.wait('chose Wall$', m); h.move(.4, right=hand+[.2, .05, 0]); grip(0); b = get('Wall'); near(height(b), height(start), .001, 'a small movement up does not lift the wall'); check(abs(b['x']-start['x'])+abs(b['z']-start['z']) > .15, 'but it moved to the side'); h.click('Undo'); time.sleep(.2)
    aim_at(h, (0, 1.2, -1.2), hand); grip(1); h.move(.4, right=hand+[0, .62, 0]); save(h, 'lifted'); grip(0); near(height(get('Wall')), height(start)+.5, .06, 'lifted clearly, it goes up'); h.click('Undo'); time.sleep(.2); near(height(get('Wall')), height(start), .001, 'undone')
    # the upper edge, away from the dot in its middle
    aim_at(h, (.3, 1.985, -1.2), hand); save(h, 'edge'); grip(1); aim_at(h, (.3, 1.4, -1.2), hand); grip(0); near(height(get('Wall')), [height(start)[0], 1.415], .03, 'only the top came down'); h.click('Undo'); time.sleep(.2)
    m = h.mark(); aim_at(h, (1.2, .5, -.3), hand); grip(1); grip(0); h.wait('chose Desk$', m); h.fresh(); save(h, 'window'); h.move(.3, look=(38, -5)); segment(h, '##object_type', 3, 4); check([b['name'] for b in h.config()['box_layouts'][0]['boxes']] == ['Piano', 'Desk'], 'another kind, in the window'); save(h, 'window-cutout'); h.show('Undo', (300, 300)); h.click('Undo'); time.sleep(.3); check(get('Desk')['kind'] == 'box' and len(h.config()['box_layouts'][0]['boxes']) == 1, 'undone')

@test
def guard_stairs():
    """somebody who goes upstairs: walls stand on that floor, and those of the other floor are not in the way"""
    h, g = with_guard(HOUSE, boundaries=True); on = lambda name: int((lambda a: ((a[..., 0] > a[..., 2]+60) & (a[..., 0] > 120)).sum())(save(h, name).eye(0).astype(int)))
    stand(h, 0, -.8); down = on('down'); h.move(4, head=[0, 4.4, -.4], left=[-.3, 3.8, -.3], right=[.3, 3.8, -.3]); time.sleep(.8); up = on('up'); check(down > 300 and up > 300, f'a wall on each floor ({down}, {up})'); h.move(.3, look=(0, -70)); time.sleep(.5); save(h, 'floor')
    page(h, 'Room'); h.fresh(); save(h, 'page'); h.move(.2, look=(0, -10)); h.show('Mark walls', (900, 600)); h.click('Mark walls'); h.wait('to foveation_settings'); m = h.mark()
    for q in ((-.4, 3.9, -.9), (.4, 3.9, -.9)): h.move(.3, right=q, right_rot=quat()); h.press('right', 'a')
    h.wait('Boundary saved', m); h.press('right', 'b'); time.sleep(.3); b = boundaries(h)[-1]; low, high = b['y']-b['below']-.585, b['y']+b['above']-.585; print(f'  from {low:.2f} to {high:.2f} m'); near(low, 2.8, .15, 'it stands on the floor above'); check(1.8 < high-low < 2.6, 'with the usual height')

@test
def guard_added():
    """more is recorded for the saved room: the app asks for the new floor plan, with an upper floor, and keeps the floors apart"""
    h, g = with_guard([], dots=True, outline=True, outline_strength=.8); h.tell('debug.roomscan.plan', '100 0'); time.sleep(3); check(g.sent == 1, 'the first number changes nothing')
    page(h, 'Room'); h.show('Add to it', (900, 600)); save(h, 'page'); m = h.mark(); h.click('Add to it'); q = h.wait(r'scanrec start .* (\w+)$', m); check(q[1] == 'add', 'the PC hears that it belongs to the room'); recording(h, m); h.press('right', 'a'); h.wait('scanrec stop', m); time.sleep(.5); h.menu()
    up = lambda p: p+[0, 2.8, 0]; g.dots = np.concatenate([g.dots, up(g.wall)]); e = g.edge.copy(); e[:, [1, 4]] += 2.8; g.edge = np.concatenate([g.edge, e]); g.more = [dict(g.table, name='Furniture 1 on floor 2', y=.585+2.8, x=g.table['x']+.6)]
    h.status(); m = h.mark(); h.tell('debug.roomscan.plan', '200 1'); h.wait('The saved room changed on the PC', m); h.wait('Floor plan of made-up', m); until(lambda: g.sent > 1, 'the end of the connection'); check(g.sent == 2, 'and gets the new floor plan')
    red = lambda name, top=0: (lambda a: (int(((a[..., 0] > a[..., 2]+70) & (a[..., 0] > a[..., 1]+70)).sum())))(save(h, name).eye(0)[top:].astype(int)); stand(h, 0, -1.6); low = red('down'); h.move(4, head=[0, 4.4, -1.6], left=[-.15, 3.8, -1.5], right=[.15, 3.8, -1.5]); time.sleep(.8); high = red('up'); h.move(.4, look=(0, -75)); time.sleep(.6); through = red('up-floor', 520); check(low > 100 and high > 100, f'dots on both floors ({low}, {high})'); check(through < 20, f'and none through the floor ({through})')
    h.status(); page(h, 'Room'); h.show('Take it out', (900, 600)); save(h, 'undo'); m = h.mark(); h.click('Take it out'); time.sleep(.3); check(not h.seen('scanroom undo', m), 'asks first'); h.click('Press again to take it out'); h.wait('scanroom undo', m); h.show('##guard_suggestion', (900, 600)); h.click('##guard_suggestion'); time.sleep(.4); h.click('Furniture 1 on floor 2'); time.sleep(.3); h.show('Add it', (900, 600)); h.click('Add it'); time.sleep(.3); near(boundaries(h)[0]['y']-boundaries(h)[0]['below'], .585+2.8, .01, 'a suggestion for the upper floor stands on it')

@test
def screen_zone():
    """a zone for the screens of the PC: made where the user stands, told to the PC, never drawn as a warning; its screens are arranged with one button"""
    h, g = with_guard([dict(name='Wall', x=0, y=1, z=-1.2)], boundaries=True); stand(h, .5, .3); upper = lambda name: save(h, name).eye(0)[:480].astype(int); before = upper('before'); page(h, 'Room'); h.show('Screen zone where I am', (900, 600)); m = h.mark(); h.click('Screen zone where I am'); h.wait('Screen zone saved: Screens', m); q = json.loads(h.wait(r'scanzones (.*)$', m)[1]); z = q['zones'][0]; b = boundaries(h)[-1]; check(q['room'] == 'made-up' and len(q['zones']) == 1 and z['id'] == b['id'] > 1e9 and b['kind'] == 'zone', 'the PC hears of it, with a number of its own'); near([z[k] for k in ('width', 'depth', 'above', 'below')], [1.4, 1.4, 2.2, 0], .001, 'its size'); c = np.array([z['x'], z['z']])-.7*np.array([math.sin(z['yaw']), math.cos(z['yaw'])]); want = to_room('', .5, 0, .3); near(c, [want['x'], want['z']], .03, 'the user is in the middle')
    h.fresh(); h.show('Arrange', (900, 600)); h.fresh(); save(h, 'page'); check(not h.find('Arrange')[2], 'without the helper on the PC there is nothing to arrange')
    say = lambda *v: h.tell('debug.roomscan.screens', ' '.join(map(str, (int(time.time()), *v)))); say('no-wayvr'); h.fresh(); check(not h.find('Arrange')[2], 'nor without WayVR'); say('outside'); h.fresh(); m = h.mark(); h.click('Arrange'); check(h.wait(r'scanscreens (\w+) (\d+)', m).groups() == ('arrange', str(z['id'])), 'asks the PC to show the screens'); h.wait('to hidden', m); time.sleep(.5); save(h, 'toast')
    say('arranging', z['id']); m = h.mark(); page(h, 'Room'); h.show('Finished', (900, 600)); h.fresh(); save(h, 'arranging'); h.click('Forget their places'); time.sleep(.3); check(not h.seen('scanscreens clear', m), 'asks first'); h.click('Press again to start again'); h.wait(f"scanscreens clear {z['id']}", m); h.click('Finished'); h.wait(f"scanscreens done {z['id']}", m); say('inside', z['id']); h.fresh(); h.find('Arrange'); h.menu()
    # not a warning: the user is in the middle of it, and sees only the wall
    purple = lambda name: (lambda a: int(((a[..., 2] > a[..., 1]+50) & (a[..., 0] > a[..., 1]+25) & (a[..., 2] > 100)).sum()))(save(h, name).eye(0).astype(int)); stand(h, .5, .3); n = int((abs(upper('game')-before).max(-1) > 40).sum()); check(n < 200, f'no lines during the game ({n} pixels differ)')
    edit(h); time.sleep(.3); n = purple('editor'); check(n > 100, f'visible in the editor ({n})'); m = h.mark(); h.show('Screen zone where I am', (300, 300)); h.click('Screen zone where I am'); h.wait('Screen zone saved: Screens 2', m); h.fresh(); save(h, 'editor-new'); ids = [x['id'] for x in boundaries(h) if x['kind'] == 'zone']; check(len(set(ids)) == 2, 'a second one, chosen at once'); h.show('Undo', (300, 300)); h.click('Undo'); time.sleep(.3); check(len(boundaries(h)) == 2, 'undone'); h.show('Done', (300, 300)); h.click('Done')

@test
def guard_many():
    """500 walls, boxes and edges: the page works, and frames keep coming"""
    many = [dict(name=f'Thing {k}', kind=('wall', 'box', 'edge')[k % 3], x=.7*(k % 25)-8, y=1, z=.7*(k//25)-7, yaw=.3*(k % 20), width=.5, depth=.3 if k % 3 == 1 else .05) for k in range(500)]
    h, g = with_guard(many); stand(h, 0, 0); rate = lambda: (lambda a, t: (time.sleep(3), (struct.unpack_from('<I', h.capture.header(), 20)[0]-a)/(time.time()-t))[1])(struct.unpack_from('<I', h.capture.header(), 20)[0], time.time())
    print(f'  {rate():.0f} frames a second around the walls'); save(h, 'walls'); page(h, 'Room'); h.fresh(); save(h, 'page'); v = rate(); print(f'  {v:.0f} on the page'); segment(h, '##room_zoom', 2, 3); h.fresh(); h.show('##room_map', (900, 600)); h.fresh(); save(h, 'everything'); check(len(boundaries(h)) == 500, 'all are there'); h.show('Mark walls', (900, 600)); _, _, enabled = h.find('Mark walls'); check(not enabled, 'and no more can be marked')

@test
def own_distance():
    """boxes appear from the common distance, from their own, or always"""
    h = ready({**BOX, 'room_guard': dict(show=.7)}); box = {k[4:]: v for k, v in BOX.items()}; far = dict(head=[0, 1.5, 1.2], look=(0, -25), left=[-.2, 1, 1.2], right=[.2, 1, 1.2]); close = dict(head=[0, 1.5, -.1], look=(0, -45), left=[-.2, 1, 0], right=[.2, 1, 0])
    import cv2
    def hole(name, place): h.move(.3, **place); time.sleep(1); p = save(h, name, h.settle()); q = cv2.distanceTransform(in_box(p, 0, box, 1)[0].astype('u1'), cv2.DIST_L2, 5) > 11; check(q.mean() > .01, f'{name}: the box is in view'); return (p.eye(0)[..., 3][q] <= 5).mean()
    check(hole('far', far) < .15, 'not from 1.8 m'); check(hole('close', close) > .98, 'from 50 cm'); check(hole('far-again', far) < .15, 'and gone again')
    def choice(text): page(h, 'Room'); h.show('##shown_from', (900, 600)); h.click('##shown_from'); time.sleep(.3); h.click(text); time.sleep(.3); h.menu(); time.sleep(.5)
    choice('Always'); check(hole('always', far) > .98, 'always'); b = h.config()['box_layouts'][0]['boxes'][0]; check(b['shown_from'] == 'always', 'saved')
    choice('At its own distance'); check(hole('own', far) < .15, 'its own distance starts at the common 70 cm'); check(h.config()['box_layouts'][0]['boxes'][0]['shown_from'] == 'own', 'saved')

@test
def guard_suggestions():
    """suggestions from the scan are only shown on the page, and saved only when accepted; nothing happens while all is off"""
    h, g = with_guard(); time.sleep(1); stand(h, -1, 0); check(g.sent == 0 and not h.seen('scanguard'), 'all off: the PC is not asked for anything'); a = save(h, 'off'); check(a.rgba[..., 3].min() == 255, 'and the picture is the one of the game')
    stand(h, 0, 1); page(h, 'Room'); h.wait('Floor plan of made-up'); check(not boundaries(h), 'nothing is added by itself')
    blue = lambda name: (lambda a: int(((a[..., 2] > a[..., 0]+60) & (a[..., 2] > 120)).sum()))(save(h, name).eye(0).astype(int)); on = blue('suggestions-on'); h.show('##guard_suggestions', (900, 600)); h.click('##guard_suggestions'); time.sleep(.5); off = blue('suggestions-off'); check(h.config()['room_guard']['suggestions'] is False, 'they can be switched off')
    try: h.find('Add it', .5); check(False, 'then none is offered')
    except AssertionError as e: check('no "Add it"' in str(e), 'then none is offered')
    check(off < on/2, f'and none is drawn in the room (blue pixels: {on}, then {off})'); h.click('##guard_suggestions'); time.sleep(.5); check(h.config()['room_guard']['suggestions'], 'and on again'); h.show('Add it', (900, 600)); save(h, 'suggestion'); h.click('Add it'); time.sleep(.3); b, = boundaries(h); near([b[k] for k in ('x', 'z', 'yaw', 'width', 'depth', 'above')], [g.table[k] for k in ('x', 'z', 'yaw', 'width', 'depth', 'height')], .001, 'added after a press'); check(h.config()['room_guard']['boundaries'], 'and boundaries are switched on'); save(h, 'added')
    try: h.find('Add it', .5); check(False, 'it is no longer suggested')
    except AssertionError as e: check('no "Add it"' in str(e), 'it is no longer suggested')


def look_around(h, seconds, turns=1, middle=(0, 1.5, .3), yaw=(-60, 60)):
    """walk and turn, the way one records a room; turns: how often to look from one side to the other and back"""
    T = time.time(); begin = h.head.copy(), h.look.copy()
    while (x := (time.time()-T)/seconds) < 1:
        a = 2*math.pi*x*turns; e = min(1, x*seconds); e = e*e*(3-2*e); head = np.array(middle)+[.45*math.sin(a), .12*math.sin(2*a), .3*math.cos(a)-.3]; look = quat(yaw[0]+(yaw[1]-yaw[0])*(.5-.5*math.cos(a)), -18+12*math.sin(2*a+.5))
        with h.lock: h.head, h.look = begin[0]*(1-e)+head*e, between(begin[1], look, e)
        time.sleep(1/120)
def room_test(config=BOX, camera='clean', seed=1):
    import room as R; b = {k[4:]: v for k, v in BOX.items() if k != 'box_enabled'}; h = ready(config); r = R.Room(b, note=h.dir/'room.json'); s = R.Screen(h, r, camera=camera, seed=seed); return h, r, s, R
def scan_and_find(camera='clean', seed=1):
    """record the made-up room with the real scanner, save it, turn and shift the room, find it again. Returns what came out, with the true errors"""
    import json; h, room, screen, R = room_test(camera=camera, seed=seed); on = screen.eye.on; turns = 6 if 'fast' in on else 3 if 'motion' in on else 1; q = {}; pc = R.Pc(h); pc.start(); m, _ = start_scan(h); pc.wait('recording until'); recording(h, m); n, t = screen.frames, time.time(); look_around(h, 24, turns); q['pictures_a_second'] = round((screen.frames-n)/(time.time()-t), 1); save(h, 'painted'); k = pc.mark(); h.press('right', 'a'); v = pc.wait(r'recorded (\d+) s: (\d+) square metres painted, ([\d,]+) details', k, 90); print('  the recorder says:', v[1])
    d = pc.scans()[-1]; result = json.loads((d/'result.log').read_text().strip().splitlines()[-1]); raw = (d/'room.ply').read_bytes(); pts = np.frombuffer(raw[raw.index(b'end_header')+11:], dtype=[('p', '<f4', 3), ('c', 'u1', 3)])['p'].astype(float); off = room.off(pts)*1000; q.update(points=len(pts), median_mm=round(float(np.median(off)), 1), p90_mm=round(float(np.percentile(off, 90)), 1), square_metres=round(result['painted_m2'], 1), details=result['details'], detail_error_px=round(result['error_px'], 2))
    h.wait('to settings', m); h.move(1, head=(0, 1.6, 0), look=(0, 0)); h.show('Save', (900, 600)); k = pc.mark(); h.click('Save'); pc.wait('room saved', k, 90)      # the menu opens where it was before
    room.place(math.radians(35), (.6, .15, -.4)); truth = room.box(); at = room.to_headset; m = h.mark(); k = pc.mark(); h.click('Find'); h.wait('scanrec start', m); h.move(1, head=at((0, 1.5, .3)), look=(35, -20)); time.sleep(2)
    for yaw, x in ((55, .2), (15, -.2), (35, .1))*(1 if turns == 1 else 6): h.move(1.2/turns**.5, head=at((x, 1.45, .2)), look=(yaw, -18)); 'Room found' in ''.join(h.lines[m:]) and time.sleep(.01)
    try: v = pc.wait('room found', k, 70)
    except AssertionError as e: print('  '+str(e)[:200]); q['found_mm'] = None; return h, q
    h.wait('Room found', m); b = saved_box(h); print('  the recorder says:', v[1]); q.update(found_mm=round(float(np.linalg.norm([b[k]-truth[k] for k in 'xyz']))*1000, 1), found_degrees=round(abs(math.degrees(b['yaw']-truth['yaw'])), 2)); pc.p.terminate(); return h, q

@test
def scanner():
    """the real scanner on the PC records a made-up room, saves it, and finds it again after the coordinates changed (needs room-scan)"""
    h, q = scan_and_find(); print('  '+str(q)); check(q['points'] > 20000 and q['details'] > 1000, 'enough points and details'); check(q['median_mm'] < 10, 'half of the points are within a centimetre of a real surface'); check(q['p90_mm'] < 40, 'nine in ten within 4 cm'); check(q['found_mm'] is not None and q['found_mm'] < 15, 'the box is on the piano'); check(q['found_degrees'] < .5, 'and turned the right way')

@test
def replay():
    """recordings of the real headset, played to the real scanner again: it finds the saved room and paints (needs room-scan with scans; only reads them)"""
    import json, room as R; stored = sorted((R.SCANNER/'scans').glob('*/video.h264')); home = R.SCANNER/'room'
    if not stored or not (home/'things.json').exists(): return print('  skipped: no stored recordings')
    saved = json.loads((home/'things.json').read_text())['scan']; done = [(f.parent, json.loads(f.read_text().strip().splitlines()[-1])) for f in (v.with_name('result.log') for v in stored) if f.exists() and f.read_text().strip()]; finds = [x for x in done if x[1].get('found') and x[0].name > saved]
    if not finds: return print('  skipped: no recording of Find my room since the room was saved')
    folder, before = finds[-1]; h = ready(BOX, real=True); pc = R.Pc(h, home); m, q = start_scan(h, 'Find'); q = int(q[2])//1000000; recording(h, m); v = pc.replay('find', folder, q); check(v['found'], f'found the room again, after {v["looked_s"]:.1f} s of looking'); h.wait('Room found', m); b = saved_box(h); near([b[k] for k in ('x', 'y', 'z', 'yaw')], v['box'], .001, 'the app took over the answer')
    d = np.linalg.norm(np.subtract(v['box'][:3], before['box'][:3]))*1000; check(d < 40, f'{d:.1f} mm from the answer it gave on the day'); h.wait('to hidden', m); page(h, 'Debug'); m = h.mark(); h.status(); h.frames(40); h.click('Record'); recording(h, m)
    def follow(v):
        with h.lock: l, r = np.array(v[3:6]), np.array(v[10:13]); h.head = (l+r)/2; h.look = np.array(v[6:10])
    v = pc.replay('scan', R.SCANNER/'scans'/saved, 10, 8, seconds=12, follow=follow); check(v['ok'] and v['painted_m2'] > 5, f'{v["painted_m2"]:.0f} square metres painted from {v["frames"]} pictures'); time.sleep(.5); p = h.picture(); blue = (p.rgba[..., 2] > 60).mean(); check(blue > .1, f'the app shows the paint, on {blue*100:.0f} % of the picture'); h.press('right', 'b'); h.wait('scanrec cancel', m)

exec(compile(pathlib.Path(__file__).with_name('test_boxes.py').read_text(), 'test_boxes.py', 'exec'))      # tests of piano12, in the names of this file

STATE = os.path.expanduser('~/.local/state/work-view')            # a page that shows running work, if there is one: live/ takes pictures, tests/ how far the tests are
class Progress:
    """passed, failed, total and what is running, in tests/$WORK_VIEW_NAME.json; nothing without that variable"""
    def __init__(s, total): s.total, s.passed, s.failed, s.now, s.lock = total, 0, 0, [], threading.Lock(); s.write()
    def start(s, what):
        with s.lock: s.now.append(what); s.write()
    def done(s, what, ok):
        with s.lock: s.now.remove(what); s.passed += bool(ok); s.failed += not ok; s.write()
    def write(s):
        import json
        if not (name := os.environ.get('WORK_VIEW_NAME')): return
        try:
            os.makedirs(STATE+'/tests', exist_ok=True); path = f'{STATE}/tests/{os.path.basename(name)}'; f = open(f'{path}.new', 'w'); json.dump(dict(passed=s.passed, failed=s.failed, total=s.total, running=', '.join(s.now)), f); f.close(); os.replace(f'{path}.new', f'{path}.json')
        except OSError as e: print('no progress file:', e)

@test
def guard_scanned():
    """the whole way: the real scanner records and saves the made-up room, and the app warns about its walls (needs room-scan with guard.py)"""
    import room as R
    if not (R.SCANNER/'guard.py').exists(): return print('  skipped: this room-scan has no guard.py')
    h, room, screen, R = room_test(dict(BOX, room_guard=dict(dots=True, outline=True, outline_strength=.8))); pc = R.Pc(h); pc.start(); m, _ = start_scan(h); pc.wait('recording until'); time.sleep(3.2); look_around(h, 24, 1); k = pc.mark(); h.press('right', 'a'); pc.wait('recorded', k, 90); h.wait('to settings', m); h.move(1, head=(0, 1.6, 0), look=(0, 0)); h.show('Save', (900, 600)); k = pc.mark(); h.click('Save'); pc.wait('room saved', k, 90)
    v = h.wait(r'Floor plan of (\S+): (\d+) dots, (\d+) lines, (\d+) suggestions', m, 60); check(int(v[2]) > 1000 and int(v[3]) > 20, f'the floor plan came: {v[0]}'); h.menu(); red = lambda p: float(((p.eye(0)[..., 0].astype(int)-p.eye(0)[..., 1:3].max(-1)) > 60).mean()*100)
    wall = float(room.size[0][2]) if hasattr(room, 'size') and np.ndim(room.size) == 2 else -2.4; print('  the wall is at', wall); h.move(1, head=(-.5, 1.5, wall+1.2), left=(-.6, 1, wall+1.3), right=(-.4, 1, wall+1.3)); time.sleep(1); far = red(save(h, 'scanned-far')); h.move(1, head=(-.5, 1.5, wall+.4), left=(-.6, 1, wall+.5), right=(-.4, 1, wall+.5)); time.sleep(1); close = red(save(h, 'scanned-near')); check(close > .5 and far < close/4, f'red in {close:.1f} % of the picture near the wall, {far:.1f} % at 1.2 m')

def run(name):
    """one test, in this process"""
    try:
        TESTS[name](); alive = all(h.app.poll() is None and h.monado.poll() is None for h in HEADSETS); check(alive, 'the app and the headset are still running'); return 0
    except Exception as e:
        print(f'  FAILED {e}' if isinstance(e, AssertionError) else traceback.format_exc(), flush=True)
        for h in HEADSETS:
            try: save(h, 'failed')
            except Exception: pass
        return 1
    finally:
        for h in HEADSETS: h.close()

if __name__ == '__main__':
    for k in ('OPENBLAS_NUM_THREADS', 'OMP_NUM_THREADS'): os.environ.setdefault(k, '1')       # its helpers spin while they wait
    running = {}
    def tidy(name): c = OUT/'run'/name/'capture'; c.is_symlink() and pathlib.Path(os.readlink(c)).unlink(missing_ok=True)      # its pictures, in memory
    def stopped(*_):
        """stopped from outside: take the tests along, and leave nothing behind"""
        for p in list(running): p.kill(); p.wait()
        for n in list(running.values()): tidy(n)
        print('stopped', flush=True); os._exit(1)
    if '--one' not in sys.argv[1:2] and '--trial' not in sys.argv[1:2]: import signal; [signal.signal(k, stopped) for k in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)]
    def child(*args):
        """this program again, for one test. Returns what it wrote, how it ended, and what it cost"""
        p = sp.Popen([sys.executable, __file__, *args], stdout=sp.PIPE, stderr=sp.STDOUT, text=True); running[p] = args[-1]; w = cost.Watch(p.pid) if a.profile else None
        try: out, code = p.communicate(timeout=240)[0], p.returncode
        except sp.TimeoutExpired: p.kill(); out, code = p.communicate()[0]+'  FAILED: took longer than 4 minutes\n', 1
        del running[p]; tidy(args[-1]); return out, code, '\n'+cost.table(w.done(OUT/'run'/args[-1]/'waits.json')) if w else ''
    import cost; note = cost.count(OUT/'run'/sys.argv[-1]/'waits.json') if os.environ.get('WIVRN_SIM_PROFILE') and os.environ.get('WIVRN_SIM_SANDBOX') else lambda: None
    if len(sys.argv) > 2 and sys.argv[1] == '--trial':            # test.py --trial <camera> <seed> <folder in build-sim/run>: one line of results
        sandbox(); import json; camera, seed = sys.argv[2], int(sys.argv[3])
        try: h, q = scan_and_find(camera, seed)
        except AssertionError as e: q = dict(failed=str(e)[:200])
        q = dict(camera=camera, seed=seed, **q); print(json.dumps(q), flush=True); f = open(OUT/'trials.jsonl', 'a'); f.write(json.dumps(q)+'\n'); f.close(); note(); [h.close() for h in HEADSETS]; os._exit(0)
    if len(sys.argv) > 2 and sys.argv[1] == '--one': sandbox(); code = run(sys.argv[-1]); note(); os._exit(code)
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); a.add_argument('names', nargs='*'); a.add_argument('-j', type=int, default=3, help='how many at the same time'); a.add_argument('-l', action='store_true', help='list the tests'); a.add_argument('--record', action='store_true', help='videos: what the headset shows, and the room from outside'); a.add_argument('--videos', default='/data/Videos/WiVRn-Piano-sim', help='folder for them; each run gets its own folder in it'); a.add_argument('--camera', metavar='FEED', help='instead of the tests: scan and find the made-up room with this camera picture, and print the errors. clean, real, bad, or with changes: clean+noise, real-warp; several with commas'); a.add_argument('--runs', type=int, default=3, help='how often for each --camera'); a.add_argument('--seed', type=int, default=1, help='of the first run for each --camera; the next ones count up'); a.add_argument('--live', metavar='FOLDER', help=f'keep first-person.jpg and external.jpg there up to date; {STATE}/live if that exists, "off" for none'); a.add_argument('--point', action='store_true', help='press every menu item by pointing at it with the controller, as a person does; otherwise only box_marking does, the other tests press them directly'); a.add_argument('--profile', action='store_true', help='what each part costs, and what the script waits for'); a = a.parse_args()
    if a.profile: os.environ['WIVRN_SIM_PROFILE'] = '1'
    if a.point: os.environ['SIM_POINT'] = '1'
    if a.l: [print(f'{k:14} {f.__doc__}') for k, f in TESTS.items()]; sys.exit()
    if a.live == 'off': os.environ.pop('WIVRN_SIM_LIVE', None)
    elif a.live: os.environ['WIVRN_SIM_LIVE'] = os.path.abspath(a.live)
    elif a.camera: os.environ.pop('WIVRN_SIM_LIVE', None)         # live pictures halve the rate of the camera pictures
    elif os.path.isdir(STATE+'/live'): os.environ.setdefault('WIVRN_SIM_LIVE', STATE+'/live')
    if a.record:
        f = os.path.join(a.videos, time.strftime('%Y-%m-%d-%H%M%S')); os.makedirs(f); os.environ['WIVRN_SIM_RECORD'] = f; print('videos:', f)
        open(f+'/README.txt', 'w').write('Recorded from the simulated headset (WiVRn Piano, tools/sim). "made-up-room": everything in it is invented, fine to show to others.\n"REAL-SCAN": the blue paint is a scan of a real home. Do not publish those.\n')
    if a.camera:
        import json, feed
        for c in a.camera.split(','): feed.flaws(c)
        specs = a.camera.split(','); show = Progress(len(specs)*a.runs)
        for c in specs:
            rows = []
            for k in range(a.seed, a.seed+a.runs):
                what = f'scan and find a room, {c} picture, run {k}'; show.start(what)
                out, code, spent = child('--trial', c, str(k), 'camera')
                try: r = json.loads(out.strip().splitlines()[-1])
                except (ValueError, IndexError): r = dict(camera=c, seed=k, failed=out[-300:])
                rows.append(r); show.done(what, 'failed' not in r); print(json.dumps(r)+spent, flush=True)
            ok = [r for r in rows if r.get('found_mm') is not None]; print(f'{c}: found {len(ok)} of {len(rows)}'+''.join(f', {k} {np.median([r[k] for r in ok]):g}' for k in ('pictures_a_second', 'median_mm', 'p90_mm', 'detail_error_px', 'found_mm', 'found_degrees') if ok), flush=True)
        sys.exit()
    names = a.names or list(TESTS); bad = [n for n in names if n not in TESTS]
    if bad: sys.exit(f'no such test: {bad}')
    lock = threading.Lock(); todo = list(names); failed = []; T = time.time(); show = Progress(len(names))
    def worker():
        while True:
            with lock:
                if not todo: return
                n = todo.pop(0)
            t = time.time(); show.start(n.replace('_', ' '))
            out, code, spent = child('--one', n)
            show.done(n.replace('_', ' '), not code)
            with lock: print(f'{"FAILED" if code else "passed"} {n} ({time.time()-t:.0f} s)\n{out}{spent.lstrip(chr(10))}', flush=True); code and failed.append(n)
    w = [threading.Thread(target=worker) for _ in range(a.j)]; [x.start() for x in w]; [x.join() for x in w]
    print(f'{len(names)-len(failed)} of {len(names)} tests passed in {time.time()-T:.0f} s'+(f'; failed: {", ".join(sorted(failed))}' if failed else '')); sys.exit(bool(failed))
