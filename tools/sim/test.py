#!/usr/bin/env python3
"""Tests of the headset app in the simulated headset. Usage: test.py [-j jobs] [-l] [--record] [--live folder] [name ...]
Each test starts its own headset. Pictures and logs of the last run: build-sim/run/<test>/"""
import argparse, math, os, socket, struct, subprocess as sp, sys, threading, time, traceback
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
    """real: a scan of a real home will be shown"""
    h = Headset(sys.argv[-1], config, **k); real and (h.dir/'real').touch(); h.wait('Stream scene ready', timeout=60); h.status(); h.settle(timeout=60); HEADSETS.append(h); watch(h); return h
def watch(h):
    """pictures for people: WIVRN_SIM_LIVE names a folder for live pictures, WIVRN_SIM_RECORD one for videos"""
    l, r = (os.environ.get(k) for k in ('WIVRN_SIM_LIVE', 'WIVRN_SIM_RECORD')); (l or r) and h.watch(l, r)
HEADSETS = []
def page(h, name):
    m = h.mark(); h.menu(); q = h.wait(r'Switch tab from hidden to (\w+)', m)
    if q[1] == 'foveation_settings': print('  note: the menu opened on the foveation screen, a known mistake of the app after Find my room'); h.press('right', 'b'); h.wait('to settings', m)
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
    h = ready(); h.direct = False; page(h, 'Piano box'); h.click('Mark the piano'); h.wait('to foveation_settings'); yaw = .25; c, s = math.cos(yaw), math.sin(yaw); at = lambda x, z: np.array([x*c+z*s, .74, -.75-x*s+z*c]); corners = [at(-.65, 0), at(.65, 0), at(.1, -.3)]
    h.move(.3, head=[0, 1.5, .1], look=(0, -35))
    for k, q in enumerate(corners): h.move(.4, right=q, right_rot=quat(0, -30)); k == 1 and save(h, 'marking'); h.press('right', 'a')
    h.frames(5); h.push('right', 1, .4); h.push('left', -1, .3); save(h, 'adjusting'); h.move(.2, right=[.3, .9, .2]); mark = h.mark(); h.press('right', 'a'); h.wait('Passthrough box saved', mark); h.wait('to hidden', mark); b = saved_box(h)
    near([b['x'], b['y'], b['z']], at(0, 0), .002, 'position of the front edge'); near(b['yaw'], yaw, .003, 'direction'); near([b['width'], b['depth']], [1.3, .3], .003, 'size'); check(b['above'] > .3 and b['front'] > .13, f'the sticks made room: {b["above"]:.2f} m above, {b["front"]:.2f} m in front')
    for name, pos, look in (('front', (0, 1.5, .1), (0, -35)), ('side', (.7, 1.4, 0), (40, -30)), ('low', (-.4, 1., .2), (-15, -10))): h.move(.3, head=pos, look=look); check_cutout(h, name)

@test
def box_cancel():
    """B while marking keeps the old box"""
    h = ready(BOX); old = saved_box(h); page(h, 'Piano box'); h.click('Mark the piano'); h.wait('to foveation_settings'); h.move(.2, right=[1, 1, -1]); h.press('right', 'a'); m = h.mark(); h.press('right', 'b'); h.wait('to settings', m); check(saved_box(h) == old, 'the box is unchanged')
    # too small: the second corner on top of the first is refused
    h.click('Mark the piano'); h.wait('to foveation_settings', m); h.press('right', 'a'); h.press('right', 'a'); h.press('right', 'a'); h.press('right', 'a'); h.frames(20); check(saved_box(h) == old and not h.seen('box saved'), 'a box without a size is refused')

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
    h = ready(BOX); m, q = start_scan(h); check(q[6] == 'scan' and int(q[1]) >= 3600, 'recording with a limit of an hour'); time.sleep(1); check(not h.seen('scanrec stop', m), 'counting down'); save(h, 'countdown'); recording(h, m); h.move(.5, head=[.2, 1.5, .1], look=(10, -5)); h.settle(); seen = 0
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
    h.frames(5); p = save(h, 'moved', h.settle()); d = dots(p, details, (.1, .05, 0)); check((d[:, 2] > d[:, 0]+20).all(), 'the dots followed at a quarter of the speed'); h.press('right', 'b'); v = [float(x) for x in h.wait(r'scanshift (.*)', m)[1].split()]; near(v, [0, .1, .05, 0], .003, 'the PC hears how far'); h.wait('scanadjust', m); h.wait('scanview stop', m); b = saved_box(h); near([b['x'], b['y'], b['z']], [.1, .8, -.8], .003, 'the box moved along')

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
    h = ready(BOX); page(h, 'Debug'); h.show('Fine-tune', (900, 600)); h.click('Fine-tune'); h.wait('to foveation_settings'); m = h.mark(); h.press('right', 'b'); h.wait('to settings', m); check(not h.seen('scanadjust', m), 'no change, nothing written'); h.click('Fine-tune'); h.wait('to foveation_settings', m); h.move(.2, right=[0, 1, -.4], right_rot=quat())
    with h.lock: h.right.a = True
    h.frames(5); h.move(1, right=[-.2, 1, -.6], right_rot=quat(40))
    with h.lock: h.right.a = False
    h.frames(5); h.press('right', 'b'); v = [float(x) for x in h.wait('scanadjust (.*)', m)[1].split()]; near(v[:4], [0, .75, -.8, .3], 1e-3, 'the old place'); near(v[4:], [-.05, .75, -.85, .3+math.radians(10)], .003, 'a quarter of the movement and of the turn'); h.frames(10); near([saved_box(h)[k] for k in ('x', 'y', 'z', 'yaw')], v[4:], 1e-3, 'saved')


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
    def child(*args):
        """this program again, for one test. Returns what it wrote, how it ended, and what it cost"""
        p = sp.Popen([sys.executable, __file__, *args], stdout=sp.PIPE, stderr=sp.STDOUT, text=True); w = cost.Watch(p.pid) if a.profile else None
        try: out, code = p.communicate(timeout=240)[0], p.returncode
        except sp.TimeoutExpired: p.kill(); out, code = p.communicate()[0]+'  FAILED: took longer than 4 minutes\n', 1
        return out, code, '\n'+cost.table(w.done(OUT/'run'/args[-1]/'waits.json')) if w else ''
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
